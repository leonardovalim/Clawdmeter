# Confiabilidade, desempenho e usabilidade Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Eliminar o travamento de entrada (toque/PWR mortos) depois do light-sleep, corrigir os bugs confirmados na revisão e preparar melhorias de desempenho, usabilidade e OTA.

**Architecture:** Primeiro medir (firmware `-DDIAG_SLEEP` com `touchdbg` e breadcrumbs já gravado), depois corrigir bugs independentes e confirmados, e só então decidir entre remendar o sleep manual ou migrar para o auto light-sleep do ESP-IDF. Melhorias de UI e novidades vêm por último.

**Tech Stack:** ESP32-S3 (Arduino 3.3.8 / pioarduino 55.03.38-1), LVGL 9.5, NimBLE 2.5, PlatformIO; daemon Python 3 (bleak, httpx), pytest em `daemon/tests`.

**Spec:** não há spec único. Base: revisão desta sessão (2026-12-16) e `docs/superpowers/specs/2026-07-17-battery-optimization-design.md`, `docs/superpowers/plans/2026-07-31-light-sleep-idle.md`.

## Global Constraints

- Placa do usuário: `waveshare_amoled_216` (S3). Os outros envs devem continuar compilando (`pio run -e <env>`), sem `#ifdef BOARD_*` em código compartilhado.
- Instrumentação de diagnóstico só sob `DIAG_SLEEP`; produção não muda de comportamento por causa dela.
- Commits em português, Conventional Commits, terminando com as linhas de atribuição da sessão. Nunca commitar em `main`; branch atual `feat/saldo-multi-provider`.
- Nada é gravado no aparelho sem o usuário pedir. Tarefas marcadas **[HW]** precisam de aparelho conectado.
- Não corrigir o sleep/wake sem causa raiz medida (Tarefa 0 é pré-requisito das Tarefas 10 e 11).
- Disco do Mac está em ~94% de uso: avisar se a instalação do toolchain falhar por espaço.

## Review Focus

- Toque durante o fade-out ou imediatamente após o wake: deve acordar e agir sem engolir dois toques seguidos.
- INT do toque preso em LOW (toque espúrio no sono): o toque deve se recuperar sozinho em segundos.
- Falha de I2C isolada: deve ser logada e recuperada, sem deixar a entrada morta.
- API da Anthropic respondendo 401/429/5xx sem headers: o daemon não pode repetir o poll mais de uma vez por minuto.
- Aparelho dormindo por dias: o daemon não deve inundar log nem martelar o BLE.

---

### Task 0: Capturar o travamento com o firmware de diagnóstico **[HW]**

**Files:**
- Já gravado (não commitado): `firmware/src/{sleep,idle,main}.cpp`, `boards/waveshare_amoled_216/{touch,power}.cpp`, `hal/{touch,power}_hal.h`, `idle.h`, `sleep.h`

**Interfaces:**
- Produces: saída do comando serial `touchdbg` (INT, `int_type`, `wakeup_en`, sondas I2C AXP/CST/IMU, estado do `idle`, breadcrumbs). Linha de base saudável: `int_type=2 wakeup_en=0 int_ena=0x1`, I2C `rc=0`.

- [ ] **Step 1:** Deixar o aparelho ocioso no USB até travar; o usuário avisa. Não reiniciar nem soltar o cabo.
- [ ] **Step 2:** Perguntar se os botões laterais (GPIO 0/18, sem I2C) respondem no estado travado.
- [ ] **Step 3:** Rodar `python3 /private/tmp/claude-501/s/400169280943/scratchpad/ser.py /dev/cu.usbmodem1101 touchdbg 3` e registrar a saída em `docs/superpowers/specs/2026-12-16-freeze-evidence.md`.
- [ ] **Step 4:** Classificar: `int_type=4`/`wakeup_en=1` (pino mal configurado) → Tarefa 10; I2C `rc≠0` (barramento preso) → Tarefa 11; `idle≠AWAKE` → investigar `idle.cpp`; reboot → ler breadcrumbs.
- [ ] **Step 5:** Commitar o diagnóstico (`DIAG_SLEEP`) e o documento de evidência.

### Task 1: Dormir só com o painel apagado

**Files:**
- Modify: `firmware/src/idle.{h,cpp}`, `firmware/src/sleep.cpp` (já editados, não commitados)

**Interfaces:**
- Produces: `bool idle_is_dark(void)` — verdadeiro só em `STATE_ASLEEP`.

- [ ] **Step 1:** Rever o diff (`git diff firmware/src/idle.* firmware/src/sleep.cpp`) e confirmar que `idle_is_asleep()` não mudou.
- [ ] **Step 2:** `pio run -e waveshare_amoled_216` e com `PLATFORMIO_BUILD_FLAGS=-DDIAG_SLEEP`: ambos `SUCCESS`.
- [ ] **Step 3 [HW]:** Gravar, esperar o idle e conferir que o painel apaga (brilho 0) antes de o log `sleep: entrando em light-sleep` aparecer, e que o wake não pisca.
- [ ] **Step 4:** Commit `fix(firmware): só entra em light-sleep depois do fade-out terminar`.

### Task 2: Toque resiliente a INT preso e a falha de I2C

**Files:**
- Modify: `firmware/src/boards/waveshare_amoled_216/touch.cpp`
- Test: verificação no aparelho via `touchdbg` (sem infraestrutura de teste de firmware)

**Interfaces:**
- Consumes: `touch_hal_read(uint16_t*, uint16_t*, bool*)`, `touch_hal_flush()` (assinaturas inalteradas).

- [ ] **Step 1:** Em `touch_hal_read`, ler o controlador quando `touch_data_ready || digitalRead(TP_INT) == LOW`; zerar a flag só depois de `getPoint()` retornar.
- [ ] **Step 2:** Em `touch_hal_flush`, inverter a ordem: zerar `touch_data_ready` antes de `getPoint()`.
- [ ] **Step 3:** Contar falhas consecutivas de `getPoint()` (retorno 0 com INT em LOW); após 3, executar recuperação do I2C (`Wire.end(); Wire.begin(IIC_SDA, IIC_SCL)`) e logar `touch: i2c recuperado`.
- [ ] **Step 4 [HW]:** Gravar; tocar com o painel aceso e logo após um wake; `touchdbg` deve mostrar `INT lvl=1` depois do toque.
- [ ] **Step 5:** Commit `fix(firmware): toque lê com INT em LOW e recupera o I2C após falhas`.

### Task 3: Fetch do Sprint fora do loop principal

**Files:**
- Modify: `firmware/src/sprint_net.cpp`

**Interfaces:**
- Produces: `fetch_now()` executa numa task FreeRTOS própria; `sprint_net_get(UsageData*)` continua com a mesma assinatura.

- [ ] **Step 1:** Mover o fetch TLS para uma task (stack ≥ 8 KB, PSRAM para buffers), disparada por `sprint_net_tick()` sem bloquear.
- [ ] **Step 2:** Definir `client.setHandshakeTimeout(8)`, `http.setConnectTimeout(5000)` e teto total de 15 s.
- [ ] **Step 3:** Em `sprint_net_sleep_wake()`, não zerar `s_last_fetch`; agendar o fetch para ≥ 10 s depois do wake.
- [ ] **Step 4 [HW]:** `touchdbg`/`status` durante um fetch: o toque continua respondendo e não há `TASK_WDT`.
- [ ] **Step 5:** Commit `fix(firmware): fetch do Sprint em task própria e sem rajada pós-wake`.

### Task 4: Daemon não repete o poll a cada 5 s em falha

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (loop em torno das linhas 1495–1548), `daemon/claude_usage_daemon_windows.py`, `daemon/claude-usage-daemon.sh`
- Test: `daemon/tests/test_poll_backoff.py`

**Interfaces:**
- Produces: `next_poll_delay(failures: int, retry_after: float | None) -> float` (segundos; 60 s normal, backoff exponencial com teto de 600 s, respeita `Retry-After`).

- [ ] **Step 1:** Escrever `test_poll_backoff.py`: `next_poll_delay(0, None) == 60`; `next_poll_delay(3, None) > 60`; `next_poll_delay(1, 300) >= 300`; nunca acima de 600.
- [ ] **Step 2:** `pytest daemon/tests/test_poll_backoff.py -v` → FAIL (função não existe).
- [ ] **Step 3:** Implementar `next_poll_delay`; atualizar `last_poll` também quando `payload is None`, ler `Retry-After` na resposta 429/5xx.
- [ ] **Step 4:** Limpar `session.media_dirty` também no ramo de falha, para não gerar laço apertado.
- [ ] **Step 5:** `pytest daemon/tests -v` → PASS. Commit `fix(daemon): backoff no poll da API e respeito a Retry-After`.

### Task 5: Reconexão BLE com degradação e logs com rotação

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (linhas ~63, 1618–1654), `daemon/autostart_macos.py`
- Test: `daemon/tests/test_reconnect_backoff.py`

**Interfaces:**
- Produces: `reconnect_delay(consecutive_failures: int) -> float` (10 s até 10 falhas, depois 30 s, depois 60 s).

- [ ] **Step 1:** Teste: `reconnect_delay(1) == 10`, `reconnect_delay(11) == 30`, `reconnect_delay(100) == 60`.
- [ ] **Step 2:** Rodar → FAIL; implementar; rodar → PASS.
- [ ] **Step 3:** Logar só a 1ª falha e depois a cada 20; corrigir a mensagem enganosa "Device not held…".
- [ ] **Step 4:** Rotação de log no macOS (`RotatingFileHandler`, 512 KB × 3, como no Windows).
- [ ] **Step 5:** Commit `fix(daemon): reconexão com backoff progressivo e rotação de log`.

### Task 6: Portal de WiFi automático alcançável

**Files:**
- Modify: `firmware/src/main.cpp` (bloco em torno da linha 612), `firmware/src/ble.{h,cpp}`

**Interfaces:**
- Produces: `bool ble_is_advertising_or_connected(void)` (ou ajuste equivalente na condição do portal).

- [ ] **Step 1:** Trocar a condição `ble_get_state() == BLE_STATE_INIT` por "sem WiFi, sem bond e sem BLE conectado por 30 s".
- [ ] **Step 2:** Mover `ble_has_bonds()` para o fim da condição (hoje é avaliado a cada 5 ms).
- [ ] **Step 3 [HW]:** Em aparelho sem bond e sem WiFi, o portal sobe em ~30 s.
- [ ] **Step 4:** Commit `fix(firmware): portal automático de WiFi dispara de fato sem BLE`.

### Task 7: Gesto de reset de WiFi sem vazar teclas HID

**Files:**
- Modify: `firmware/src/main.cpp` (linhas ~534–579)

- [ ] **Step 1:** Com `combo` ativo, continuar atualizando `primary_was`/`secondary_was` sem enviar HID.
- [ ] **Step 2:** Após os 5 s, travar o gesto até os dois botões serem soltos (sem repetir `sprint_net_forget`).
- [ ] **Step 3 [HW]:** Segurar os dois botões: o host não recebe Space nem Shift+Tab.
- [ ] **Step 4:** Commit `fix(firmware): reset de WiFi não envia teclas HID ao host`.

### Task 8: `usage_rate` não fica cego com música tocando

**Files:**
- Modify: `firmware/src/main.cpp` (chamada de `usage_rate_sample`, ~linha 680), `firmware/src/usage_rate.{h,cpp}`
- Test: `firmware/test/test_usage_rate/` (ambiente PlatformIO `native`)

**Interfaces:**
- Produces: amostragem só quando `session_pct` mudar ou ≥ 30 s desde a última amostra.

- [ ] **Step 1:** Criar env `[env:native]` com Unity e teste: 20 amostras com mesmo `pct` a cada 5 s não enchem a janela; `rate_pct_per_min` retorna ≥ 0 depois de 240 s com variação.
- [ ] **Step 2:** `pio test -e native` → FAIL; implementar; → PASS.
- [ ] **Step 3:** Commit `fix(firmware): usage_rate amostra por mudança de pct, não por payload`.

### Task 9: Segredos e instalador

**Files:**
- Modify: `daemon/claude_usage_daemon.py` (`write_chime_setting`, ~405–427), `install-mac.sh`, `install-windows.ps1`, `installer/`
- Test: `daemon/tests/test_config_perms.py`

- [ ] **Step 1:** Teste: após `write_chime_setting`, o arquivo tem modo `0o600` e a escrita é atômica (arquivo temporário + `os.replace`).
- [ ] **Step 2:** FAIL → implementar → PASS; aplicar `chmod 600` ao config existente no instalador.
- [ ] **Step 3:** Regenerar `installer/` a partir de `daemon/` (script de sync) e incluir `firmware/src/logo.h` ou tratar a ausência em `load_logo_rgba`.
- [ ] **Step 4:** Commit `fix(daemon): config 0600 com escrita atômica e installer sincronizado`.

### Task 10: Correção da causa raiz do travamento (depende da Tarefa 0)

**Files:**
- Modify: conforme a classificação da Tarefa 0 (`boards/waveshare_amoled_216/sleep.cpp`, `touch.cpp`, `power.cpp`, `sleep.cpp`)

- [ ] **Step 1:** Escrever a hipótese confirmada em uma linha, com a evidência (saída do `touchdbg`).
- [ ] **Step 2:** Se `int_type`/`wakeup_en` mudaram: chamar `gpio_wakeup_disable` nos 3 pinos e refazer `attachInterrupt(TP_INT, touch_isr, FALLING)` ao sair de `sleep_cycle()`.
- [ ] **Step 3:** Se o I2C ficou preso: recuperação de barramento no wake e checagem do retorno em `power_hal_tick`.
- [ ] **Step 4 [HW]:** Reproduzir com `-DDIAG_SLEEP` em 10 ciclos de sleep/wake sem perder entrada.
- [ ] **Step 5:** Commit `fix(firmware): <causa medida> após light-sleep`.

### Task 11: Spike do auto light-sleep do ESP-IDF (decisão de arquitetura)

**Files:**
- Create: branch `spike/auto-light-sleep`; documento `docs/superpowers/specs/2026-12-XX-auto-light-sleep.md`

- [ ] **Step 1:** Habilitar `esp_pm_configure` (`light_sleep_enable=true`) mantendo BLE e WiFi ligados; remover `sleep_cycle()` na branch.
- [ ] **Step 2 [HW]:** Medir corrente por estado (acordado, ocioso, tela apagada) e a taxa de reconexão do BLE em 1 h.
- [ ] **Step 3:** Decidir com números: migrar ou manter o sleep manual com a Tarefa 10. Registrar no documento.

### Task 12: Desempenho e usabilidade da UI

**Files:**
- Modify: `firmware/src/ui.cpp`, `firmware/src/splash.cpp`, `firmware/src/main.cpp` (`print_status`)

- [ ] **Step 1:** Splash: invalidar só a área dos sprites e limitar a ~15 fps; medir o tempo do `lv_timer_handler` antes e depois (log em `status`).
- [ ] **Step 2:** `status` passa a imprimir `lv_mem_monitor` (uso/pico do pool) e aumentar o pool se o pico passar de 70%.
- [ ] **Step 3:** `LV_EVENT_BUBBLE` em `make_bar`, heatmap e `chart_bd`; toque nelas alterna a tela como no resto.
- [ ] **Step 4:** Tornar `status` com reset reason + último estágio do sleep disponível em produção (breadcrumbs em RTC sem `DIAG_SLEEP`).
- [ ] **Step 5 [HW]:** `./screenshot.sh` de cada tela; commit `perf(firmware): splash com invalidação parcial e pool do LVGL monitorado`.

### Task 13: OTA e integrações (novidades)

**Files:**
- Create: `firmware/src/ota.{h,cpp}`, partição OTA em `default_16MB.csv` (já 16 MB)
- Pesquisar antes: hooks/status line do Claude Code para um estado "pensando/aguardando"

- [ ] **Step 1:** Spec curta em `docs/superpowers/specs/` definindo OTA por WiFi (assinatura do binário, rollback automático após boot ruim).
- [ ] **Step 2:** Verificar na documentação atual do Claude Code quais eventos (hooks) estão disponíveis antes de prometer a integração.
- [ ] **Step 3:** Aviso de proximidade do limite de 5 h (reaproveitar a projeção da tela Pace).
- [ ] **Step 4:** Commit por funcionalidade, cada uma com seu spec aprovado.

---

## Self-review

- Cobertura: todos os achados confirmados na revisão têm tarefa (painel aceso→1; INT/I2C→2 e 10; fetch/WDT→3; 5 s e 429→4; reconexão e logs→5; portal→6; HID→7; usage_rate→8; permissões e installer→9; arquitetura→11; UI/perf→12; OTA→13). Riscos só de BLE (race em `rx_buf`, vazamento do `NimBLEHIDDevice`) ficam fora por serem de baixa gravidade e sem teste viável; reavaliar depois da Tarefa 11.
- Dependências: 10 e 11 dependem da 0; 3 melhora a 10 mas é independente.
- Lacuna conhecida: o firmware não tem testes automatizados; só a Tarefa 8 cria o ambiente `native`. Estender depois dela.
