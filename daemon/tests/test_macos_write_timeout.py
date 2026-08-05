#!/usr/bin/env python3
"""Regression tests for the macOS/Linux daemon's GATT-write timeout.

An unbounded ``await write_gatt_char(..., response=True)`` wedges the whole
daemon: the poll loop is serialized on that await, so no further polls run,
the ``while client.is_connected`` disconnect check never re-evaluates, and the
tray keeps reporting "connected" while the device's 90 s freshness clock
expires into "No data". Observed on hardware 2026-08-04: the last usage_log
entry was written at 10:56:58 and the daemon emitted nothing for the next
10+ minutes, with the device sitting on the idle screen the whole time.

Run: python -m pytest daemon/tests/test_macos_write_timeout.py -x -q
"""
import asyncio
from unittest.mock import AsyncMock

import pytest

import daemon.claude_usage_daemon as mod
from daemon.claude_usage_daemon import Session

PAYLOAD = {"s": 0, "w": 100, "ok": True}


def _session(write_impl, disconnect_impl=None):
    client = AsyncMock()
    client.write_gatt_char = write_impl
    if disconnect_impl is not None:
        client.disconnect = disconnect_impl
    return Session(client), client


@pytest.mark.asyncio
async def test_write_returns_false_when_peripheral_never_answers(monkeypatch):
    """A write whose ATT response never arrives must not hang the caller."""
    monkeypatch.setattr(mod, "WRITE_TIMEOUT", 0.05)

    async def never_answers(*_a, **_kw):
        await asyncio.Event().wait()      # the half-open-link case

    session, _ = _session(never_answers)

    # Bound the test itself: if write_payload is unbounded this raises instead
    # of hanging the suite forever.
    result = await asyncio.wait_for(session.write_payload(PAYLOAD), timeout=5)
    assert result is False


@pytest.mark.asyncio
async def test_write_timeout_tears_the_link_down(monkeypatch):
    """On timeout the session must die so connect_and_run reconnects."""
    monkeypatch.setattr(mod, "WRITE_TIMEOUT", 0.05)

    async def never_answers(*_a, **_kw):
        await asyncio.Event().wait()

    disconnect = AsyncMock()
    session, _ = _session(never_answers, disconnect_impl=disconnect)

    await asyncio.wait_for(session.write_payload(PAYLOAD), timeout=5)

    assert session.link_dead is True, "poll loop has no way to notice the dead link"
    disconnect.assert_awaited()


@pytest.mark.asyncio
async def test_disconnect_that_also_hangs_does_not_wedge(monkeypatch):
    """Tearing down a wedged link must itself be bounded."""
    monkeypatch.setattr(mod, "WRITE_TIMEOUT", 0.05)
    monkeypatch.setattr(mod, "DISCONNECT_TIMEOUT", 0.05)

    async def never_answers(*_a, **_kw):
        await asyncio.Event().wait()

    session, _ = _session(never_answers, disconnect_impl=never_answers)

    await asyncio.wait_for(session.write_payload(PAYLOAD), timeout=5)
    assert session.link_dead is True


@pytest.mark.asyncio
async def test_healthy_write_still_succeeds(monkeypatch):
    """The happy path is unchanged: True, and the link stays alive."""
    monkeypatch.setattr(mod, "WRITE_TIMEOUT", 5)

    write = AsyncMock()
    session, _ = _session(write)

    assert await session.write_payload(PAYLOAD) is True
    assert session.link_dead is False
    write.assert_awaited_once()


@pytest.mark.asyncio
async def test_att_error_is_still_reported_as_write_failed(monkeypatch):
    """A real ATT rejection keeps the old behaviour (no link teardown)."""
    monkeypatch.setattr(mod, "WRITE_TIMEOUT", 5)

    write = AsyncMock(side_effect=mod.BleakError("Service Discovery has not been performed yet"))
    session, _ = _session(write)

    assert await session.write_payload(PAYLOAD) is False
    assert session.link_dead is False, "an ATT error is not a half-open link"
