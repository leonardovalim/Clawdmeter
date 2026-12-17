# Battery optimization — fazer o Claudin durar um dia de trabalho

**Date:** 2026-07-17
**Status:** Andar 1 implementado e validado (2026-07-31) — light-sleep no ocioso funcional, 5 bugs corrigidos. Medição de autonomia pendente (rodar 1-2 noites). Andar 2 (deep-sleep escalonado) pendente, gancho em sleep.h.
**Board alvo:** Waveshare AMOLED 2.16 (`waveshare_amoled_216`, ESP32-S3) — o device do usuário.

## Contexto & motivação

O Claudin é um monitor de mesa que às vezes roda na bateria. Hoje a autonomia
é curta demais. O objetivo é chegar a **aguentar um dia de trabalho (6–8h)**
com uma carga.

Dois problemas se somam:

1. **Medição enganosa.** `tools/usage_report.py` calcula consumo por tela como
   `rate = (b1-b0)/elapsed*3600` sem filtrar os intervalos em que o device
   estava carregando (`chg==1`). Como carga produz delta positivo, ela é
   misturada com descarga e **subestima a taxa real** — a autonomia sentida é
   pior que os ~8%/h que o relatório mostra. Não dá pra otimizar o que não se
   mede direito.

2. **CPU nunca dorme.** Quando o device fica ocioso, `idle.cpp` apenas faz fade
   do brilho até 0 (`STATE_ASLEEP` = brilho 0). O ESP32-S3 continua rodando o
   `loop()` a todo vapor (dois núcleos, LVGL, BLE, redraw). "Tela apagada" hoje
   **não** economiza CPU — é o maior desperdício.

## Critério de sucesso

- **Autonomia projetada ≥ 6h** (idealmente 8h) medida pelo relatório novo, em
  uso realista de mesa (períodos ativos intercalados com ocioso).
- Nenhuma regressão de UX no estado ativo: always-on enquanto em uso, telas,
  botões, BLE e Sprint funcionando como hoje.
- Wake do ocioso perceptível como instantâneo no toque/botão.

## Estratégia (escolhida)

**Light-sleep no ocioso**, mais um conjunto de vitórias aditivas. Rejeitadas:
`esp_pm` automático (interações BLE/WiFi/PM delicadas, difícil validar) e a via
"só incremental sem sleep" (deixa o maior ganho na mesa).

## Fatos de hardware que definem o wake (verificados)

- **GPIO com interrupt real (wake instantâneo):** touch `TP_INT=11`
  (já usa `attachInterrupt` FALLING), botão esquerdo `GPIO0`, botão direito
  `GPIO18`.
- **Só I2C (sem pino de interrupt → precisam de poll):** PWR via AXP2101
  (`pmu.getIrqStatus()` por I2C) e o IMU QMI8658 (movimento lido por poll).

Portanto o wake do light-sleep combina:
- `esp_sleep_enable_gpio_wakeup()` nos GPIOs 0, 11, 18 → toque e botões laterais
  acordam na hora.
- `esp_sleep_enable_timer_wakeup(~1s)` → a cada tick curto o device acorda,
  faz um poll I2C rápido do AXP (PWR pressionado?) e do IMU (movimento acima de
  um limiar?); se sim, acorda de vez; senão, volta a dormir. Latência de ~1s no
  PWR/movimento é aceitável; toque/botões laterais continuam instantâneos.

## Componentes

### 1. Medição (host, risco zero) — `tools/usage_report.py`

- Consumo por tela passa a usar **apenas intervalos de descarga** (`chg==0` nas
  duas amostras do par). Intervalos com `chg==1` são excluídos do cálculo de
  %/h por tela.
- Seções separadas no relatório: **"Descarga (real)"** com %/h por tela + `n`
  amostras; e um resumo de carga à parte (informativo).
- Novo indicador **autonomia projetada**: a partir do %/h médio de descarga
  (ponderado ou geral), estimar horas até 0%. É o número-guia pra validar cada
  otimização.
- Registros antigos sem `bat`/`sc`/`chg` continuam ignorados nesse cálculo
  (já é o comportamento).

### 2. Núcleo — light-sleep no ocioso (`idle.cpp` + `main.cpp` + board HAL)

- **Ativo:** `loop()` inalterado (always-on).
- **Ocioso** (quando `idle` chega em `STATE_ASLEEP`, i.e. brilho já em 0):
  em vez de continuar girando, o loop entra em `esp_light_sleep_start()` com as
  fontes de wake acima.
- **BLE ao dormir:** solta a conexão/advertising antes de dormir e
  **re-sincroniza ao acordar** (re-advertise → daemon reconecta e repopula).
  Evita ter que manter o controlador BT vivo durante o sleep (muito mais
  simples) e um device ocioso não precisa de dados em tempo real.
- **Não dorme na tomada:** já existe o gate `IDLE_SLEEP_WHEN_CHARGING` /
  `power_hal_is_vbus_in()` — mantido.
- A entrada em light-sleep precisa de uma pequena HAL por board (ex.
  `power_hal`/`idle` chamando um hook do board pra configurar wake sources),
  para não vazar `#ifdef BOARD_*` no código compartilhado. Boards sem suporte
  (C6, se aplicável) caem num no-op que mantém o comportamento atual (fade).

### 3. Vitórias aditivas

- **Brilho:** baixar o default (200 → ~160) e/ou um passo de auto-dim antes de
  dormir. Continua ciclável pelo botão. AMOLED: brilho é consumidor direto.
- **BLE:** aumentar o intervalo de conexão + slave latency (menos wakeups de
  rádio no estado ativo). Ajuste de parâmetros NimBLE.
- **WiFi (Sprint):** `WiFi.setSleep(true)` durante o fetch e desconectar entre
  buscas, pra o rádio não ficar associado à toa.
- **`heatmap_update`:** só atualizar na tela ativa (hoje roda ~72 setters LVGL
  mesmo em tela inativa).

## Ordem de implementação (por impacto/risco)

1. Relatório (`usage_report.py`) — desbloqueia a validação, risco zero.
2. Baseline limpo com o relatório novo.
3. Light-sleep no ocioso — o maior ganho.
4. Brilho → BLE → WiFi → heatmap, medindo autonomia projetada a cada passo.

## Fora de escopo (por ora)

- `esp_pm` / DFS automático (pode virar um segundo round se o ativo ainda pesar).
- Portar light-sleep pros boards C6 (foco no 2.16 do usuário; outros ficam no
  fade atual via no-op da HAL).
- Deep-sleep (perde BLE e exige reboot — inadequado pra monitor).
- Mudanças de tema/pixels além do gate do heatmap.

## Riscos & mitigações

| Risco | Mitigação |
|-------|-----------|
| Light-sleep + NimBLE deixam estado inconsistente ao acordar | Soltar BLE antes de dormir e re-init/advertise ao acordar; validar reconexão do daemon. |
| Wake por timer de ~1s reduz economia | Tick curto só faz poll I2C rápido; CPU dorme >99% do tempo mesmo assim. Ajustar período se preciso. |
| Toque não acorda (INT não configurado como wake) | Garantir `gpio_wakeup_enable` no TP_INT=11 além do `attachInterrupt` normal. |
| Brilho menor incomoda em ambiente claro | Manter ciclável; default só um pouco menor, não mínimo. |
| Medição ainda ruidosa (poucas amostras por tela) | Já exibimos `n`; autonomia projetada usa o agregado de descarga, mais estável que por-tela. |

## Implementation log (2026-07-31)

**Branch:** `feat/battery-optimization` → merge `main`

### Features (Andar 1)

| Commit | Descrição |
|--------|-----------|
| `f0cba3d` | HAL de light-sleep (`sleep_hal`, `has_light_sleep`, stub IMU) |
| `90dee97` | Hooks BLE (`ble_sleep_prepare`/`ble_sleep_wake`) |
| `e7a5d7b` | Hooks WiFi (`sprint_net_sleep_prepare`/`sprint_net_sleep_wake`) |
| `1f8a93f` | Núcleo `sleep.{h,cpp}` + integração no `loop()` |
| `d1d0c54` | Wake por movimento via IMU (QMI8658, 0.15g threshold) |

### Bugs corrigidos

| Commit | Bug | Sintoma |
|--------|-----|---------|
| `a85881b` | NimBLE deleta `ServerCallbacks` static no deinit | Crash `heap_caps_free` |
| `f86c598` | Disconnect GAP assíncrono antes do deinit | Crash `PC=0` no `nimble_port_run` |
| `7652e17` | INT do CST9220 trava LOW pós-wake (ISR não rodou) | Touch morto após wake |
| `923683b` | `esp_bt_controller_deinit()` reseta INPUT_PULLUP dos GPIOs | Device não acorda por toque/botão |
| `50fc6ff` | Portal WiFi nunca fecha sozinho | Light-sleep bloqueado pra sempre |
| `b020400` | Portal dispara durante advertising BLE (race 30s) | QR code sequestra tela após boot |

### Próximos passos (fora do escopo deste merge)

1. **Medição de autonomia:** deixar device 1-2 noites na bateria, comparar com baseline (~4.4%/h ocioso). Meta: <1%/h.
2. **Andar 2 (deep-sleep escalonado):** só se autonomia ainda insuficiente. Gancho em `sleep.h`.
3. **Daemon: race condition** `Service Discovery has not been performed yet` — acontece na 1ª conexão pós-pareamento, funciona na 2ª. Bug no `bleak`/daemon.
4. **Vitórias aditivas:** brilho default menor, BLE connection interval, `WiFi.setSleep(true)`, heatmap gate.
5. **Flash reliability:** `pio upload` falha com "chip stopped responding"; contorno: esptool.py `--before usb_reset` + 3 offsets (0x0, 0x8000, 0x10000).
