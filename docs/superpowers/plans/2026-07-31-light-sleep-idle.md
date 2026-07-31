# Light-sleep no ocioso (Andar 1) — Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Cortar o consumo ocioso de ~4.4%/h para <1%/h entrando em `esp_light_sleep_start()` quando o idle apaga o painel, com wake por toque/botões (GPIO) e poll de 1s para PWR/IMU — mantendo o gancho para o Andar 2 (deep-sleep escalonado).

**Architecture:** Novo módulo compartilhado `sleep.{h,cpp}` dono do ciclo de sono (bloqueia o `loop()` até um wake real). Board-specific fica num novo `hal/sleep_hal.h` implementado por `boards/<name>/sleep.cpp` — só `waveshare_amoled_216` ativa (`BoardCaps.has_light_sleep`); os demais boards recebem stubs no-op e mantêm o comportamento atual (só fade de brilho). BLE e WiFi são derrubados antes de dormir e reconstruídos ao acordar (`ble_sleep_prepare/wake`, `sprint_net_sleep_prepare/wake`).

**Tech Stack:** ESP32-S3 Arduino Core 3.x (pioarduino), ESP-IDF `esp_sleep` (light-sleep + GPIO wakeup + timer wakeup), NimBLE-Arduino 2.5, PlatformIO.

**Spec de origem:** `docs/superpowers/specs/2026-07-17-battery-optimization-design.md` (Andar 1 + gancho do Andar 2). Desvio consciente: wake por IMU vira implementação real só na Task 5 (HAL já entra stubada na Task 1), e os boards C6 ficam fora (pinos de wake não são RTC-capable no C6).

## Global Constraints

- **Zero `#ifdef BOARD_*` em código compartilhado** — capacidades via `BoardCaps` (runtime) e HAL por board. Ver `docs/porting/capability-flags.md`.
- **Sem framework de testes de unidade** no firmware — verificação = build (`pio run -e <env>`) + comportamento observável no serial/hardware. Todo task termina com build verde; tasks de integração terminam com validação no dispositivo físico.
- Board alvo da validação: `waveshare_amoled_216` (dispositivo físico do usuário), porta `/dev/cu.usbmodem101`. Build de regressão nos 4 envs (`waveshare_amoled_216`, `waveshare_amoled_18`, `waveshare_amoled_216_c6`, `waveshare_amoled_18_c6`) sempre que arquivo compartilhado for tocado.
- Se `pio` não estiver no PATH: `~/bin/pio` ou `~/.platformio/penv/bin/pio`. Builds rodam de `firmware/` (`pio run -d firmware -e ...` da raiz).
- Commits em português, conventional commits, estilo do histórico (`feat(firmware): ...`).
- `millis()` continua correto através de light-sleep (o IDF compensa o tick ao acordar) — o código pode confiar nele dentro do ciclo de sono.
- Não dormir enquanto: painel não estiver apagado (`!idle_is_asleep()`), portal WiFi ativo, ou USB presente com `IDLE_SLEEP_WHEN_CHARGING == false`.

---

### Task 1: Superfícies de HAL — `has_light_sleep`, `sleep_hal`, stub de motion no IMU

**Files:**
- Modify: `firmware/src/hal/board_caps.h`
- Create: `firmware/src/hal/sleep_hal.h`
- Modify: `firmware/src/hal/imu_hal.h`
- Modify: `firmware/src/boards/waveshare_amoled_216/board.h`
- Modify: `firmware/src/boards/waveshare_amoled_216/caps.cpp`
- Modify: `firmware/src/boards/waveshare_amoled_18/caps.cpp`
- Modify: `firmware/src/boards/waveshare_amoled_216_c6/caps.cpp`
- Modify: `firmware/src/boards/waveshare_amoled_18_c6/caps.cpp`
- Modify: `firmware/src/boards/template/caps.cpp`
- Create: `firmware/src/boards/waveshare_amoled_216/sleep.cpp`
- Create: `firmware/src/boards/waveshare_amoled_18/sleep.cpp` (stub)
- Create: `firmware/src/boards/waveshare_amoled_216_c6/sleep.cpp` (stub)
- Create: `firmware/src/boards/waveshare_amoled_18_c6/sleep.cpp` (stub)
- Create: `firmware/src/boards/template/sleep.cpp` (stub)
- Modify: `firmware/src/boards/*/imu.cpp` (5 arquivos — stub `imu_hal_motion_detected`)

**Interfaces:**
- Produces:
  - `BoardCaps.has_light_sleep` (bool; true só no 2.16)
  - `bool sleep_hal_wake_pins_idle(void)` — true quando nenhum pino de wake está assertado
  - `void sleep_hal_prepare_gpio_wakeup(void)` — arma GPIO wakeup nos pinos do board
  - `bool imu_hal_motion_detected(void)` — edge: true uma vez quando movimento acima do limiar (stub retorna false nesta task)
- Consumes: nada de tasks anteriores (é a primeira).

- [ ] **Step 1: `board_caps.h` — novo campo**

Em `firmware/src/hal/board_caps.h`, adicionar após `has_imu`:

```cpp
    bool    has_imu;         // QMI8658 (or compatible) is populated
    bool    has_light_sleep; // RTC-capable wake pins -> esp_light_sleep no ocioso
```

- [ ] **Step 2: `hal/sleep_hal.h` — novo HAL**

Criar `firmware/src/hal/sleep_hal.h`:

```cpp
#pragma once

// Light-sleep wake-source configuration. Shared code (sleep.cpp) owns the
// sleep cycle itself (timer wakeup, esp_light_sleep_start, wake-cause
// dispatch); each board only says WHICH pins can wake it and whether those
// pins are currently released.
//
// Boards without RTC-capable wake pins (the ESP32-C6 ports — buttons and
// touch INT sit on non-LP-IO GPIOs) provide trivial stubs and report
// BoardCaps.has_light_sleep = false, so shared code never calls these.

// True when no wake pin is currently asserted (no button held, touch INT not
// latched low). Arming GPIO wake on an already-asserted pin would wake the
// CPU instantly, defeating the sleep.
bool sleep_hal_wake_pins_idle(void);

// Arm GPIO wakeup (LOW level) on the board's wake pins — touch INT and side
// buttons — and call esp_sleep_enable_gpio_wakeup(). Shared code adds the
// timer wakeup on top, then enters light sleep.
void sleep_hal_prepare_gpio_wakeup(void);
```

- [ ] **Step 3: `imu_hal.h` — declaração do motion wake**

Em `firmware/src/hal/imu_hal.h`, adicionar:

```cpp
// Edge-triggered motion detector for the light-sleep 1s poll: returns true
// once when acceleration moved more than the board's threshold since the last
// call. Boards without a meaningful IMU (or where motion-wake is undesirable)
// return false always.
bool imu_hal_motion_detected(void);
```

- [ ] **Step 4: stub `imu_hal_motion_detected` nos 5 `imu.cpp`**

Adicionar ao final de cada `firmware/src/boards/<board>/imu.cpp` (waveshare_amoled_216, waveshare_amoled_18, waveshare_amoled_216_c6, waveshare_amoled_18_c6, template):

```cpp
bool imu_hal_motion_detected(void) { return false; }  // real impl: Task 5 (2.16 only)
```

(O 2.16 recebe a implementação real na Task 5; o stub aqui deixa o link passar desde já.)

- [ ] **Step 5: `board.h` do 2.16 — flag compile-time**

Em `firmware/src/boards/waveshare_amoled_216/board.h`, na seção de capability flags:

```cpp
#define BOARD_HAS_SOUND            1
#define BOARD_HAS_LIGHT_SLEEP      1   // TP_INT=11, GPIO0, GPIO18 são RTC-capable no S3
```

- [ ] **Step 6: `caps.cpp` — setar `has_light_sleep`**

`firmware/src/boards/waveshare_amoled_216/caps.cpp`:

```cpp
    .has_imu = true,
    .has_light_sleep = true,
};
```

Nos demais (`waveshare_amoled_18`, `waveshare_amoled_216_c6`, `waveshare_amoled_18_c6`, `template`), adicionar `.has_light_sleep = false,` após o campo `.has_imu` existente. (O 1.8 S3 tem pinos RTC-capable — TP_INT=21, GPIO0 — mas fica fora deste plano por escopo; ativar depois é só flipar o flag e implementar o `sleep.cpp` dele.)

- [ ] **Step 7: `sleep.cpp` real do 2.16**

Criar `firmware/src/boards/waveshare_amoled_216/sleep.cpp`:

```cpp
#include "../../hal/sleep_hal.h"
#include "../../hal/input_hal.h"
#include "board.h"
#include <Arduino.h>
#include <esp_sleep.h>
#include <driver/gpio.h>

// AMOLED-2.16 wake pins — all RTC-capable (GPIO 0..21 on ESP32-S3):
//   TP_INT=11        touch (CST9220 holds INT low until data is read)
//   BTN_BACK_GPIO=0  primary button (active LOW, INPUT_PULLUP)
//   BTN_FWD_GPIO=18  secondary button (active LOW, INPUT_PULLUP)
// PWR is NOT a wake pin: it lives behind the AXP2101 (I2C, no INT line), so
// shared code polls it on the 1s timer wakeup instead.

bool sleep_hal_wake_pins_idle(void) {
    if (digitalRead(TP_INT) == LOW) return false;   // touch event latched
    if (input_hal_is_held(INPUT_BTN_PRIMARY))   return false;
    if (input_hal_is_held(INPUT_BTN_SECONDARY)) return false;
    return true;
}

void sleep_hal_prepare_gpio_wakeup(void) {
    gpio_wakeup_enable((gpio_num_t)TP_INT,        GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_BACK_GPIO, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_FWD_GPIO,  GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
}
```

- [ ] **Step 8: `sleep.cpp` stub nos outros 4 boards**

Criar `firmware/src/boards/{waveshare_amoled_18,waveshare_amoled_216_c6,waveshare_amoled_18_c6,template}/sleep.cpp`, todos com:

```cpp
#include "../../hal/sleep_hal.h"

// No RTC-capable wake pins wired for light-sleep on this board (see
// hal/sleep_hal.h) — never called because BoardCaps.has_light_sleep is false.
bool sleep_hal_wake_pins_idle(void) { return true; }
void sleep_hal_prepare_gpio_wakeup(void) {}
```

- [ ] **Step 9: Build de regressão nos 4 envs**

Run: `cd firmware && for e in waveshare_amoled_216 waveshare_amoled_18 waveshare_amoled_216_c6 waveshare_amoled_18_c6; do pio run -e $e || break; done`
Expected: 4× `SUCCESS`. (Nada chama as novas funções ainda — esta task só prova que as superfícies compilam e linkam em todos os boards.)

- [ ] **Step 10: Commit**

```bash
git add firmware/src/hal/board_caps.h firmware/src/hal/sleep_hal.h firmware/src/hal/imu_hal.h firmware/src/boards/
git commit -m "feat(firmware): HAL de light-sleep (sleep_hal, has_light_sleep, stub motion IMU)"
```

---

### Task 2: Hooks de sono no BLE (`ble_sleep_prepare` / `ble_sleep_wake`)

**Files:**
- Modify: `firmware/src/ble.h`
- Modify: `firmware/src/ble.cpp`

**Interfaces:**
- Consumes: nada da Task 1.
- Produces:
  - `void ble_sleep_prepare(void)` — desconecta peers, para advertising, `NimBLEDevice::deinit(true)`; bonds sobrevivem (NVS)
  - `void ble_sleep_wake(void)` — re-roda `ble_init()` completo (server, HID, data service, advertising)

- [ ] **Step 1: Declarações em `ble.h`**

Adicionar após `void ble_debug_status(void);`:

```cpp
// Light-sleep hooks. prepare() tears the whole NimBLE stack down so the BT
// controller can power-gate during light sleep; wake() re-runs ble_init().
// Bonds live in NVS and survive deinit — the host reconnects without
// re-pairing, and the daemon's dropout-reconnect machinery does the rest.
void ble_sleep_prepare(void);
void ble_sleep_wake(void);
```

- [ ] **Step 2: Implementação em `ble.cpp`**

Adicionar ao final de `firmware/src/ble.cpp`:

```cpp
void ble_sleep_prepare(void) {
    if (server) {
        for (size_t i = 0; i < server->getConnectedCount(); i++) {
            server->disconnect(server->getPeerInfo(i).getConnHandle());
        }
    }
    NimBLEDevice::stopAdvertising();
    NimBLEDevice::deinit(true);   // release controller + host stack
    server = nullptr;             // demais ponteiros (hid_dev, *_char) são
                                  // reatribuídos pelo ble_init() no wake
    state = BLE_STATE_INIT;
    // Ao reconectar, o onSubscribe do REQ_CHAR pede refresh imediato — a tela
    // repopula na hora em vez de esperar o poll de 60s do daemon.
    has_received_data = false;
}

void ble_sleep_wake(void) {
    ble_init();
}
```

Notas de segurança (já verificadas no código atual): `ble_tick()` guarda o watchdog com `server &&`; `ble_send_telemetry`/`ble_keyboard_*` guardam com `state == BLE_STATE_CONNECTED`; entre prepare e wake o `loop()` não roda (o `sleep_tick` bloqueia), então nenhum ponteiro dangling é tocado.

- [ ] **Step 3: Build**

Run: `pio run -d firmware -e waveshare_amoled_216`
Expected: `SUCCESS`.

- [ ] **Step 4: Commit**

```bash
git add firmware/src/ble.h firmware/src/ble.cpp
git commit -m "feat(firmware): hooks BLE pra light-sleep (deinit no sono, re-init + refresh no wake)"
```

---

### Task 3: Hooks de sono no WiFi Sprint (`sprint_net_sleep_prepare` / `sprint_net_sleep_wake`)

**Files:**
- Modify: `firmware/src/sprint_net.h`
- Modify: `firmware/src/sprint_net.cpp`

**Interfaces:**
- Consumes: nada das tasks anteriores.
- Produces:
  - `void sprint_net_sleep_prepare(void)` — `WiFi.disconnect(true)` + `WiFi.mode(WIFI_OFF)` se houver creds
  - `void sprint_net_sleep_wake(void)` — `WiFi.mode(WIFI_STA)` + `WiFi.begin()` e força fetch imediato
  - Stubs vazios no branch `#else` (boards sem WiFi linkam igual)

- [ ] **Step 1: Declarações em `sprint_net.h`**

Adicionar ao final de `firmware/src/sprint_net.h`:

```cpp
void sprint_net_sleep_prepare(void);   // rádio off pro light-sleep (creds ficam)
void sprint_net_sleep_wake(void);      // re-associa e força fetch imediato
```

- [ ] **Step 2: Implementação no branch `#ifdef BOARD_HAS_WIFI`**

Em `firmware/src/sprint_net.cpp`, adicionar logo após `sprint_net_debug_status` (ainda dentro do `#ifdef BOARD_HAS_WIFI`):

```cpp
void sprint_net_sleep_prepare(void) {
    // Derruba o STA pro rádio não ficar associado durante o light-sleep.
    // Creds continuam em RAM/NVS — o wake re-associa.
    if (s_ssid[0]) {
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
    }
}

void sprint_net_sleep_wake(void) {
    if (!s_ssid[0]) return;
    WiFi.mode(WIFI_STA);
    WiFi.begin(s_ssid, s_pw);
    s_last_fetch = 0;   // sprint_net_tick fetcha assim que WL_CONNECTED
}
```

E no branch `#else` (stubs), adicionar:

```cpp
void sprint_net_sleep_prepare(void) {}
void sprint_net_sleep_wake(void) {}
```

- [ ] **Step 3: Build de regressão (S3 com WiFi + C6 sem WiFi)**

Run: `pio run -d firmware -e waveshare_amoled_216 && pio run -d firmware -e waveshare_amoled_216_c6`
Expected: 2× `SUCCESS` (o env C6 prova que os stubs linkam).

- [ ] **Step 4: Commit**

```bash
git add firmware/src/sprint_net.h firmware/src/sprint_net.cpp
git commit -m "feat(firmware): hooks WiFi pra light-sleep (rádio off no sono, re-associa + fetch no wake)"
```

---

### Task 4: Núcleo — `sleep.{h,cpp}` + integração no `loop()`

**Files:**
- Create: `firmware/src/sleep.h`
- Create: `firmware/src/sleep.cpp`
- Modify: `firmware/src/idle_cfg.h`
- Modify: `firmware/src/main.cpp`

**Interfaces:**
- Consumes:
  - `board_caps().has_light_sleep` (Task 1)
  - `sleep_hal_wake_pins_idle()`, `sleep_hal_prepare_gpio_wakeup()` (Task 1)
  - `imu_hal_motion_detected()` (Task 1, stub false)
  - `ble_sleep_prepare()`, `ble_sleep_wake()` (Task 2)
  - `sprint_net_sleep_prepare()`, `sprint_net_sleep_wake()` (Task 3)
  - Existentes: `idle_is_asleep()`, `idle_consume_wake_press()`, `power_hal_*`, `touch_hal_read()`, `wifi_portal_active()`
- Produces: `void sleep_tick(void)` — chamado uma vez por `loop()`.

- [ ] **Step 1: Config em `idle_cfg.h`**

Adicionar ao final de `firmware/src/idle_cfg.h`:

```cpp
// Light-sleep: período do timer-wake pra fazer poll das fontes que são só I2C
// (PWR via AXP2101, IMU). Toque e botões laterais acordam na hora via GPIO;
// PWR/movimento têm latência de até este valor.
#define LIGHT_SLEEP_POLL_MS         1000
```

- [ ] **Step 2: `sleep.h`**

Criar `firmware/src/sleep.h`:

```cpp
#pragma once

// Light-sleep no ocioso (Andar 1 do spec docs/superpowers/specs/2026-07-17-
// battery-optimization-design.md). Quando o idle já apagou o painel
// (STATE_ASLEEP), sleep_tick() derruba BLE/WiFi e entra em
// esp_light_sleep_start(), bloqueando o loop() até um wake real (toque,
// botão lateral, PWR, USB plugado). Boards sem suporte
// (BoardCaps.has_light_sleep == false) retornam na hora e mantêm o
// comportamento antigo (só fade de brilho).
//
// Andar 2 (futuro — deep-sleep escalonado): o while de sleep_cycle() é o
// ponto de extensão. Acumular o tempo total dormido; ao cruzar o limiar
// (~1-2h), trocar a re-entrada em light-sleep por esp_deep_sleep_start()
// com esp_sleep_enable_ext1_wakeup() nos mesmos pinos (GPIO 0/11/18 são
// RTC-capable no S3). Custa um reboot de ~2s no wake — irrelevante depois
// de horas desligado.
void sleep_tick(void);
```

- [ ] **Step 3: `sleep.cpp`**

Criar `firmware/src/sleep.cpp`:

```cpp
#include <Arduino.h>
#include <esp_sleep.h>
#include "sleep.h"
#include "idle.h"
#include "idle_cfg.h"
#include "ble.h"
#include "sprint_net.h"
#include "wifi_portal.h"
#include "hal/board_caps.h"
#include "hal/power_hal.h"
#include "hal/touch_hal.h"
#include "hal/sleep_hal.h"
#include "hal/imu_hal.h"

// Roda o ciclo de sono: dorme em light-sleep, acorda a cada
// LIGHT_SLEEP_POLL_MS (timer) pra poll das fontes I2C-only, e só retorna num
// wake "de verdade" (GPIO, PWR, USB, movimento). BLE e WiFi ficam desligados
// o ciclo inteiro — são religados por sleep_tick() depois do break.
static void sleep_cycle(void) {
    while (true) {
        // Armar GPIO wake com pino já assertado (dedo no painel segurando o
        // INT low, botão preso) = wake instantâneo. Nesse caso dorme só com
        // o timer e re-tenta armar na próxima volta.
        if (sleep_hal_wake_pins_idle()) {
            sleep_hal_prepare_gpio_wakeup();
        } else {
            // Sem desarmar explicitamente, os pinos armados numa volta
            // anterior continuam ativos e um pino segurado causaria wake
            // instantâneo pra sempre.
            esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
        }
        esp_sleep_enable_timer_wakeup(LIGHT_SLEEP_POLL_MS * 1000ULL);
        esp_light_sleep_start();

        if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) {
            Serial.println("sleep: wake por GPIO (toque/botão)");
            break;
        }
        // Timer wake: poll das fontes sem pino de interrupt.
        power_hal_tick();   // AXP2101: IRQ de PWR? VBUS voltou?
        if (power_hal_pwr_pressed() || power_hal_pwr_long_pressed()
                                     || power_hal_pwr_released()) {
            // Limitação conhecida: o gesto hold-to-pair não funciona DO SONO
            // (as flags são consumidas aqui). Com o BLE desligado durante o
            // sono ele não faria sentido mesmo — o primeiro hold só acorda.
            Serial.println("sleep: wake por PWR");
            break;
        }
        if (!IDLE_SLEEP_WHEN_CHARGING && power_hal_is_vbus_in()) {
            Serial.println("sleep: wake por USB plugado");
            break;
        }
        if (imu_hal_motion_detected()) {
            Serial.println("sleep: wake por movimento");
            break;
        }
    }
}

void sleep_tick(void) {
    if (!board_caps().has_light_sleep) return;
    if (!idle_is_asleep()) return;              // ainda acordado ou em fade
    if (wifi_portal_active()) return;           // portal é dono do rádio
    if (!IDLE_SLEEP_WHEN_CHARGING && power_hal_is_vbus_in()) return;

    Serial.println("sleep: entrando em light-sleep");
    Serial.flush();
    ble_sleep_prepare();
    sprint_net_sleep_prepare();

    sleep_cycle();

    sprint_net_sleep_wake();
    ble_sleep_wake();
    // O INT do CST9220 fica low até o dado ser lido; sem este flush o pino
    // nunca mais gera edge e o touch morre depois de um wake-por-toque.
    uint16_t tx, ty; bool tp;
    touch_hal_read(&tx, &ty, &tp);
    // Começa o fade-in. O press que acordou fica swallowed (semântica do
    // idle_consume_wake_press) — a ação normal dispara no segundo toque.
    idle_consume_wake_press();
}
```

- [ ] **Step 4: Integração no `main.cpp`**

Em `firmware/src/main.cpp`:
1. Adicionar `#include "sleep.h"` junto aos includes de módulos (após `#include "idle_cfg.h"`).
2. No início de `loop()`, logo após `idle_tick();`, adicionar:

```cpp
    idle_tick();
    sleep_tick();   // se o painel apagou, bloqueia em light-sleep até um wake
```

- [ ] **Step 5: Build de regressão nos 4 envs**

Run: `cd firmware && for e in waveshare_amoled_216 waveshare_amoled_18 waveshare_amoled_216_c6 waveshare_amoled_18_c6; do pio run -e $e || break; done`
Expected: 4× `SUCCESS`.

- [ ] **Step 6: Validação no hardware — sleep/wake básico**

1. **Temporariamente** reduzir o timeout de idle pra testar sem esperar 30 min: em `idle_cfg.h`, `#define IDLE_TIMEOUT_MS (60UL * 1000UL)` (1 min). Build + flash:
   `pio run -d firmware -e waveshare_amoled_216 -t upload --upload-port /dev/cu.usbmodem101`
2. Abrir monitor serial (`pio device monitor -p /dev/cu.usbmodem101 -b 115200` ou `cat`), esperar ~1 min sem tocar.
   Expected no serial: `sleep: entrando em light-sleep` e o daemon (log do Mac) mostrando desconexão BLE.
3. Pressionar botão lateral. Expected: `sleep: wake por GPIO (toque/botão)`, `BLE: init complete`, fade-in da tela, daemon reconecta e empurra payload (log do daemon mostra `Sent:` em até ~60s, antecipado pelo refresh request).
4. Repetir com: toque no painel (mesmo wake GPIO) e botão PWR (esperar até ~1s — wake por timer: `sleep: wake por PWR`).
5. Plugar USB com o device dormindo. Expected: `sleep: wake por USB plugado`.
6. **Reverter** `IDLE_TIMEOUT_MS` para `(30UL * 60UL * 1000UL)`.
7. Se o BLE não reconstruir (`ble_init` falhar ou daemon não reconectar): fallback documentado — trocar `ble_sleep_prepare` para só `disconnect` + `stopAdvertising` sem `deinit`, e `ble_sleep_wake` para `start_advertising` (menos economia, mas isola se o problema é o ciclo deinit/init do NimBLE). Não commitar o fallback sem medir.

- [ ] **Step 7: Commit**

```bash
git add firmware/src/sleep.h firmware/src/sleep.cpp firmware/src/idle_cfg.h firmware/src/main.cpp
git commit -m "feat(firmware): light-sleep no ocioso (wake GPIO + poll 1s de PWR/IMU/USB)"
```

---

### Task 5: Wake por movimento (IMU) + documentação

**Files:**
- Modify: `firmware/src/boards/waveshare_amoled_216/imu.cpp`
- Modify: `docs/superpowers/specs/2026-07-17-battery-optimization-design.md` (status)
- Modify: `CLAUDE.md` (gotcha novo)

**Interfaces:**
- Consumes: `imu_hal_motion_detected()` declarado na Task 1, chamado por `sleep.cpp` (Task 4).
- Produces: implementação real do motion wake no 2.16 (demais boards ficam no stub `false`).

- [ ] **Step 1: Implementação no `imu.cpp` do 2.16**

Substituir o stub da Task 1 em `firmware/src/boards/waveshare_amoled_216/imu.cpp`:

```cpp
// Wake-por-movimento pro light-sleep: lê o acelerômetro na cadência do poll
// externo (1s, chamado pelo sleep.cpp) e dispara quando o delta contra a
// última amostra passa do limiar — device parado na mesa fica abaixo de ~0.02g
// de ruído; pegar no device ou esbarrar na mesa passa de 0.15g folgado.
#define IMU_WAKE_DELTA_G  0.15f

bool imu_hal_motion_detected(void) {
    if (!imu_ok) return false;
    static float lax = 0, lay = 0, laz = 0;
    static bool primed = false;
    float ax, ay, az;
    if (!imu.getAccelerometer(ax, ay, az)) return false;
    bool moved = false;
    if (primed) {
        float d = fabsf(ax - lax) + fabsf(ay - lay) + fabsf(az - laz);
        moved = (d > IMU_WAKE_DELTA_G);
    }
    lax = ax; lay = ay; laz = az;
    primed = true;
    return moved;
}
```

- [ ] **Step 2: Build + flash + validação**

Run: `pio run -d firmware -e waveshare_amoled_216 -t upload --upload-port /dev/cu.usbmodem101`
Com o timeout de idle normal (30 min) não dá pra testar rápido — repetir o passo 6 da Task 4 com timeout temporário de 1 min: device dormindo → dar um toque na mesa / pegar o device. Expected: `sleep: wake por movimento` em até ~1s. Reverter o timeout.

- [ ] **Step 3: Atualizar status do spec**

Em `docs/superpowers/specs/2026-07-17-battery-optimization-design.md`, trocar a linha de status:

```markdown
**Status:** Andar 1 implementado (2026-07-31) — light-sleep no ocioso no 2.16.
Medição da autonomia projetada em andamento via usage_report. Andar 2
(deep-sleep escalonado após ~1-2h de sono) pendente, gancho em sleep.h.
```

- [ ] **Step 4: Gotcha novo no CLAUDE.md**

Adicionar ao final da lista "Critical gotchas" do `CLAUDE.md` do projeto:

```markdown
14. **Light-sleep no ocioso (só `waveshare_amoled_216`).** Quando o idle apaga o painel, `sleep.cpp` derruba BLE (`NimBLEDevice::deinit`) e WiFi e dorme em `esp_light_sleep_start()` — o daemon vê uma desconexão normal e reconecta ao wake. Wake: GPIO (toque/botões, instantâneo) + timer de 1s (poll de PWR/AXP, USB, IMU). Boards C6 ficam no fade antigo (`has_light_sleep=false` — pinos não são RTC-capable). Ao mexer no ciclo: o flush de `touch_hal_read` pós-wake é obrigatório (INT do CST9220 trava low), e o gesto hold-to-pair não funciona a partir do sono (flags de PWR são consumidas no poll).
```

- [ ] **Step 5: Build final nos 4 envs + commit**

Run: `cd firmware && for e in waveshare_amoled_216 waveshare_amoled_18 waveshare_amoled_216_c6 waveshare_amoled_18_c6; do pio run -e $e || break; done`
Expected: 4× `SUCCESS`.

```bash
git add firmware/src/boards/waveshare_amoled_216/imu.cpp docs/superpowers/specs/2026-07-17-battery-optimization-design.md CLAUDE.md
git commit -m "feat(firmware): wake por movimento via IMU no light-sleep + docs"
```

---

### Task 6: Medição — baseline vs. pós (não-código)

**Files:** nenhum (usa `tools/usage_report.py` + `~/.config/claude-usage-monitor/usage_log.jsonl`).

- [ ] **Step 1: Registrar o baseline pré-mudança**

Os dados já coletados (13–31/07) servem de baseline: ocioso overnight ~4.4%/h, ativo ~9–12%/h, autonomia observada ~20–26h. Anotar num comentário de commit ou na spec.

- [ ] **Step 2: Deixar rodando 1-2 noites com o firmware novo**

Não mexer no device à noite (deixar o Mac dormir como de costume).

- [ ] **Step 3: Comparar**

Run: `python3 tools/usage_report.py` (ou análise direta do `usage_log.jsonl` — intervalos `chg==0`).
Expected: taxa de descarga overnight < 1%/h (meta do spec: autonomia projetada ≥ 6h ativo + overnight não-zera-mais). Se ficar acima de 2%/h, investigar: (a) sleep não está sendo alcançado (gate errado), (b) wake loops (ver serial: `sleep: entrando` repetido em rajada), (c) BLE deinit/init vazando (fallback da Task 4 step 6.7).

- [ ] **Step 4: Decidir Andar 2**

Com a taxa overnight medida: se o device ainda morre entre "saí do trabalho" e "voltei de manhã" (~15h), implementar o deep-sleep escalonado (gancho já documentado em `sleep.h`). Se sobreviver com folga, Andar 2 vira nice-to-have.

---

## Fora de escopo deste plano (follow-ups do spec, nesta ordem)

Cada um deve vir com sua própria medição de autonomia projetada (spec, "ordem de implementação" passo 4):

1. **Brilho:** baixar `DISPLAY_DEFAULT_BRIGHTNESS` (200 → ~160) e/ou auto-dim antes do fade.
2. **BLE ativo:** aumentar connection interval + slave latency nos parâmetros NimBLE (menos wakeups de rádio no estado acordado — ataca os 9–12%/h do uso ativo).
3. **WiFi no ativo:** `WiFi.setSleep(true)` entre fetches do Sprint.
4. **Heatmap gate:** `heatmap_update` só na tela ativa (hoje roda ~72 setters LVGL em tela inativa).
5. **Light-sleep no `waveshare_amoled_18` (S3):** pinos são RTC-capable (TP_INT=21, GPIO0) — flipar `has_light_sleep` + implementar o `sleep.cpp` do board.
6. **Andar 2 (deep-sleep escalonado):** gancho em `sleep.h`; decidir na Task 6.
