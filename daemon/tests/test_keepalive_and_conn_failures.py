#!/usr/bin/env python3
"""Achados da revisão final do branch.

I1: durante o backoff do poll (API falhando) o payload em cache tem que continuar
sendo reenviado a cada ≤ 60 s; o firmware só considera o dado vivo por 90 s
(DATA_FRESH_MS) e senão cai em "No data".
I4: uma sessão BLE que conectou mas cujos polls falharam (token expirado) não é
falha de conexão e não pode degradar a espera da reconexão pós-wake.

Run: python -m pytest daemon/tests/test_keepalive_and_conn_failures.py -x -q
"""
import daemon.claude_usage_daemon as mod


def test_keepalive_vence_dentro_da_janela_de_frescor_do_firmware():
    # firmware: 90 s de frescor — o reenvio tem que ficar abaixo disso
    assert mod.KEEPALIVE_INTERVAL < 90


def test_keepalive_nao_vence_antes_do_intervalo():
    assert not mod.keepalive_due(now=1000.0, last_send=1000.0 - mod.KEEPALIVE_INTERVAL + 1)


def test_keepalive_vence_no_intervalo():
    assert mod.keepalive_due(now=1000.0, last_send=1000.0 - mod.KEEPALIVE_INTERVAL)


def test_keepalive_vence_se_nunca_enviou():
    assert mod.keepalive_due(now=1000.0, last_send=0.0)


def test_sessao_que_conectou_zera_as_falhas_de_conexao():
    assert mod.next_conn_failures(7, session_connected=True) == 0


def test_conexao_que_nao_abriu_incrementa():
    assert mod.next_conn_failures(7, session_connected=False) == 8
    assert mod.next_conn_failures(0, session_connected=False) == 1
