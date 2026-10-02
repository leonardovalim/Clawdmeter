#include <Arduino.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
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
#include "hal/sound_hal.h"

// Roda o ciclo de sono: dorme em light-sleep, acorda a cada
// LIGHT_SLEEP_POLL_MS (timer) pra poll das fontes I2C-only, e só retorna num
// wake "de verdade" (GPIO, PWR, USB, movimento). BLE e WiFi ficam desligados
// o ciclo inteiro — são religados por sleep_tick() depois do break.
static bool     reset_armed = false;
static uint32_t reset_deadline_ms = 0;
static bool     reset_woke = false;          // este wake foi pelo deadline
static uint32_t reset_chimed_at_ms = 0;      // 0 = nenhum chime pendente de dedupe

void sleep_set_reset_deadline(bool armed, uint32_t deadline_ms) {
    reset_armed = armed;
    reset_deadline_ms = deadline_ms;
}

bool sleep_take_reset_chimed(void) {
    bool fresh = reset_chimed_at_ms != 0 && (millis() - reset_chimed_at_ms) < 10UL * 60UL * 1000UL;
    reset_chimed_at_ms = 0;
    return fresh;
}

static void sleep_cycle(void) {
    while (true) {
        esp_task_wdt_reset();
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
            // Um TP_INT preso em LOW (toque real ou espúrio durante o sono)
            // deixa wake_pins_idle() falso pra sempre e o wake por GPIO
            // desarmado pro resto do ciclo — sem isso o CST9220 nunca solta
            // o INT (só quem lê o dado via I2C libera) e só sobra PWR/USB/
            // movimento como saída, podendo travar o loop por tempo
            // indefinido. Drena aqui pra soltar o INT assim que possível.
            touch_hal_flush();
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
        if (reset_armed && (int32_t)(millis() - reset_deadline_ms) >= 0) {
            Serial.println("sleep: wake pelo reset da sessão (chime)");
            reset_woke = true;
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
    if (wifi_portal_active()) {
        // Portal aberto + idle expirado = ninguém usando a tela de setup.
        // Fecha o portal e prossegue — o WiFi volta a ser STA no wake.
        wifi_portal_stop();
    }
    if (!IDLE_SLEEP_WHEN_CHARGING && power_hal_is_vbus_in()) return;

    Serial.println("sleep: entrando em light-sleep");
    Serial.flush();
    ble_sleep_prepare();
    sprint_net_sleep_prepare();

    sleep_cycle();

    // Deliberately not fed here: this cleanup (BLE stack re-init, battery
    // notify, touch INT release) is expected to finish in milliseconds. If
    // any call inside it wedges, the TWDT armed in main.cpp's watchdog_init()
    // has nothing resetting it and reboots with a backtrace instead of
    // leaving the board stuck until a manual power cycle.
    sprint_net_sleep_wake();
    ble_sleep_wake();
    // ble_sleep_wake() re-roda ble_init(), que reseta o characteristic de
    // bateria pro placeholder de 100% — repõe o valor real na hora pra não
    // ficar preso em 100% até a próxima mudança de pct no loop principal.
    ble_set_battery_level(power_hal_battery_pct());
    // Solta o INT do CST9220 (fica low até o dado ser lido) pra novos edges
    // de toque voltarem a disparar o ISR. touch_hal_read não serve aqui: seu
    // gate em touch_data_ready pula a leitura exatamente no caso que importa
    // (toque durante o sono, ISR não rodou).
    touch_hal_flush();
    if (reset_woke) {
        reset_woke = false;
        reset_armed = false;                 // um chime por deadline
        reset_chimed_at_ms = millis() ? millis() : 1;
        sound_hal_play_reset();
    }
    // Começa o fade-in. O press que acordou fica swallowed (semântica do
    // idle_consume_wake_press) — a ação normal dispara no segundo toque.
    idle_consume_wake_press();
}
