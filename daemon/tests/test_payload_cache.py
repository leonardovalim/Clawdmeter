"""Último payload bom sobrevive à reconexão e é reenviado na hora (sem esperar a API)."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d


def setup_function(_):
    d._last_good_payload = None


def test_no_cache_returns_none():
    assert d.recent_cached_payload(now=1000.0) is None


def test_returns_copy_of_recent_payload():
    d.remember_good_payload({"s": 40, "sr": 100}, now=1000.0)
    got = d.recent_cached_payload(now=1000.0 + 600)
    assert got == {"s": 40, "sr": 100}
    got["s"] = 99                                     # não contamina o cache
    assert d.recent_cached_payload(now=1000.0 + 600)["s"] == 40


def test_expired_payload_is_not_reused():
    d.remember_good_payload({"s": 40}, now=1000.0)
    assert d.recent_cached_payload(now=1000.0 + d.CACHE_MAX_AGE + 1) is None


def test_newer_payload_replaces_older():
    d.remember_good_payload({"s": 10}, now=1000.0)
    d.remember_good_payload({"s": 20}, now=1100.0)
    assert d.recent_cached_payload(now=1200.0)["s"] == 20
