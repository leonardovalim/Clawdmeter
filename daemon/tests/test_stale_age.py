"""Reenvios do cache viram "agora" pro firmware: stamp_age avança relógio e desconta o reset."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d

FETCHED = 1000.0


def test_fresh_payload_is_untouched_and_has_no_age_field():
    src = {"s": 40, "sr": 100, "wr": 5000, "lt": 5_000_000, "t": 5_000_000}
    p = d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 10)
    assert p == src and "ag" not in p


def test_old_payload_carries_age_and_moves_clock_to_now():
    src = {"s": 40, "lt": 5_000_000, "t": 5_000_000}
    p = d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 725)
    assert p["ag"] == 725
    assert p["lt"] == 5_000_725 and p["t"] == 5_000_725


def test_reset_countdown_is_reduced_by_the_age():
    src = {"sr": 100, "wr": 5000, "lt": 5_000_000}
    p = d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 600)   # 10 min
    assert p["sr"] == 90 and p["wr"] == 4990


def test_absolute_reset_time_is_preserved():
    src = {"sr": 100, "lt": 5_000_000}
    p = d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 1234)
    before = src["lt"] + src["sr"] * 60
    after = p["lt"] + p["sr"] * 60
    assert abs(after - before) <= 30


def test_reset_already_passed_becomes_unknown_not_zero_or_negative():
    src = {"sr": 5, "wr": 5000, "lt": 5_000_000}
    p = d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 3600)
    assert p["sr"] == -1                 # -1 = desconhecido: não arma chime, tela mostra "---"
    assert p["wr"] == 4940


def test_unknown_reset_stays_unknown_and_missing_keys_are_ok():
    p = d.stamp_age({"s": 1, "sr": -1}, fetched_at=FETCHED, now=FETCHED + 600)
    assert p["sr"] == -1 and "lt" not in p and "wr" not in p


def test_does_not_mutate_the_cache():
    src = {"sr": 100, "lt": 5_000_000}
    d.stamp_age(src, fetched_at=FETCHED, now=FETCHED + 5000)
    assert src == {"sr": 100, "lt": 5_000_000}
