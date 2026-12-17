"""M1/M3/M4/M5: estado do poll entre reconexões, sem token, refresh em backoff, config via symlink."""
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d


def setup_function(_):
    d.save_poll_state(0, 0.0)


# --- M1: o backoff sobrevive à reconexão BLE (o aparelho reconecta a cada sono) ---
def test_poll_state_survives_reconnect():
    d.save_poll_state(3, 1234.5)
    assert d.load_poll_state() == (3, 1234.5)


# --- M3: sem token não é falha de rede; não entra em backoff ---
def test_no_token_does_not_count_as_failure():
    failures, delay = d.register_poll_failure(2, has_token=False, retry_after=None)
    assert failures == 2 and delay == d.POLL_INTERVAL


def test_failure_with_token_backs_off():
    failures, delay = d.register_poll_failure(0, has_token=True, retry_after=None)
    assert failures == 1 and delay == d.next_poll_delay(1)
    failures, delay = d.register_poll_failure(1, has_token=True, retry_after=300)
    assert failures == 2 and delay == 300


# --- M4: pedido de refresh do aparelho não fura o backoff (nem o Retry-After) ---
def test_refresh_request_bypasses_only_when_healthy():
    now = 1000.0
    assert d.poll_is_due(now, last_poll=now - 5, refresh_requested=True, failures=0) is True
    assert d.poll_is_due(now, last_poll=now + 100, refresh_requested=True, failures=2) is False


def test_poll_due_by_interval():
    now = 1000.0
    assert d.poll_is_due(now, last_poll=now - d.POLL_INTERVAL, refresh_requested=False, failures=0) is True
    assert d.poll_is_due(now, last_poll=now - 10, refresh_requested=False, failures=0) is False


# --- M5: config é um symlink (dotfiles): grava no alvo e mantém o link ---
def test_config_write_keeps_symlink(tmp_path, monkeypatch):
    real = tmp_path / "dotfiles" / "config"
    real.parent.mkdir()
    real.write_text("chime = off\n")
    link_dir = tmp_path / "cfg"
    link_dir.mkdir()
    link = link_dir / "config"
    link.symlink_to(real)
    monkeypatch.setattr(d, "CONFIG_FILE", link)
    d._write_config_atomic("chime = on\n")
    assert link.is_symlink()
    assert real.read_text() == "chime = on\n"
    assert (real.stat().st_mode & 0o777) == 0o600
