"""O daemon manda a hora local ("lt") sempre; o relógio do título ("t") só com clock ligado."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d


def test_clock_off_still_sends_local_time_for_reset_labels(monkeypatch):
    monkeypatch.setattr(d, "read_clock_setting", lambda: "off")
    monkeypatch.setattr(d, "detect_hour_format", lambda: 24)
    p = {}
    d.add_clock_fields(p)
    assert "t" not in p                 # título continua "Usage"
    assert p["lt"] > 1_000_000_000      # hora local pra "Resets 16:10"
    assert p["tf"] == 24


def test_clock_on_sends_title_clock_equal_to_local_time(monkeypatch):
    monkeypatch.setattr(d, "read_clock_setting", lambda: "12")
    p = {}
    d.add_clock_fields(p)
    assert p["t"] == p["lt"] or abs(p["t"] - p["lt"]) <= 1
    assert p["tf"] == 12


def test_forced_format_is_respected_when_off_uses_detection(monkeypatch):
    monkeypatch.setattr(d, "read_clock_setting", lambda: "off")
    monkeypatch.setattr(d, "detect_hour_format", lambda: 12)
    p = {}
    d.add_clock_fields(p)
    assert p["tf"] == 12
