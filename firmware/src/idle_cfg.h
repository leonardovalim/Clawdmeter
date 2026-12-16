#pragma once

// Auto-sleep / idle screen-off configuration.
// All tunables live here so nothing is hard-coded in main.cpp / idle.cpp.

#define IDLE_TIMEOUT_MS             (30UL * 60UL * 1000UL)  // 30 min

// Adaptive idle timeout: instead of a single fixed IDLE_TIMEOUT_MS, the
// effective screen-off delay slides on a continuous scale driven by two
// signals from main.cpp (how long session_pct has gone unchanged, and how
// fast it's currently climbing — see usage_rate.h):
//
//   effective = IDLE_TIMEOUT_MS
//               - (IDLE_TIMEOUT_MS - IDLE_TIMEOUT_MIN_MS) * stale_fraction
//               + IDLE_TIMEOUT_HEAVY_BONUS_MS * rate_fraction
//
// stale_fraction ramps 0→1 linearly over PCT_STALE_RAMP_MS of no % change
// (0 = just changed, 1 = fully stale) — pulls the timeout down toward the
// floor the longer nobody appears to be at the machine. rate_fraction ramps
// 0→1 as usage_rate_per_hour() approaches USAGE_RATE_HEAVY_PCT_PER_HOUR —
// stretches the timeout up while usage is heavy. The two are naturally
// close to mutually exclusive (heavy use keeps % moving, so stale_fraction
// stays near 0), so no explicit precedence is needed — see main.cpp's
// compute_idle_timeout_ms().
#define IDLE_TIMEOUT_MIN_MS          (15UL * 60UL * 1000UL)  // floor once fully stale (5 min was too aggressive: idle account sits at 0% forever)
#define IDLE_TIMEOUT_HEAVY_BONUS_MS  (30UL * 60UL * 1000UL)  // max extra time at heavy pace
#define PCT_STALE_RAMP_MS            (15UL * 60UL * 1000UL)  // no-change window for full ramp-down
#define USAGE_RATE_HEAVY_PCT_PER_HOUR 20.0f  // %/hour for full bonus (matches usage_rate.cpp's Heavy tier, 0.33%/min)

#define IDLE_FADE_OUT_MS            400      // fade-to-black duration
#define IDLE_FADE_IN_MS             180      // wake fade-in (snappier)
#define IDLE_FADE_STEP_MS           20       // tick interval per fade step

#define DISPLAY_DEFAULT_BRIGHTNESS  200      // active-screen brightness

// When false, the device never enters sleep while USB power is present (also
// wakes from sleep when USB is plugged back in). Useful when sitting on a
// desk plugged in — also covers battery-less hardware that's always on USB.
// Set true to sleep regardless of power source.
#ifdef DIAG_SLEEP
#define IDLE_SLEEP_WHEN_CHARGING    true    // DIAG: dorme também no USB p/ capturar log
#else
#define IDLE_SLEEP_WHEN_CHARGING    false   // não dormir no USB
#endif

// When true, a touch on the dark panel wakes the device (first touch is
// consumed for wake only, second touch acts normally). When false, touch is
// fully ignored during sleep — useful if cats/sleeves brushing the panel
// overnight would be a problem.
#define IDLE_WAKE_ON_TOUCH          true

// Light-sleep: período do timer-wake pra fazer poll das fontes que são só I2C
// (PWR via AXP2101, IMU). Toque e botões laterais acordam na hora via GPIO;
// PWR/movimento têm latência de até este valor.
#define LIGHT_SLEEP_POLL_MS         1000
