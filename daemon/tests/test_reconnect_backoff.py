#!/usr/bin/env python3
"""Reconexão BLE com o aparelho dormindo por dias não pode martelar nem
inundar o log (92.104 "Connection failed" num log real de 45 MB).

Run: python -m pytest daemon/tests/test_reconnect_backoff.py -x -q
"""
import daemon.claude_usage_daemon as mod


def test_primeiras_falhas_reconectam_rapido():
    # após o sono o aparelho volta a anunciar: reconecta em ≤ 10 s
    assert [mod.reconnect_delay(n) for n in (1, 2, 3, 4, 5)] == [1, 2, 4, 8, 10]
    assert mod.reconnect_delay(10) == 10


def test_falhas_longas_degradam_para_30_e_depois_60():
    assert mod.reconnect_delay(11) == 30
    assert mod.reconnect_delay(30) == 30
    assert mod.reconnect_delay(31) == 60
    assert mod.reconnect_delay(10_000) == 60


def test_sem_falhas_comeca_em_1s():
    assert mod.reconnect_delay(0) == 1


def test_log_da_falha_so_na_primeira_e_a_cada_20():
    logged = [n for n in range(1, 101) if mod.should_log_failure(n)]
    assert logged == [1, 20, 40, 60, 80, 100]
