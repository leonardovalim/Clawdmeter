#!/usr/bin/env python3
"""O poll da API não pode repetir a cada TICK (5 s) quando falha.

Antes: ``last_poll`` só avançava com payload bom, então um 401/5xx sem headers
de utilização repetia o poll a cada 5 s (340 HTTP 401 seguidos no log real).

Run: python -m pytest daemon/tests/test_poll_backoff.py -x -q
"""
import daemon.claude_usage_daemon as mod


def test_sem_falhas_usa_o_intervalo_normal():
    assert mod.next_poll_delay(0, None) == mod.POLL_INTERVAL


def test_primeira_falha_nunca_repete_antes_do_intervalo_normal():
    assert mod.next_poll_delay(1, None) >= mod.POLL_INTERVAL


def test_falhas_seguidas_aumentam_o_atraso():
    assert mod.next_poll_delay(3, None) > mod.next_poll_delay(1, None)


def test_backoff_tem_teto():
    assert mod.next_poll_delay(50, None) == mod.POLL_BACKOFF_MAX


def test_retry_after_e_respeitado_mesmo_acima_do_teto():
    assert mod.next_poll_delay(1, 300) >= 300
    assert mod.next_poll_delay(1, 1200) == 1200


def test_retry_after_absurdo_e_limitado():
    assert mod.next_poll_delay(1, 10 ** 9) == mod.RETRY_AFTER_MAX


def test_parse_retry_after():
    assert mod.parse_retry_after("120") == 120.0
    assert mod.parse_retry_after(None) is None
    assert mod.parse_retry_after("Wed, 21 Oct 2026 07:28:00 GMT") is None
    assert mod.parse_retry_after("-5") is None
