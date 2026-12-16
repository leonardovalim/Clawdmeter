"""Rotação do log quando o stdout é um arquivo do launchd (macOS)."""
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from daemon import claude_usage_daemon as d


def _open_append(path):
    return os.open(path, os.O_WRONLY | os.O_APPEND | os.O_CREAT, 0o644)


def test_rotates_when_over_limit(tmp_path):
    p = tmp_path / "out.log"
    fd = _open_append(p)
    os.write(fd, b"a" * 2000)
    assert d.rotate_log_if_needed(fd, max_bytes=1000) is True
    assert (tmp_path / "out.log.1").read_bytes() == b"a" * 2000
    assert p.stat().st_size == 0
    os.write(fd, b"novo")              # continua gravando no mesmo fd, no começo
    assert p.read_bytes() == b"novo"
    os.close(fd)


def test_no_rotation_under_limit(tmp_path):
    p = tmp_path / "out.log"
    fd = _open_append(p)
    os.write(fd, b"a" * 10)
    assert d.rotate_log_if_needed(fd, max_bytes=1000) is False
    assert not (tmp_path / "out.log.1").exists()
    os.close(fd)


def test_overwrites_previous_backup(tmp_path):
    p = tmp_path / "out.log"
    (tmp_path / "out.log.1").write_bytes(b"velho")
    fd = _open_append(p)
    os.write(fd, b"b" * 2000)
    d.rotate_log_if_needed(fd, max_bytes=1000)
    assert (tmp_path / "out.log.1").read_bytes() == b"b" * 2000
    os.close(fd)


def test_ignores_pipe_and_tty():
    r, w = os.pipe()
    try:
        assert d.rotate_log_if_needed(w, max_bytes=0) is False   # não é arquivo regular
    finally:
        os.close(r); os.close(w)


def test_never_raises_on_bad_fd():
    assert d.rotate_log_if_needed(99999, max_bytes=1) is False
