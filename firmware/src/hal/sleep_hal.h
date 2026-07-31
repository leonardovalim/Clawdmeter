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
