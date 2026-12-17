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

#ifdef DIAG_SLEEP
// DIAG: breadcrumbs em RTC_NOINIT (sobrevivem a reboot por WDT/panic) — a
// última etapa do ciclo sleep/wake diz ONDE travou quando o loop não volta.
#include <esp_attr.h>
#include <string.h>
struct Crumb { uint32_t magic, stage, stage_ms, enters, wakes_gpio, wakes_timer, wakes_other; };
static RTC_NOINIT_ATTR Crumb crumb;
static void crumb_set(uint32_t st) {
    if (crumb.magic != 0xC0FFEE42) { memset(&crumb, 0, sizeof(crumb)); crumb.magic = 0xC0FFEE42; }
    crumb.stage = st; crumb.stage_ms = millis();
}
void sleep_diag_print(void) {
    if (crumb.magic != 0xC0FFEE42) { Serial.println("sleep: crumbs vazios (1o boot)"); return; }
    static const char* nm[] = {"-", "1 entrando", "2 pos-ble/wifi prepare", "3 em light-sleep",
        "4 acordou", "5 pos-sprint_net_wake", "6 pos-ble_sleep_wake", "7 pos-touch_flush", "8 wake concluido"};
    Serial.printf("sleep: ultima etapa=%s (em %lu ms do boot) enters=%lu wakes gpio=%lu timer=%lu outro=%lu\n",
        crumb.stage < 9 ? nm[crumb.stage] : "?", (unsigned long)crumb.stage_ms,
        (unsigned long)crumb.enters, (unsigned long)crumb.wakes_gpio,
        (unsigned long)crumb.wakes_timer, (unsigned long)crumb.wakes_other);
}
#define CRUMB(n) crumb_set(n)
#else
#define CRUMB(n) ((void)0)
#endif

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
        CRUMB(3);
        esp_light_sleep_start();
        CRUMB(4);
        // Causa lida ANTES de restaurar os pinos; a restauração roda a CADA wake
        // (inclusive os de timer de 1 s), senão o INT do toque fica em LOW_LEVEL
        // com handler de borda durante a janela até a próxima volta.
        const esp_sleep_wakeup_cause_t wake_cause = esp_sleep_get_wakeup_cause();
        sleep_hal_restore_gpio();
#ifdef DIAG_SLEEP
        { esp_sleep_wakeup_cause_t c = wake_cause;
          if (c == ESP_SLEEP_WAKEUP_GPIO) crumb.wakes_gpio++;
          else if (c == ESP_SLEEP_WAKEUP_TIMER) crumb.wakes_timer++;
          else crumb.wakes_other++; }
#endif

        if (wake_cause == ESP_SLEEP_WAKEUP_GPIO) {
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


#ifdef DIAG_SLEEP
// DIAG: tempos do último wake, enviados ao daemon por BLE (a serial USB some
// no light-sleep, então não dá pra medir por lá). Removível junto com o flag.
static struct { bool pending; uint32_t slept, wifi, ble, touch, wake_end; } dg;

void sleep_diag_poll(void) {
    if (!dg.pending || ble_get_state() != BLE_STATE_CONNECTED) return;
    char buf[160];
    snprintf(buf, sizeof(buf),
        "{\"dg\":1,\"slept\":%lu,\"wifi\":%lu,\"ble\":%lu,\"touch\":%lu,\"conn\":%lu}",
        (unsigned long)dg.slept, (unsigned long)dg.wifi, (unsigned long)dg.ble,
        (unsigned long)dg.touch, (unsigned long)(millis() - dg.wake_end));
    ble_send_diag(buf);
    dg.pending = false;
}
#endif

void sleep_tick(void) {
    if (!board_caps().has_light_sleep) return;
    if (!idle_is_dark()) return;                // acordado ou ainda no fade-out: espera o painel apagar
    if (wifi_portal_active()) {
        // Portal aberto + idle expirado = ninguém usando a tela de setup.
        // Fecha o portal e prossegue — o WiFi volta a ser STA no wake.
        wifi_portal_stop();
    }
    if (!IDLE_SLEEP_WHEN_CHARGING && power_hal_is_vbus_in()) return;

    Serial.println("sleep: entrando em light-sleep");
    Serial.flush();
    CRUMB(1);
#ifdef DIAG_SLEEP
    crumb.enters++;
#endif
    ble_sleep_prepare();
    sprint_net_sleep_prepare();
    CRUMB(2);

#ifdef DIAG_SLEEP
    uint32_t dg_enter = millis();
#endif
    sleep_cycle();
#ifdef DIAG_SLEEP
    uint32_t dg0 = millis();
    dg.slept = dg0 - dg_enter;
#endif

    // Deliberately not fed here: this cleanup (BLE stack re-init, battery
    // notify, touch INT release) is expected to finish in milliseconds. If
    // any call inside it wedges, the TWDT armed in main.cpp's watchdog_init()
    // has nothing resetting it and reboots with a backtrace instead of
    // leaving the board stuck until a manual power cycle.
    sprint_net_sleep_wake();
    CRUMB(5);
#ifdef DIAG_SLEEP
    dg.wifi = millis() - dg0;
#endif
    ble_sleep_wake();
    CRUMB(6);
#ifdef DIAG_SLEEP
    dg.ble = millis() - dg0;
#endif
    // ble_sleep_wake() re-roda ble_init(), que reseta o characteristic de
    // bateria pro placeholder de 100% — repõe o valor real na hora pra não
    // ficar preso em 100% até a próxima mudança de pct no loop principal.
    ble_set_battery_level(power_hal_battery_pct());
    // Solta o INT do CST9220 (fica low até o dado ser lido) pra novos edges
    // de toque voltarem a disparar o ISR. touch_hal_read não serve aqui: seu
    // gate em touch_data_ready pula a leitura exatamente no caso que importa
    // (toque durante o sono, ISR não rodou).
    touch_hal_flush();
    CRUMB(7);
#ifdef DIAG_SLEEP
    dg.touch = millis() - dg0;
    dg.wake_end = millis();
    dg.pending = true;
#endif
    if (reset_woke) {
        reset_woke = false;
        reset_armed = false;                 // um chime por deadline
        reset_chimed_at_ms = millis() ? millis() : 1;
        sound_hal_play_reset();
    }
    // Começa o fade-in. O press que acordou fica swallowed (semântica do
    // idle_consume_wake_press) — a ação normal dispara no segundo toque.
    idle_consume_wake_press();
    CRUMB(8);
}
