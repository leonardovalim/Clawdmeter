"""Reenvios do cache levam a idade real do dado ("ag") pra tela avisar que está velho."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d


def test_fresh_payload_has_no_age_field():
    p = d.stamp_age({"s": 40}, fetched_at=1000.0, now=1010.0)
    assert "ag" not in p and p["s"] == 40


def test_old_payload_carries_age_in_seconds():
    p = d.stamp_age({"s": 40}, fetched_at=1000.0, now=1000.0 + 725)
    assert p["ag"] == 725


def test_does_not_mutate_the_cache():
    src = {"s": 40}
    d.stamp_age(src, fetched_at=0.0, now=5000.0)
    assert "ag" not in src


def test_restamping_replaces_previous_age():
    once = d.stamp_age({"s": 40}, fetched_at=0.0, now=600.0)
    twice = d.stamp_age(once, fetched_at=0.0, now=700.0)
    assert twice["ag"] == 700
