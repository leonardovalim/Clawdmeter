#include "../../hal/sleep_hal.h"

// No RTC-capable wake pins wired for light-sleep on this board (see
// hal/sleep_hal.h) — never called because BoardCaps.has_light_sleep is false.
bool sleep_hal_wake_pins_idle(void) { return true; }
void sleep_hal_prepare_gpio_wakeup(void) {}
void sleep_hal_restore_gpio(void) {}
