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

// NimBLEDevice::deinit(true) → esp_bt_controller_deinit() pode resetar a
// matriz de GPIOs, desfazendo o INPUT_PULLUP dos botões e do INT do touch.
// Reconfiguramos aqui ANTES de qualquer leitura ou arme de wake; sem isso os
// pinos flutuam, leem LOW, e o device nunca arma GPIO wake — fica preso no
// ciclo timer-wake pra sempre (ou até plugar USB, se IDLE_SLEEP_WHEN_CHARGING
// for false).
static void ensure_gpios_configured(void) {
    pinMode(TP_INT,        INPUT_PULLUP);
    pinMode(BTN_BACK_GPIO, INPUT_PULLUP);
    pinMode(BTN_FWD_GPIO,  INPUT_PULLUP);
}

bool sleep_hal_wake_pins_idle(void) {
    ensure_gpios_configured();
    if (digitalRead(TP_INT) == LOW) return false;   // touch event latched
    if (input_hal_is_held(INPUT_BTN_PRIMARY))   return false;
    if (input_hal_is_held(INPUT_BTN_SECONDARY)) return false;
    return true;
}

void sleep_hal_prepare_gpio_wakeup(void) {
    ensure_gpios_configured();
    gpio_wakeup_enable((gpio_num_t)TP_INT,        GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_BACK_GPIO, GPIO_INTR_LOW_LEVEL);
    gpio_wakeup_enable((gpio_num_t)BTN_FWD_GPIO,  GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
}

void sleep_hal_restore_gpio(void) {
    gpio_wakeup_disable((gpio_num_t)TP_INT);
    gpio_wakeup_disable((gpio_num_t)BTN_BACK_GPIO);
    gpio_wakeup_disable((gpio_num_t)BTN_FWD_GPIO);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_GPIO);
    // Por último, de propósito: não depende do que o driver faz com int_type nas
    // chamadas acima. O handler do attachInterrupt() continua registrado.
    gpio_set_intr_type((gpio_num_t)TP_INT, GPIO_INTR_NEGEDGE);
    // Os botões são lidos por polling (input_hal_is_held), sem handler. O
    // pinMode() de ensure_gpios_configured() preserva o int_type atual: com
    // LOW_LEVEL sobrando do sono, segurar o botão acordado dispararia
    // interrupção por nível sem ninguém atendendo. DISABLE fecha isso.
    gpio_set_intr_type((gpio_num_t)BTN_BACK_GPIO, GPIO_INTR_DISABLE);
    gpio_set_intr_type((gpio_num_t)BTN_FWD_GPIO,  GPIO_INTR_DISABLE);
}
