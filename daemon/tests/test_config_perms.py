#!/usr/bin/env python3
"""O config do daemon guarda asana_token, wifi_password e device_token: tem que
ser 0600 e a escrita tem que ser atômica (o daemon relê o arquivo a cada poll e
não pode pegar um arquivo truncado no meio da gravação).

Run: python -m pytest daemon/tests/test_config_perms.py -x -q
"""
import os
import stat

import daemon.claude_usage_daemon as mod


def _mode(path):
    return stat.S_IMODE(os.stat(path).st_mode)


def test_write_chime_cria_o_arquivo_com_0600(tmp_path, monkeypatch):
    cfg = tmp_path / "cfg" / "config"
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    mod.write_chime_setting("on")
    assert _mode(cfg) == 0o600


def test_write_chime_aperta_um_arquivo_existente_644(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("asana_token = segredo\n")
    os.chmod(cfg, 0o644)
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    mod.write_chime_setting("off")
    assert _mode(cfg) == 0o600


def test_write_chime_preserva_as_outras_linhas(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("# meu comentário\nasana_token = segredo\nchime = off\nclock = 24\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    mod.write_chime_setting("on")
    assert cfg.read_text() == "# meu comentário\nasana_token = segredo\nchime = on\nclock = 24\n"


def test_escrita_nao_deixa_arquivo_temporario(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    mod.write_chime_setting("on")
    assert sorted(p.name for p in tmp_path.iterdir()) == ["config"]


def test_escrita_e_atomica_o_arquivo_nunca_fica_vazio(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("asana_token = segredo\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    seen = []
    real_replace = os.replace

    def spy(src, dst):
        # no instante da troca o destino ainda tem o conteúdo antigo completo
        seen.append(cfg.read_text())
        real_replace(src, dst)

    monkeypatch.setattr(os, "replace", spy)
    mod.write_chime_setting("on")
    assert seen == ["asana_token = segredo\n"]
