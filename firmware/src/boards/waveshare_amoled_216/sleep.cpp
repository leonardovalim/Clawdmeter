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
