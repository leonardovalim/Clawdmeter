# Saldo multi-provider na tela Usage — plano de implementação

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Mostrar saldo em dinheiro (DeepSeek/Kimi) ou percentual de crédito avulso (Claude overage) no painel de sessão da tela Usage, sem alterar em nada o comportamento atual quando há cota na assinatura Claude.

**Architecture:** O daemon ganha um campo opcional `alt` no payload BLE, emitido só em três estados (provider de crédito ativo, crédito avulso em uso, crédito avulso esgotado). O firmware ganha um branch em `ui_update` que reaproveita widgets já existentes (`lbl_session_pct_sym`, `lbl_spending_desc`, `lbl_spending_status`) hoje ociosos em contas Pro. Payload sem `alt` percorre exatamente o caminho de hoje.

**Tech Stack:** Python 3.14 + httpx + pytest/pytest-asyncio (daemon); C++/Arduino + LVGL 9 + ArduinoJson (firmware); PlatformIO (pioarduino).

**Spec:** `docs/superpowers/specs/2026-08-04-saldo-multi-provider-design.md`

## Global Constraints

- **Invariante inegociável:** payload sem `alt` ⇒ tela Usage idêntica, pixel a pixel, ao baseline em `docs/baselines/usage-screen/`. Toda task que toca firmware verifica isso.
- Testes do daemon rodam com `.venv/bin/python -m pytest daemon/tests/ -q`; a suíte inteira deve continuar verde (142 testes na linha de base).
- Firmware compila com `pio run -d firmware -e waveshare_amoled_216`; flash com `-t upload --upload-port /dev/cu.usbmodem101`.
- **Nenhum `#ifdef BOARD_*` em código compartilhado** (`main.cpp`, `ui.cpp`) — regra do projeto.
- Chaves do payload são curtas e compactas (`alt`, `k`, `p`, `v`, `cur`, `rd`, `blk`), consistente com `s`/`sr`/`w`/`bd`/`mi`.
- Textos de UI em **inglês** (a tela já usa `Current`, `Weekly`, `Resets in`).
- **Sem `strftime("%-d")`** — não é portável para Windows. Usar `f"{d:%b} {d.day}"`.
- Moeda vem do payload (`cur`); o firmware nunca assume USD.

---

### Task 1: Helper de config e chaves dos providers

Hoje `_read_asana_token()` embute o parser do arquivo de config. Duas chaves novas vão precisar do mesmo parser — extrair antes de duplicar.

**Files:**
- Modify: `daemon/claude_usage_daemon.py:823-839` (`_read_asana_token`)
- Test: `daemon/tests/test_macos_alt_config.py` (criar)

**Interfaces:**
- Consumes: `CONFIG_FILE` (já existe, módulo)
- Produces: `_read_config_key(key: str, env_var: str | None = None) -> str | None`

- [ ] **Step 1: Escrever os testes que falham**

```python
# daemon/tests/test_macos_alt_config.py
"""Leitura das chaves de config dos providers de crédito."""
import daemon.claude_usage_daemon as mod
from daemon.claude_usage_daemon import _read_config_key


def test_le_chave_do_arquivo(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("chime = on\ndeepseek_api_key = sk-abc123\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    monkeypatch.delenv("DEEPSEEK_API_KEY", raising=False)
    assert _read_config_key("deepseek_api_key", "DEEPSEEK_API_KEY") == "sk-abc123"


def test_env_var_vence_o_arquivo(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("deepseek_api_key = do-arquivo\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    monkeypatch.setenv("DEEPSEEK_API_KEY", "do-env")
    assert _read_config_key("deepseek_api_key", "DEEPSEEK_API_KEY") == "do-env"


def test_chave_ausente_retorna_none(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("chime = on\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    monkeypatch.delenv("MOONSHOT_API_KEY", raising=False)
    assert _read_config_key("moonshot_api_key", "MOONSHOT_API_KEY") is None


def test_valor_vazio_retorna_none(tmp_path, monkeypatch):
    cfg = tmp_path / "config"
    cfg.write_text("deepseek_api_key =\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    monkeypatch.delenv("DEEPSEEK_API_KEY", raising=False)
    assert _read_config_key("deepseek_api_key", "DEEPSEEK_API_KEY") is None


def test_arquivo_inexistente_retorna_none(tmp_path, monkeypatch):
    monkeypatch.setattr(mod, "CONFIG_FILE", tmp_path / "nao-existe")
    monkeypatch.delenv("DEEPSEEK_API_KEY", raising=False)
    assert _read_config_key("deepseek_api_key", "DEEPSEEK_API_KEY") is None


def test_asana_token_continua_funcionando(tmp_path, monkeypatch):
    """Não-regressão: o refactor não pode mudar o comportamento existente."""
    cfg = tmp_path / "config"
    cfg.write_text("asana_token = tok-xyz\n")
    monkeypatch.setattr(mod, "CONFIG_FILE", cfg)
    monkeypatch.delenv("ASANA_TOKEN", raising=False)
    assert mod._read_asana_token() == "tok-xyz"
```

- [ ] **Step 2: Rodar e confirmar que falha**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_config.py -q`
Expected: FAIL — `ImportError: cannot import name '_read_config_key'`

- [ ] **Step 3: Implementar o helper e delegar o existente**

Substituir o corpo de `_read_asana_token` e inserir o helper logo acima dele:

```python
def _read_config_key(key: str, env_var: str | None = None) -> str | None:
    """Read `key` from the config file, or from `env_var` if that is set.

    The env var wins so a shell can override the file without editing it.
    Values are taken verbatim after the first `=` — no inline-comment
    stripping, matching the previous asana_token behaviour.
    """
    if env_var:
        env = os.environ.get(env_var, "").strip()
        if env:
            return env
    try:
        for line in CONFIG_FILE.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line.startswith("#") or "=" not in line:
                continue
            k, val = line.split("=", 1)
            if k.strip().lower() == key:
                v = val.strip()
                return v if v else None
    except Exception:
        pass
    return None


def _read_asana_token() -> str | None:
    """Read asana_token from the config file, or from the ASANA_TOKEN env var."""
    return _read_config_key("asana_token", "ASANA_TOKEN")
```

- [ ] **Step 4: Rodar os testes novos e a suíte inteira**

Run: `.venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS — 142 anteriores + 6 novos = 148

- [ ] **Step 5: Commit**

```bash
git add daemon/claude_usage_daemon.py daemon/tests/test_macos_alt_config.py
git commit -m "refactor(daemon): extrai _read_config_key do _read_asana_token"
```

---

### Task 2: Detecção do provider ativo

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (adicionar após `_read_config_key`)
- Test: `daemon/tests/test_macos_alt_provider.py` (criar)

**Interfaces:**
- Consumes: nada de tasks anteriores
- Produces:
  - `PROVIDER_PREFIXES: list[tuple[str, str]]`
  - `provider_from_model(name: str) -> str | None` — retorna `"claude"`, `"ds"`, `"kimi"` ou `None`
  - `active_provider() -> tuple[str, str]` — `(provider, motivo)`; provider sempre um de `"claude"|"ds"|"kimi"`

- [ ] **Step 1: Escrever os testes que falham**

```python
# daemon/tests/test_macos_alt_provider.py
"""Detecção do provider realmente em uso (transcripts > models.json > default)."""
import datetime as dt
import json

import daemon.claude_usage_daemon as mod
from daemon.claude_usage_daemon import active_provider, provider_from_model


def _iso(delta_secs: int = 0) -> str:
    t = dt.datetime.now(dt.timezone.utc) - dt.timedelta(seconds=delta_secs)
    return t.strftime("%Y-%m-%dT%H:%M:%S.000Z")


def _transcript(root, name: str, model: str, age_secs: int = 5) -> None:
    """Grava um .jsonl com uma mensagem assistant carregando `model`."""
    d = root / "proj"
    d.mkdir(parents=True, exist_ok=True)
    f = d / f"{name}.jsonl"
    f.write_text(json.dumps({
        "timestamp": _iso(age_secs),
        "message": {"model": model, "usage": {"input_tokens": 1}},
    }) + "\n")


def _models_json(root, provider: str, model_id: str):
    p = root / "models.json"
    p.write_text(json.dumps({"current_model": {"id": model_id, "provider": provider}}))
    return p


def test_prefixos_mapeiam_para_provider():
    assert provider_from_model("claude-opus-5") == "claude"
    assert provider_from_model("opus") == "claude"
    assert provider_from_model("sonnet") == "claude"
    assert provider_from_model("haiku") == "claude"
    assert provider_from_model("deepseek-v4-pro") == "ds"
    assert provider_from_model("kimi-k3") == "kimi"
    assert provider_from_model("moonshot-v1") == "kimi"
    assert provider_from_model("gpt-5") is None
    assert provider_from_model("") is None


def test_transcript_recente_vence(tmp_path, monkeypatch):
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "projects")
    monkeypatch.setattr(mod, "MODELS_JSON", _models_json(tmp_path, "anthropic", "claude-opus-5"))
    _transcript(tmp_path / "projects", "a", "deepseek-v4-pro", age_secs=10)
    prov, motivo = active_provider()
    assert prov == "ds"
    assert "transcript" in motivo


def test_transcript_mais_novo_ganha_do_mais_velho(tmp_path, monkeypatch):
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "projects")
    monkeypatch.setattr(mod, "MODELS_JSON", tmp_path / "nao-existe.json")
    _transcript(tmp_path / "projects", "velho", "deepseek-v4-pro", age_secs=600)
    _transcript(tmp_path / "projects", "novo", "claude-opus-5", age_secs=5)
    assert active_provider()[0] == "claude"


def test_transcript_antigo_cai_no_models_json(tmp_path, monkeypatch):
    """Fora da janela de 15 min o transcript não conta."""
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "projects")
    monkeypatch.setattr(mod, "MODELS_JSON", _models_json(tmp_path, "kimi", "kimi-k3"))
    _transcript(tmp_path / "projects", "a", "deepseek-v4-pro", age_secs=3600)
    import os
    f = tmp_path / "projects" / "proj" / "a.jsonl"
    old = dt.datetime.now().timestamp() - 3600
    os.utime(f, (old, old))
    prov, motivo = active_provider()
    assert prov == "kimi"
    assert "models.json" in motivo


def test_sem_transcript_e_sem_models_json_assume_claude(tmp_path, monkeypatch):
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "vazio")
    monkeypatch.setattr(mod, "MODELS_JSON", tmp_path / "nao-existe.json")
    prov, motivo = active_provider()
    assert prov == "claude"
    assert "default" in motivo


def test_synthetic_e_ignorado(tmp_path, monkeypatch):
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "projects")
    monkeypatch.setattr(mod, "MODELS_JSON", tmp_path / "nao-existe.json")
    _transcript(tmp_path / "projects", "a", "<synthetic>", age_secs=1)
    _transcript(tmp_path / "projects", "b", "deepseek-v4-pro", age_secs=30)
    assert active_provider()[0] == "ds"


def test_modelo_desconhecido_nao_classifica(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(mod, "PROJECTS_DIR", tmp_path / "projects")
    monkeypatch.setattr(mod, "MODELS_JSON", tmp_path / "nao-existe.json")
    _transcript(tmp_path / "projects", "a", "llama-4-405b", age_secs=1)
    prov, _ = active_provider()
    assert prov == "claude"                      # cai no default, não inventa
    assert "llama-4-405b" in capsys.readouterr().out   # mas avisa
```

- [ ] **Step 2: Rodar e confirmar que falha**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_provider.py -q`
Expected: FAIL — `ImportError: cannot import name 'active_provider'`

- [ ] **Step 3: Implementar**

Adicionar as constantes junto das outras (perto de `CONFIG_FILE`, linha ~70):

```python
PROJECTS_DIR = Path.home() / ".claude" / "projects"
MODELS_JSON = Path.home() / ".claude" / "models" / "models.json"
PROVIDER_RECENT_SECS = 15 * 60   # transcript mais velho que isso não conta
_TRANSCRIPT_TAIL_BYTES = 64 * 1024   # a mensagem mais nova está no fim do arquivo

# Prefixo do campo `model` no transcript -> provider. Ordem não importa;
# os prefixos são disjuntos.
PROVIDER_PREFIXES = [
    ("claude", "claude"), ("opus", "claude"), ("sonnet", "claude"), ("haiku", "claude"),
    ("deepseek", "ds"),
    ("kimi", "kimi"), ("moonshot", "kimi"),
]
```

E as funções (depois de `_read_config_key`):

```python
def provider_from_model(name: str) -> str | None:
    """Mapeia o `model` de um transcript para um provider, ou None."""
    n = (name or "").lower()
    for prefix, prov in PROVIDER_PREFIXES:
        if n.startswith(prefix):
            return prov
    return None


def _newest_model_in_transcripts() -> tuple[str | None, float]:
    """(modelo da mensagem mais nova, epoch) entre transcripts recentes.

    Só abre arquivos com mtime dentro da janela, e lê apenas a cauda de cada um
    — a mensagem mais nova está no fim, e os transcripts chegam a vários MB.
    """
    now = time.time()
    best_model, best_ts = None, 0.0
    unknown: set[str] = set()
    try:
        candidates = list(PROJECTS_DIR.rglob("*.jsonl"))
    except OSError:
        return None, 0.0
    for f in candidates:
        try:
            if now - f.stat().st_mtime > PROVIDER_RECENT_SECS:
                continue
            with f.open("rb") as fh:
                fh.seek(0, os.SEEK_END)
                size = fh.tell()
                fh.seek(max(0, size - _TRANSCRIPT_TAIL_BYTES))
                chunk = fh.read().decode("utf-8", "replace")
        except OSError:
            continue
        lines = chunk.splitlines()
        if size > _TRANSCRIPT_TAIL_BYTES and lines:
            lines = lines[1:]        # a primeira pode estar truncada no meio
        for line in lines:
            if '"model"' not in line:
                continue
            try:
                d = json.loads(line)
            except ValueError:
                continue
            model = (d.get("message") or {}).get("model")
            ts = d.get("timestamp")
            if not model or not ts or model == "<synthetic>":
                continue
            try:
                epoch = dt.datetime.fromisoformat(
                    ts.replace("Z", "+00:00")).timestamp()
            except ValueError:
                continue
            if provider_from_model(model) is None:
                unknown.add(model)
                continue
            if epoch > best_ts:
                best_model, best_ts = model, epoch
    if unknown:
        log(f"Provider detection: modelos sem mapeamento ignorados: {sorted(unknown)}")
    return best_model, best_ts


def active_provider() -> tuple[str, str]:
    """(provider, motivo) — qual provider está realmente sendo usado.

    O transcript é a fonte de verdade porque `models.json` grava o modelo
    *escolhido* no /models, e os wrappers claude-ds / claude-kimi definem as
    variáveis de ambiente por sessão sem tocar nesse arquivo.
    """
    model, ts = _newest_model_in_transcripts()
    if model:
        prov = provider_from_model(model)
        if prov:
            return prov, f"transcript ({model}, {int(time.time() - ts)}s atrás)"
    try:
        cur = json.loads(MODELS_JSON.read_text(encoding="utf-8"))["current_model"]
        prov = {"anthropic": "claude", "deepseek": "ds", "kimi": "kimi"}.get(
            cur.get("provider", ""))
        if prov:
            return prov, f"models.json -> {cur.get('provider')}/{cur.get('id')}"
    except Exception:
        pass
    return "claude", "default (sem transcript recente nem models.json)"
```

Garantir que `import datetime as dt` e `import os` existem no topo do arquivo; adicionar se faltarem.

- [ ] **Step 4: Rodar os testes**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_provider.py -q && .venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS nos 8 novos; suíte total 156

- [ ] **Step 5: Commit**

```bash
git add daemon/claude_usage_daemon.py daemon/tests/test_macos_alt_provider.py
git commit -m "feat(daemon): detecta provider ativo por transcript com fallback no models.json"
```

---

### Task 3: Parsers e fetchers de saldo (DeepSeek e Kimi)

Parsing separado de I/O: o parser é puro e ganha testes densos; o fetcher ganha um teste de caminho feliz e um de erro.

**Files:**
- Modify: `daemon/claude_usage_daemon.py`
- Test: `daemon/tests/test_macos_alt_balance.py` (criar)

**Interfaces:**
- Consumes: `_read_config_key` (Task 1)
- Produces:
  - `parse_deepseek_balance(body: dict) -> dict | None`
  - `parse_kimi_balance(body: dict) -> dict | None`
  - `async fetch_balance(provider: str) -> dict | None` — `provider` é `"ds"` ou `"kimi"`
  - Retornos têm a forma `{"k": "bal", "p": <prov>, "v": <float>, "cur": <str>}`

- [ ] **Step 1: Escrever os testes que falham**

```python
# daemon/tests/test_macos_alt_balance.py
"""Saldo dos providers de crédito — parsing puro + fetch com I/O mockado."""
from unittest.mock import AsyncMock, MagicMock, patch

import pytest

import daemon.claude_usage_daemon as mod
from daemon.claude_usage_daemon import (fetch_balance, parse_deepseek_balance,
                                        parse_kimi_balance)

# Corpo real capturado da API em 2026-08-04
DS_BODY = {"is_available": True, "balance_infos": [
    {"currency": "USD", "total_balance": "21.88",
     "granted_balance": "0.00", "topped_up_balance": "21.88"}]}
KIMI_BODY = {"code": 0, "data": {"available_balance": 0, "voucher_balance": 0,
                                 "cash_balance": -0.42422},
             "scode": "0x0", "status": True}


def test_parse_deepseek_corpo_real():
    assert parse_deepseek_balance(DS_BODY) == {
        "k": "bal", "p": "ds", "v": 21.88, "cur": "USD"}


def test_parse_deepseek_arredonda_para_centavos():
    body = {"balance_infos": [{"currency": "USD", "total_balance": "3.14159"}]}
    assert parse_deepseek_balance(body)["v"] == 3.14


def test_parse_deepseek_sem_balance_infos():
    assert parse_deepseek_balance({"is_available": True, "balance_infos": []}) is None
    assert parse_deepseek_balance({}) is None


def test_parse_deepseek_valor_nao_numerico():
    assert parse_deepseek_balance(
        {"balance_infos": [{"currency": "USD", "total_balance": "n/a"}]}) is None


def test_parse_kimi_corpo_real_usa_available_balance():
    """Decisão do spec: available_balance, não cash_balance."""
    assert parse_kimi_balance(KIMI_BODY) == {
        "k": "bal", "p": "kimi", "v": 0.0, "cur": "USD"}


def test_parse_kimi_com_saldo():
    body = {"data": {"available_balance": 12.5, "cash_balance": 12.5}}
    assert parse_kimi_balance(body)["v"] == 12.5


def test_parse_kimi_sem_data():
    assert parse_kimi_balance({"code": 0}) is None
    assert parse_kimi_balance({}) is None


def _fake_client(status: int, body: dict):
    """Context manager async que devolve uma resposta fixa em .get()."""
    resp = MagicMock()
    resp.status_code = status
    resp.json.return_value = body
    client = MagicMock()
    client.get = AsyncMock(return_value=resp)
    ctx = MagicMock()
    ctx.__aenter__ = AsyncMock(return_value=client)
    ctx.__aexit__ = AsyncMock(return_value=False)
    return ctx


@pytest.mark.asyncio
async def test_fetch_deepseek_caminho_feliz(monkeypatch):
    monkeypatch.setattr(mod, "_read_config_key", lambda *a, **k: "sk-x")
    with patch.object(mod.httpx, "AsyncClient", return_value=_fake_client(200, DS_BODY)):
        assert (await fetch_balance("ds"))["v"] == 21.88


@pytest.mark.asyncio
async def test_fetch_kimi_caminho_feliz(monkeypatch):
    monkeypatch.setattr(mod, "_read_config_key", lambda *a, **k: "sk-x")
    with patch.object(mod.httpx, "AsyncClient", return_value=_fake_client(200, KIMI_BODY)):
        assert (await fetch_balance("kimi"))["p"] == "kimi"


@pytest.mark.asyncio
async def test_fetch_sem_chave_retorna_none(monkeypatch):
    monkeypatch.setattr(mod, "_read_config_key", lambda *a, **k: None)
    assert await fetch_balance("ds") is None


@pytest.mark.asyncio
async def test_fetch_http_401_retorna_none(monkeypatch):
    monkeypatch.setattr(mod, "_read_config_key", lambda *a, **k: "sk-x")
    with patch.object(mod.httpx, "AsyncClient", return_value=_fake_client(401, {})):
        assert await fetch_balance("ds") is None


@pytest.mark.asyncio
async def test_fetch_excecao_de_rede_retorna_none(monkeypatch):
    monkeypatch.setattr(mod, "_read_config_key", lambda *a, **k: "sk-x")
    ctx = MagicMock()
    ctx.__aenter__ = AsyncMock(side_effect=mod.httpx.ConnectError("boom"))
    ctx.__aexit__ = AsyncMock(return_value=False)
    with patch.object(mod.httpx, "AsyncClient", return_value=ctx):
        assert await fetch_balance("ds") is None


@pytest.mark.asyncio
async def test_provider_desconhecido_retorna_none():
    assert await fetch_balance("claude") is None
```

- [ ] **Step 2: Rodar e confirmar que falha**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_balance.py -q`
Expected: FAIL — `ImportError: cannot import name 'parse_deepseek_balance'`

- [ ] **Step 3: Implementar**

Constantes junto das outras URLs (perto de `API_URL`):

```python
DEEPSEEK_BALANCE_URL = "https://api.deepseek.com/user/balance"
KIMI_BALANCE_URL = "https://api.moonshot.ai/v1/users/me/balance"
BALANCE_TIMEOUT = 15.0
```

Funções (depois de `active_provider`):

```python
def parse_deepseek_balance(body: dict) -> dict | None:
    """{"balance_infos":[{"currency","total_balance",...}]} -> objeto `alt`."""
    infos = (body or {}).get("balance_infos") or []
    if not infos:
        return None
    info = infos[0]
    try:
        v = round(float(info.get("total_balance")), 2)
    except (TypeError, ValueError):
        return None
    return {"k": "bal", "p": "ds", "v": v,
            "cur": str(info.get("currency") or "USD")}


def parse_kimi_balance(body: dict) -> dict | None:
    """{"data":{"available_balance",...}} -> objeto `alt`.

    Usa available_balance (o que a API declara como gastável). cash_balance
    pode ser negativo e é deliberadamente ignorado — ver spec, Suposições #2.
    A API não informa moeda; USD é suposição documentada (Suposições #1).
    """
    data = (body or {}).get("data")
    if not isinstance(data, dict) or "available_balance" not in data:
        return None
    try:
        v = round(float(data.get("available_balance")), 2)
    except (TypeError, ValueError):
        return None
    return {"k": "bal", "p": "kimi", "v": v, "cur": "USD"}


_BALANCE_PROVIDERS = {
    "ds":   (DEEPSEEK_BALANCE_URL, "deepseek_api_key", "DEEPSEEK_API_KEY",
             parse_deepseek_balance),
    "kimi": (KIMI_BALANCE_URL, "moonshot_api_key", "MOONSHOT_API_KEY",
             parse_kimi_balance),
}


async def fetch_balance(provider: str) -> dict | None:
    """Consulta o saldo de um provider de crédito. None em qualquer falha."""
    spec = _BALANCE_PROVIDERS.get(provider)
    if spec is None:
        return None
    url, cfg_key, env_var, parser = spec
    key = _read_config_key(cfg_key, env_var)
    if not key:
        log(f"Saldo {provider}: sem chave configurada ({cfg_key} no config "
            f"ou {env_var} no ambiente); pulando")
        return None
    try:
        async with httpx.AsyncClient(timeout=BALANCE_TIMEOUT) as c:
            r = await c.get(url, headers={"Authorization": f"Bearer {key}"})
    except (httpx.HTTPError, OSError) as e:
        log(f"Saldo {provider}: falha de rede: {e}")
        return None
    if r.status_code != 200:
        log(f"Saldo {provider}: HTTP {r.status_code}")
        return None
    try:
        alt = parser(r.json())
    except ValueError:
        log(f"Saldo {provider}: resposta não é JSON válido")
        return None
    if alt is None:
        log(f"Saldo {provider}: resposta sem os campos esperados")
    return alt
```

- [ ] **Step 4: Rodar os testes**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_balance.py -q && .venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS nos 14 novos; suíte total 170

- [ ] **Step 5: Commit**

```bash
git add daemon/claude_usage_daemon.py daemon/tests/test_macos_alt_balance.py
git commit -m "feat(daemon): busca saldo da DeepSeek e da Kimi"
```

---

### Task 4: Crédito avulso a partir dos headers da Anthropic

Os headers `overage-*` já chegam hoje e são descartados: `poll_api` escolhe entre o bloco pro e o bloco overage pela presença de `5h-utilization`, e numa conta Pro o bloco overage nunca roda.

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (nova função + 3 linhas em `poll_api`, após a montagem do `payload`, antes do `return`)
- Test: `daemon/tests/test_macos_alt_overage.py` (criar)

**Interfaces:**
- Consumes: nada
- Produces: `alt_from_headers(headers: Mapping[str, str]) -> dict | None` — forma `{"k":"ovg","p":"claude","v":int,"rd":str,"blk":bool}`

- [ ] **Step 1: Escrever os testes que falham**

```python
# daemon/tests/test_macos_alt_overage.py
"""Crédito avulso (overage) extraído dos headers de rate-limit."""
from daemon.claude_usage_daemon import alt_from_headers

# Headers reais da conta do usuário em 2026-08-04 (cota semanal estourada,
# crédito avulso em uso e disponível).
REAIS = {
    "anthropic-ratelimit-unified-5h-status": "allowed",
    "anthropic-ratelimit-unified-5h-utilization": "0.0",
    "anthropic-ratelimit-unified-7d-status": "rejected",
    "anthropic-ratelimit-unified-7d-utilization": "1.0",
    "anthropic-ratelimit-unified-status": "rejected",
    "anthropic-ratelimit-unified-overage-in-use": "true",
    "anthropic-ratelimit-unified-overage-status": "allowed",
    "anthropic-ratelimit-unified-overage-utilization": "0.0",
    "anthropic-ratelimit-unified-overage-reset": "1788220800",
}


def test_headers_reais_produzem_alt():
    alt = alt_from_headers(REAIS)
    assert alt["k"] == "ovg"
    assert alt["p"] == "claude"
    assert alt["v"] == 0
    assert alt["blk"] is False
    assert alt["rd"]                      # data formatada, fuso local


def test_sem_overage_in_use_nao_emite_alt():
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-in-use": "false"})
    assert alt_from_headers(h) is None
    assert alt_from_headers({}) is None


def test_utilizacao_convertida_para_percentual():
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-utilization": "0.42"})
    assert alt_from_headers(h)["v"] == 42


def test_utilizacao_acima_de_um_e_clampada():
    """A Anthropic já foi observada devolvendo 1.05 numa janela esgotada."""
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-utilization": "1.05"})
    assert alt_from_headers(h)["v"] == 100


def test_status_rejected_marca_bloqueio():
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-status": "rejected"})
    alt = alt_from_headers(h)
    assert alt["blk"] is True


def test_reset_ilegivel_deixa_data_vazia():
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-reset": "nao-numero"})
    assert alt_from_headers(h)["rd"] == ""


def test_data_formatada_sem_percent_menos_d():
    """Portabilidade: %-d não existe no Windows. Formato "Mon D"."""
    import re
    h = dict(REAIS, **{"anthropic-ratelimit-unified-overage-reset": "1788220800"})
    assert re.fullmatch(r"[A-Z][a-z]{2} \d{1,2}", alt_from_headers(h)["rd"])


def test_utilizacao_ausente_assume_zero():
    h = {k: v for k, v in REAIS.items() if "overage-utilization" not in k}
    assert alt_from_headers(h)["v"] == 0
```

- [ ] **Step 2: Rodar e confirmar que falha**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_overage.py -q`
Expected: FAIL — `ImportError: cannot import name 'alt_from_headers'`

- [ ] **Step 3: Implementar**

```python
def alt_from_headers(headers) -> dict | None:
    """Extrai o estado de crédito avulso dos headers de rate-limit.

    `overage-in-use: true` é o gatilho — nada de heurística. Os headers
    `overage-*` já chegavam antes desta feature e eram descartados porque
    poll_api escolhia o bloco pro pela presença de `5h-utilization`.
    """
    def hdr(name: str, default: str = "") -> str:
        return headers.get(f"anthropic-ratelimit-unified-{name}", default)

    if hdr("overage-in-use", "false").strip().lower() != "true":
        return None

    try:
        pct = max(0, min(100, int(round(float(hdr("overage-utilization", "0")) * 100))))
    except ValueError:
        pct = 0

    rd = ""
    try:
        d = dt.datetime.fromtimestamp(float(hdr("overage-reset")))
        rd = f"{d:%b} {d.day}"     # sem %-d: não é portável para Windows
    except (ValueError, OSError, OverflowError):
        pass

    return {"k": "ovg", "p": "claude", "v": pct, "rd": rd,
            "blk": hdr("overage-status", "allowed").strip().lower() != "allowed"}
```

Em `poll_api`, imediatamente antes de `return payload` (após a linha
`payload["ch"] = _cache_hit_from_resp(resp)`), acrescentar:

```python
    # Crédito avulso: aditivo, não troca o bloco pro/enterprise. A conta
    # segue "pro" e s/sr/w/wr continuam intactos.
    ovg = alt_from_headers(resp.headers)
    if ovg is not None:
        payload["alt"] = ovg
```

- [ ] **Step 4: Rodar os testes**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_overage.py -q && .venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS nos 8 novos; suíte total 178

- [ ] **Step 5: Commit**

```bash
git add daemon/claude_usage_daemon.py daemon/tests/test_macos_alt_overage.py
git commit -m "feat(daemon): emite alt de credito avulso a partir dos headers overage"
```

---

### Task 5: Orquestração do `alt` — tabela de gatilho e cache de 5 min

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (`poll_active_payload`, linha ~1150)
- Test: `daemon/tests/test_macos_alt_trigger.py` (criar)

**Interfaces:**
- Consumes: `active_provider` (Task 2), `fetch_balance` (Task 3), `alt_from_headers` via `poll_api` (Task 4)
- Produces: `async attach_alt(payload: dict, *, now: float | None = None) -> None` — mutação in-place; remove `alt` quando não deve haver

- [ ] **Step 1: Escrever os testes que falham**

```python
# daemon/tests/test_macos_alt_trigger.py
"""Tabela de gatilho do campo `alt` — uma linha, um teste."""
from unittest.mock import AsyncMock

import pytest

import daemon.claude_usage_daemon as mod
from daemon.claude_usage_daemon import attach_alt

BAL_DS = {"k": "bal", "p": "ds", "v": 21.88, "cur": "USD"}
OVG = {"k": "ovg", "p": "claude", "v": 0, "rd": "Aug 31", "blk": False}


@pytest.fixture(autouse=True)
def _limpa_cache(monkeypatch):
    monkeypatch.setattr(mod, "_bal_cache", None)
    monkeypatch.setattr(mod, "_bal_cache_at", 0.0)
    monkeypatch.setattr(mod, "_bal_last_poll", 0.0)
    monkeypatch.setattr(mod, "_bal_cache_provider", None)   # sem isto o teste
    #  de troca de provider vaza estado do teste anterior e passa por acidente


@pytest.mark.asyncio
async def test_claude_com_cota_nao_emite_alt(monkeypatch):
    """A linha mais importante da tabela: nada muda no caminho de hoje."""
    monkeypatch.setattr(mod, "active_provider", lambda: ("claude", "teste"))
    payload = {"s": 3, "w": 0}
    await attach_alt(payload, now=1000.0)
    assert "alt" not in payload


@pytest.mark.asyncio
async def test_claude_com_overage_mantem_o_alt_dos_headers(monkeypatch):
    monkeypatch.setattr(mod, "active_provider", lambda: ("claude", "teste"))
    payload = {"s": 0, "w": 100, "alt": dict(OVG)}
    await attach_alt(payload, now=1000.0)
    assert payload["alt"] == OVG


@pytest.mark.asyncio
async def test_provider_de_credito_emite_saldo(monkeypatch):
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(BAL_DS)))
    payload = {"s": 0}
    await attach_alt(payload, now=1000.0)
    assert payload["alt"] == BAL_DS


@pytest.mark.asyncio
async def test_saldo_vence_o_overage(monkeypatch):
    """Provider de crédito ativo: o saldo dele é o que importa agora."""
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(BAL_DS)))
    payload = {"alt": dict(OVG)}
    await attach_alt(payload, now=1000.0)
    assert payload["alt"]["k"] == "bal"


@pytest.mark.asyncio
async def test_sem_chave_remove_o_alt(monkeypatch):
    """Provider de crédito sem chave: cai no comportamento de hoje."""
    monkeypatch.setattr(mod, "active_provider", lambda: ("kimi", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=None))
    payload = {"alt": dict(OVG)}
    await attach_alt(payload, now=1000.0)
    assert "alt" not in payload


@pytest.mark.asyncio
async def test_cache_evita_refetch_dentro_de_5_min(monkeypatch):
    fetch = AsyncMock(return_value=dict(BAL_DS))
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", fetch)
    p1, p2 = {}, {}
    await attach_alt(p1, now=1000.0)
    await attach_alt(p2, now=1000.0 + 120)       # 2 min depois
    assert fetch.await_count == 1
    assert p2["alt"] == BAL_DS


@pytest.mark.asyncio
async def test_refetch_depois_de_5_min(monkeypatch):
    fetch = AsyncMock(return_value=dict(BAL_DS))
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", fetch)
    await attach_alt({}, now=1000.0)
    await attach_alt({}, now=1000.0 + 301)
    assert fetch.await_count == 2


@pytest.mark.asyncio
async def test_falha_reusa_cache_por_ate_15_min(monkeypatch):
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(BAL_DS)))
    await attach_alt({}, now=1000.0)
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=None))
    p = {}
    await attach_alt(p, now=1000.0 + 600)        # 10 min: ainda vale
    assert p["alt"] == BAL_DS


@pytest.mark.asyncio
async def test_falha_alem_de_15_min_descarta_cache(monkeypatch):
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(BAL_DS)))
    await attach_alt({}, now=1000.0)
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=None))
    p = {}
    await attach_alt(p, now=1000.0 + 1000)       # 16 min: velho demais
    assert "alt" not in p


@pytest.mark.asyncio
async def test_troca_de_provider_invalida_o_cache(monkeypatch):
    """Cache da DeepSeek não pode aparecer como saldo da Kimi."""
    monkeypatch.setattr(mod, "active_provider", lambda: ("ds", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(BAL_DS)))
    await attach_alt({}, now=1000.0)
    kimi = {"k": "bal", "p": "kimi", "v": 0.0, "cur": "USD"}
    monkeypatch.setattr(mod, "active_provider", lambda: ("kimi", "teste"))
    monkeypatch.setattr(mod, "fetch_balance", AsyncMock(return_value=dict(kimi)))
    p = {}
    await attach_alt(p, now=1000.0 + 10)         # dentro da janela de cache
    assert p["alt"]["p"] == "kimi"
```

- [ ] **Step 2: Rodar e confirmar que falha**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_trigger.py -q`
Expected: FAIL — `ImportError: cannot import name 'attach_alt'`

- [ ] **Step 3: Implementar**

Constantes e estado de módulo (junto de `_asana_cache`, linha ~101):

```python
BAL_POLL_SECS = 300        # saldo muda devagar
BAL_STALE_SECS = 900       # depois disso, um saldo velho não vale mais nada
_bal_cache: dict | None = None
_bal_cache_at: float = 0.0
_bal_last_poll: float = 0.0
_bal_cache_provider: str | None = None
```

Função (depois de `alt_from_headers`):

```python
async def attach_alt(payload: dict, *, now: float | None = None) -> None:
    """Decide o campo `alt` do payload, in-place.

    Tabela de gatilho (spec 2026-08-04):
      provider de crédito + chave     -> saldo restante
      claude + overage-in-use         -> mantém o alt que poll_api já pôs
      claude com cota                 -> nenhum alt
      provider de crédito sem chave   -> nenhum alt
    """
    global _bal_cache, _bal_cache_at, _bal_last_poll, _bal_cache_provider
    now = time.time() if now is None else now

    provider, motivo = active_provider()
    if provider == "claude":
        # Nada a fazer: se houver crédito avulso, poll_api já pôs o alt;
        # se não houver, o campo simplesmente não existe.
        return

    if _bal_cache_provider != provider:
        _bal_cache, _bal_cache_at, _bal_last_poll = None, 0.0, 0.0
        _bal_cache_provider = provider
        log(f"Provider ativo mudou para {provider} ({motivo})")

    if now - _bal_last_poll >= BAL_POLL_SECS:
        _bal_last_poll = now
        fresh = await fetch_balance(provider)
        if fresh is not None:
            _bal_cache, _bal_cache_at = fresh, now

    if _bal_cache is not None and now - _bal_cache_at <= BAL_STALE_SECS:
        payload["alt"] = dict(_bal_cache)
    else:
        payload.pop("alt", None)
        if _bal_cache is not None:
            log(f"Saldo {provider}: último valor tem mais de "
                f"{BAL_STALE_SECS // 60} min; omitindo alt")
            _bal_cache = None
```

Ligar em `poll_active_payload`, logo após `await _enrich_extra_screens(...)`:

```python
    await attach_alt(active_payload)
```

- [ ] **Step 4: Rodar os testes**

Run: `.venv/bin/python -m pytest daemon/tests/test_macos_alt_trigger.py -q && .venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS nos 10 novos; suíte total 188

- [ ] **Step 5: Commit**

```bash
git add daemon/claude_usage_daemon.py daemon/tests/test_macos_alt_trigger.py
git commit -m "feat(daemon): orquestra o campo alt com cache de 5min e tabela de gatilho"
```

---

### Task 6: Firmware — comando serial `feed` e congelamento da animação

Isto vem **antes** da mudança de UI de propósito: é a ferramenta que transforma o invariante "nada muda" em teste verificável. Hoje é impossível: o firmware tem 5 comandos seriais e nenhum injeta payload (`main.cpp:253-267`), então a tela sempre depende do último write do daemon e de valores ao vivo.

**Files:**
- Modify: `firmware/src/main.cpp:211` (`CMD_BUF_SIZE`), `firmware/src/main.cpp:253-267` (`check_serial_cmd`)
- Modify: `firmware/src/ui.h:29`, `firmware/src/ui.cpp:1584` (`ui_tick_anim`)
- Create: `tools/compare_screen.py`

**Interfaces:**
- Consumes: `parse_json(const char*, UsageData*)` e `static UsageData usage` (ambos já em `main.cpp`)
- Produces:
  - serial: `feed <json>` → injeta payload e redesenha; `freeze` / `unfreeze` → controla a linha animada
  - `void ui_freeze_anim(bool frozen);` em `ui.h`
  - `tools/compare_screen.py <a.png> <b.png> [--mask x,y,w,h ...]` → exit 0 se idênticas fora das máscaras, 1 se não, e imprime contagem + bbox

- [ ] **Step 1: Aumentar o buffer e implementar os comandos**

`CMD_BUF_SIZE` é 64 hoje — um payload real tem ~300 bytes e seria truncado.

```cpp
// main.cpp:211
#define CMD_BUF_SIZE 512   // cabe um payload de usage inteiro (comando `feed`)
```

Em `check_serial_cmd`, acrescentar os três ramos (mantendo os existentes):

```cpp
            else if (strcmp(cmd_buf, "freeze") == 0)   ui_freeze_anim(true);
            else if (strcmp(cmd_buf, "unfreeze") == 0) ui_freeze_anim(false);
            else if (strncmp(cmd_buf, "feed ", 5) == 0) {
                // Injeta um payload pelo mesmo caminho de um write BLE, para
                // que a captura de tela seja determinística nos testes.
                if (parse_json(cmd_buf + 5, &usage)) {
                    ui_update(&usage);
                    Serial.println("FEED_OK");
                } else {
                    Serial.println("FEED_BAD_JSON");
                }
            }
```

- [ ] **Step 2: Implementar o congelamento da animação**

Em `ui.h`, junto de `ui_tick_anim`:

```cpp
// Congela a linha de status animada num texto fixo, para captura de tela
// determinística. Sem isto, duas capturas consecutivas diferem sozinhas.
void ui_freeze_anim(bool frozen);
```

Em `ui.cpp`, ao lado dos outros estáticos de animação (perto da linha 256):

```cpp
static bool anim_frozen = false;
```

E no início de `ui_tick_anim`, depois do bloco de `SCREEN_USAGE`/`splash` já existente e antes do resto:

```cpp
    if (anim_frozen) return;
```

Implementação, junto das outras funções públicas de `ui.cpp`:

```cpp
void ui_freeze_anim(bool frozen) {
    anim_frozen = frozen;
    if (frozen && lbl_anim) lv_label_set_text(lbl_anim, "-- frozen --");
}
```

- [ ] **Step 3: Escrever o comparador com máscaras**

```python
#!/usr/bin/env python3
"""compare_screen.py — diff de screenshots com regiões mascaradas.

Duas capturas do mesmo estado diferem sozinhas por causa de elementos ao vivo
(ver docs/baselines/usage-screen/README.md). Este comparador ignora as regiões
declaradas e reporta o resto.

Uso:
  compare_screen.py a.png b.png --mask 412,30,48,48 --mask 0,425,480,55
Saída: exit 0 se idênticas fora das máscaras; 1 caso contrário.
"""
import argparse
import sys

from PIL import Image


def parse_mask(s: str) -> tuple[int, int, int, int]:
    parts = [int(p) for p in s.split(",")]
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("máscara precisa ser x,y,w,h")
    return tuple(parts)                                    # type: ignore[return-value]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--mask", type=parse_mask, action="append", default=[])
    args = ap.parse_args()

    a = Image.open(args.a).convert("RGB")
    b = Image.open(args.b).convert("RGB")
    if a.size != b.size:
        print(f"FALHA: tamanhos diferentes {a.size} vs {b.size}")
        return 1

    masked = set()
    for x, y, w, h in args.mask:
        for yy in range(y, min(y + h, a.height)):
            for xx in range(x, min(x + w, a.width)):
                masked.add((xx, yy))

    pa, pb = a.load(), b.load()
    diff = [(x, y) for y in range(a.height) for x in range(a.width)
            if (x, y) not in masked and pa[x, y] != pb[x, y]]

    total = a.width * a.height - len(masked)
    if not diff:
        print(f"OK: idênticas em {total} pixels comparados "
              f"({len(masked)} mascarados)")
        return 0
    xs = [p[0] for p in diff]
    ys = [p[1] for p in diff]
    print(f"FALHA: {len(diff)} de {total} pixels diferem")
    print(f"  bbox x {min(xs)}-{max(xs)}  y {min(ys)}-{max(ys)}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
```

- [ ] **Step 4: Compilar, flashar e verificar determinismo**

```bash
pio run -d firmware -e waveshare_amoled_216
pio run -d firmware -e waveshare_amoled_216 -t upload --upload-port /dev/cu.usbmodem101
```

Com a placa no USB, injetar um payload fixo, congelar a animação e capturar duas vezes:

```bash
PAYLOAD='{"s":3,"sr":260,"w":0,"wr":9120,"st":"allowed","acct":"pro","ok":true,"c":0,"ch":0}'
python3 - <<EOF
import serial, time
s = serial.Serial("/dev/cu.usbmodem101", 115200, timeout=2); time.sleep(2)
s.write(b"freeze\n"); time.sleep(0.3)
s.write(b'feed $PAYLOAD\n'); print(s.readline())
EOF
./screenshot.sh /tmp/det_a.png && ./screenshot.sh /tmp/det_b.png
.venv/bin/python tools/compare_screen.py /tmp/det_a.png /tmp/det_b.png --mask 412,30,48,48
```

Expected: `FEED_OK`, e o comparador imprime **OK** — mascarando apenas o ícone de bateria. Este é o ganho da task: as 5 regiões voláteis do README caem para 1.

- [ ] **Step 5: Capturar o baseline determinístico e commitar**

```bash
./screenshot.sh docs/baselines/usage-screen/2026-08-05-no-alt-fed-480x480.png
git add firmware/src/main.cpp firmware/src/ui.cpp firmware/src/ui.h \
        tools/compare_screen.py docs/baselines/usage-screen/
git commit -m "test(firmware): comando serial feed + congelamento da animacao para captura deterministica"
```

Atualizar `docs/baselines/usage-screen/README.md` no mesmo commit: registrar o baseline novo, o payload que o gerou, e que com `feed` + `freeze` só o ícone de bateria precisa de máscara.

---

### Task 7: Firmware — campos e parsing do `alt`

**Files:**
- Modify: `firmware/src/data.h:44-46` (adicionar antes do `};`)
- Modify: `firmware/src/main.cpp` (`parse_json`, ao lado do bloco `bd`)

**Interfaces:**
- Consumes: comando `feed` (Task 6) para verificar
- Produces: campos em `UsageData` — `has_alt`, `alt_kind`, `alt_provider`, `alt_value`, `alt_currency`, `alt_reset`, `alt_blocked`

- [ ] **Step 1: Adicionar os campos em `data.h`**

```cpp
    // Painel de sessão alternativo (SCREEN_USAGE) — saldo de provider de
    // crédito ou crédito avulso do Claude. has_alt=false => tela de sempre.
    bool has_alt;
    char alt_kind[4];        // "bal" = saldo restante | "ovg" = crédito avulso
    char alt_provider[8];    // "ds" | "kimi" | "claude"
    float alt_value;         // dinheiro (bal) ou percentual 0-100 (ovg)
    char alt_currency[8];    // moeda, só em "bal" (vem do daemon, nunca assumida)
    char alt_reset[12];      // data de reset formatada, só em "ovg"
    bool alt_blocked;        // crédito avulso esgotado
```

- [ ] **Step 2: Parsear em `main.cpp`**

No fim de `parse_json`, imediatamente após o bloco `JsonObject bd = doc["bd"];` e antes do `out->valid = true;`:

```cpp
    // Painel alternativo. Ausente é o caso normal: nenhuma mudança de tela.
    JsonObject alt = doc["alt"];
    if (alt) {
        out->has_alt = true;
        strlcpy(out->alt_kind,     alt["k"]   | "",      sizeof(out->alt_kind));
        strlcpy(out->alt_provider, alt["p"]   | "",      sizeof(out->alt_provider));
        out->alt_value = alt["v"] | 0.0f;
        strlcpy(out->alt_currency, alt["cur"] | "",      sizeof(out->alt_currency));
        strlcpy(out->alt_reset,    alt["rd"]  | "",      sizeof(out->alt_reset));
        out->alt_blocked = alt["blk"] | false;
    } else {
        out->has_alt = false;
        out->alt_kind[0] = '\0';
        out->alt_provider[0] = '\0';
        out->alt_value = 0.0f;
        out->alt_currency[0] = '\0';
        out->alt_reset[0] = '\0';
        out->alt_blocked = false;
    }
```

- [ ] **Step 3: Compilar e verificar que o parse não quebrou nada**

```bash
pio run -d firmware -e waveshare_amoled_216
pio run -d firmware -e waveshare_amoled_216 -t upload --upload-port /dev/cu.usbmodem101
```

Injetar um payload **com** `alt` e confirmar que a tela ainda é a de hoje (nenhuma UI foi escrita ainda — o parse não deve ter efeito visual):

```bash
python3 - <<'EOF'
import serial, time
s = serial.Serial("/dev/cu.usbmodem101", 115200, timeout=2); time.sleep(2)
s.write(b"freeze\n"); time.sleep(0.3)
s.write(b'feed {"s":3,"sr":260,"w":0,"wr":9120,"st":"allowed","acct":"pro","ok":true,"c":0,"ch":0,"alt":{"k":"bal","p":"ds","v":21.88,"cur":"USD"}}\n')
print(s.readline())
EOF
./screenshot.sh /tmp/alt_parse.png
.venv/bin/python tools/compare_screen.py \
  docs/baselines/usage-screen/2026-08-05-no-alt-fed-480x480.png /tmp/alt_parse.png \
  --mask 412,30,48,48
```

Expected: `FEED_OK` e **OK** no comparador — o parse existe mas ainda não desenha nada.

- [ ] **Step 4: Compilar os outros três envs**

```bash
for e in waveshare_amoled_18 waveshare_amoled_216_c6 waveshare_amoled_18_c6; do
  pio run -d firmware -e $e || echo "FALHOU: $e"
done
```

Expected: os quatro compilam (os campos são board-agnósticos, sem `#ifdef BOARD_*`).

- [ ] **Step 5: Commit**

```bash
git add firmware/src/data.h firmware/src/main.cpp
git commit -m "feat(firmware): parseia o objeto alt do payload"
```

---

### Task 8: Firmware — renderização do painel alternativo

**Files:**
- Modify: `firmware/src/ui.cpp:1433-1450` (bloco de seleção de modo) e `firmware/src/ui.cpp:1464-1476` (preenchimento do painel)

**Interfaces:**
- Consumes: campos `alt_*` de `UsageData` (Task 7); widgets existentes `lbl_session_pct`, `lbl_session_label`, `lbl_session_pct_sym`, `lbl_session_reset`, `lbl_spending_desc`, `lbl_spending_status`, `bar_session`
- Produces: nada consumido por tasks posteriores

- [ ] **Step 1: Substituir o `if (data->enterprise) { ... } else { ... }` de seleção de modo**

O bloco em `ui.cpp:1433-1450` passa a ter três ramos. **Antes** dos três, resetar o
que só o modo `alt` altera — assim qualquer transição entre modos volta ao estado
correto, inclusive `alt` → enterprise:

```cpp
    // Reset do que é exclusivo do modo alt, para que toda transição limpe
    // sozinha. Sem isto, sair do modo saldo deixaria a barra escondida e o
    // número vermelho, quebrando o invariante.
    lv_obj_clear_flag(bar_session, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(lbl_session_pct, COL_TEXT, 0);
    lv_obj_set_style_text_color(lbl_session_pct_sym, COL_TEXT, 0);
```

E os ramos, com o `alt` primeiro:

```cpp
    if (data->has_alt) {
        const bool is_ovg = (strcmp(data->alt_kind, "ovg") == 0);
        const bool alerta = data->alt_blocked ||
                            (!is_ovg && data->alt_value <= 0.0f);
        const lv_color_t cor = alerta ? COL_RED : COL_TEXT;

        lv_obj_set_style_text_font(lbl_session_pct,
                                   is_ovg ? &font_tiempos_56 : &font_styrene_48, 0);
        lv_obj_set_style_text_color(lbl_session_pct, cor, 0);
        lv_obj_set_style_text_color(lbl_session_pct_sym, cor, 0);

        // Pill: quem está pagando a conta.
        if (is_ovg)                                        lv_label_set_text(lbl_session_label, "Extra credits");
        else if (strcmp(data->alt_provider, "ds") == 0)     lv_label_set_text(lbl_session_label, "DeepSeek");
        else if (strcmp(data->alt_provider, "kimi") == 0)   lv_label_set_text(lbl_session_label, "Kimi");
        else                                               lv_label_set_text(lbl_session_label, "Balance");

        // Saldo não tem denominador — barra só faz sentido no modo overage.
        if (is_ovg) lv_obj_clear_flag(bar_session, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_add_flag(bar_session, LV_OBJ_FLAG_HIDDEN);

        if (is_ovg) lv_obj_clear_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);
        else        lv_obj_add_flag(lbl_session_pct_sym, LV_OBJ_FLAG_HIDDEN);

        lv_obj_add_flag(lbl_session_reset, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_spending_desc, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(lbl_spending_desc,
                          is_ovg ? "of your extra credits" : "remaining");

        if (panel_weekly) lv_obj_clear_flag(panel_weekly, LV_OBJ_FLAG_HIDDEN);
    } else if (data->enterprise) {
        // ... bloco enterprise existente, sem alteração ...
    } else {
        // ... bloco pro existente, sem alteração ...
    }
```

> Os dois ramos existentes ficam **literalmente intocados** — todo o reset de
> transição está no bloco acima deles. Isso é o que sustenta o invariante: o
> caminho de hoje não recebe nem uma linha nova.

- [ ] **Step 2: Preencher os valores**

O bloco de `ui.cpp:1464-1476` ganha o ramo `alt` na frente:

```cpp
    if (data->has_alt) {
        char vbuf[32] = "";   // texto do número grande
        char sbuf[32] = "";   // texto do rodapé; vazio = rodapé oculto
        if (strcmp(data->alt_kind, "ovg") == 0) {
            int pct = (int)(data->alt_value + 0.5f);
            if (pct < 0)   pct = 0;
            if (pct > 100) pct = 100;
            snprintf(vbuf, sizeof(vbuf), "%d", pct);
            lv_label_set_text(lbl_session_pct, vbuf);
            lv_obj_align_to(lbl_session_pct_sym, lbl_session_pct,
                            LV_ALIGN_OUT_RIGHT_TOP, 4, 12);
            lv_bar_set_value(bar_session, pct, LV_ANIM_ON);
            lv_obj_set_style_bg_color(bar_session,
                data->alt_blocked ? COL_RED : pct_color((float)pct),
                LV_PART_INDICATOR);
            if (data->alt_reset[0]) {
                snprintf(sbuf, sizeof(sbuf), data->alt_blocked
                         ? "Blocked · reset %s" : "Reset %s", data->alt_reset);
            } else {
                snprintf(sbuf, sizeof(sbuf), data->alt_blocked ? "Blocked" : "Active");
            }
        } else {
            // Moeda vem do daemon; o firmware nunca assume USD.
            snprintf(vbuf, sizeof(vbuf), "%s %.2f",
                     data->alt_currency[0] ? data->alt_currency : "", data->alt_value);
            lv_label_set_text(lbl_session_pct, vbuf);
            if (data->alt_value <= 0.0f) {
                snprintf(sbuf, sizeof(sbuf), "No credit left");
            }
        }
        if (sbuf[0]) {
            lv_label_set_text(lbl_spending_status, sbuf);
            lv_obj_set_style_text_color(lbl_spending_status,
                (data->alt_blocked || data->alt_value <= 0.0f) ? COL_RED : COL_DIM, 0);
            lv_obj_clear_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(lbl_spending_status, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (data->enterprise) {
        // ... existente, sem alteração ...
    } else {
        // ... existente, sem alteração ...
    }
```

E o `lv_bar_set_value(bar_session, s_pct, ...)` de `ui.cpp:1474-1475`, que hoje roda para todos os casos, precisa passar a rodar **só quando `!data->has_alt`** — senão sobrescreve a barra do modo overage:

```cpp
    if (!data->has_alt) {
        lv_bar_set_value(bar_session, s_pct, LV_ANIM_ON);
        lv_obj_set_style_bg_color(bar_session, pct_color(data->session_pct),
                                  LV_PART_INDICATOR);
    }
```

- [ ] **Step 3: Compilar os quatro envs e flashar**

```bash
for e in waveshare_amoled_216 waveshare_amoled_18 waveshare_amoled_216_c6 waveshare_amoled_18_c6; do
  pio run -d firmware -e $e || echo "FALHOU: $e"
done
pio run -d firmware -e waveshare_amoled_216 -t upload --upload-port /dev/cu.usbmodem101
```

> **Lacuna de verificação conhecida.** Só o `waveshare_amoled_216` (480×480) existe
> fisicamente aqui. Os outros três envs são apenas **compilados** — o layout
> compacto (368×448) herda as posições de `L.usage_reset_y` e deve acompanhar pelo
> breakpoint existente, mas isso não é verificado visualmente. Nas placas C6 nem
> screenshot existe (`LV_USE_SNAPSHOT=0`, sem PSRAM). Risco concreto: no layout
> compacto o texto `"of your extra credits"` em Styrene 28 pode estourar os 328px
> de largura útil. Se alguém tiver acesso a uma 1.8, vale conferir esse texto.

- [ ] **Step 4: Verificar o invariante e os quatro estados novos**

```bash
BASE='"s":3,"sr":260,"w":0,"wr":9120,"st":"allowed","acct":"pro","ok":true,"c":0,"ch":0'
feed() { python3 -c "
import serial,sys,time
s=serial.Serial('/dev/cu.usbmodem101',115200,timeout=2); time.sleep(2)
s.write(b'freeze\n'); time.sleep(0.3)
s.write(('feed '+sys.argv[1]+'\n').encode()); print(s.readline())
" "$1"; }

# 1. INVARIANTE: sem alt, idêntico ao baseline
feed "{$BASE}" && ./screenshot.sh /tmp/s_noalt.png
.venv/bin/python tools/compare_screen.py \
  docs/baselines/usage-screen/2026-08-05-no-alt-fed-480x480.png /tmp/s_noalt.png \
  --mask 412,30,48,48

# 2. crédito avulso em uso   3. esgotado   4. DeepSeek   5. Kimi zerada
feed "{$BASE,\"alt\":{\"k\":\"ovg\",\"p\":\"claude\",\"v\":0,\"rd\":\"Aug 31\",\"blk\":false}}"  && ./screenshot.sh /tmp/s_ovg.png
feed "{$BASE,\"alt\":{\"k\":\"ovg\",\"p\":\"claude\",\"v\":100,\"rd\":\"Aug 31\",\"blk\":true}}" && ./screenshot.sh /tmp/s_blk.png
feed "{$BASE,\"alt\":{\"k\":\"bal\",\"p\":\"ds\",\"v\":21.88,\"cur\":\"USD\"}}"                  && ./screenshot.sh /tmp/s_ds.png
feed "{$BASE,\"alt\":{\"k\":\"bal\",\"p\":\"kimi\",\"v\":0,\"cur\":\"USD\"}}"                    && ./screenshot.sh /tmp/s_kimi.png

# 6. INVARIANTE NA TRANSIÇÃO: voltar para sem-alt tem que restaurar a tela
feed "{$BASE}" && ./screenshot.sh /tmp/s_volta.png
.venv/bin/python tools/compare_screen.py /tmp/s_noalt.png /tmp/s_volta.png --mask 412,30,48,48
```

Expected: comparações 1 e 6 dão **OK**. As quatro capturas do meio são inspecionadas visualmente (Read na imagem) contra o mock de design: número correto, pill correta, barra presente só no modo overage, vermelho só nos dois estados de alerta.

- [ ] **Step 5: Commit**

```bash
git add firmware/src/ui.cpp
git commit -m "feat(firmware): renderiza saldo e credito avulso no painel de sessao"
```

---

### Task 9: Integração ponta a ponta e documentação

**Files:**
- Modify: `daemon/config.example`
- Modify: `CLAUDE.md` (seção "Daemon / host side" e a lista de gotchas)
- Modify: `docs/baselines/usage-screen/README.md`

**Interfaces:**
- Consumes: tudo das tasks 1–8
- Produces: nada

- [ ] **Step 1: Documentar as chaves no `config.example`**

```
# Saldo de providers de crédito (opcional). Sem estas chaves o device
# simplesmente não mostra saldo — o comportamento padrão não muda.
# Também podem vir do ambiente, como DEEPSEEK_API_KEY / MOONSHOT_API_KEY.
# deepseek_api_key = sk-...
# moonshot_api_key = sk-...
```

- [ ] **Step 2: Documentar em `CLAUDE.md`**

Acrescentar à lista de gotchas do daemon:

```markdown
15. **Campo `alt` do payload é condicional — e a ausência dele é contrato.**
    O daemon só emite `alt` quando o provider ativo é DeepSeek/Kimi (saldo em
    dinheiro) ou quando `anthropic-ratelimit-unified-overage-in-use` é `true`
    (crédito avulso, percentual + reset). Com cota na assinatura Claude o campo
    **não existe** e a tela Usage é byte-por-byte a de sempre — há baseline
    versionado em `docs/baselines/usage-screen/` e comparador em
    `tools/compare_screen.py` justamente para travar isso. Provider ativo é
    detectado pelo `model` da mensagem mais recente dos transcripts (não pelo
    `models.json`, que grava a escolha do `/models` e não o que está rodando).
    Chaves em `~/.config/claude-usage-monitor/config`.
16. **`feed` e `freeze` são comandos seriais de teste.** `feed <json>` injeta um
    payload pelo mesmo caminho de um write BLE e `freeze` para a linha de status
    animada — juntos tornam a captura de tela determinística. Sem eles, duas
    capturas do mesmo estado diferem em ~2.800 pixels sozinhas.
```

- [ ] **Step 3: Teste de integração real**

Reiniciar o daemon e observar os dois estados que a conta permite hoje:

```bash
./daemon/reset-macos.sh
# Claude com cota (estado atual): confirmar que NÃO aparece alt
grep "Sent:" ~/Library/Logs/Clawdmeter-tray.out.log | tail -1 | grep -c '"alt"'   # esperado: 0
./screenshot.sh /tmp/e2e_claude.png
.venv/bin/python tools/compare_screen.py \
  docs/baselines/usage-screen/2026-08-05-no-alt-fed-480x480.png /tmp/e2e_claude.png \
  --mask 412,30,48,48 --mask 36,206,404,28 --mask 36,372,404,28 --mask 0,425,480,55
```

Expected: nenhum `alt` no payload, e a tela bate com o baseline (aqui as máscaras
de texto de reset voltam, porque o payload vem do daemon ao vivo e os minutos mudam).

Depois, com uma sessão DeepSeek ativa (`claude-ds` em outro terminal, uma mensagem
qualquer), aguardar até 5 min e confirmar:

```bash
grep "Sent:" ~/Library/Logs/Clawdmeter-tray.out.log | tail -1   # deve conter "alt":{"k":"bal","p":"ds"
./screenshot.sh /tmp/e2e_ds.png    # inspecionar: US$ com saldo real
```

- [ ] **Step 4: Rodar a suíte completa uma última vez**

Run: `.venv/bin/python -m pytest daemon/tests/ -q`
Expected: PASS — 188 testes

- [ ] **Step 5: Commit**

```bash
git add daemon/config.example CLAUDE.md docs/baselines/usage-screen/README.md
git commit -m "docs(saldo): documenta o campo alt, as chaves de config e os comandos de teste"
```

---

## Follow-ups registrados (fora deste plano)

Encontrados durante o design e a depuração; nenhum bloqueia esta feature.

1. **`st` vem do header errado no bloco pro.** Usa `5h-status` (`allowed`) em vez
   do status que manda. Não afeta o device (`st` nunca é lido por `ui.cpp`); o
   consumidor é `usage_log.jsonl` → `report.html`. Se corrigido, **não copiar
   `unified-status` cru** — `rejected` não significa bloqueado (medido: HTTP 200
   nesse estado). O valor certo é derivado: `allowed` / `overage` / `blocked`.
2. **Mensagem de log falsa, 7.170 ocorrências.** `Device not held and no bonded
   UUID cached; waiting (connect once to seed the cache)` é emitida quando a
   discovery pula o cache de propósito por `skip_addr` após um connect falho
   (`claude_usage_daemon.py:340-341`). O cache existe e está correto. Separar as
   duas causas na mensagem.
3. **Recuperação de link leva 1–4 min.** `POLL_INTERVAL=60` + `CONNECT_TIMEOUT=20`
   fazem cada tropeço custar minutos de tela ociosa. Backoff curto nas primeiras
   retentativas (5s, 10s, 20s) encurtaria a janela cega.
4. **`sr` oscilando 0–4** quando não há sessão ativa: com utilização em zero o
   header `5h-reset` vem colado em "agora" e o contador não significa nada — a
   tela chega a mostrar "Resets in 0m". Candidato a enviar `-1`, que o firmware
   já entende como "sem dado".
5. **Paridade do daemon Windows** para toda esta feature (hoje simplesmente não
   manda `alt`, e o device cai no comportamento padrão — degradação limpa).
