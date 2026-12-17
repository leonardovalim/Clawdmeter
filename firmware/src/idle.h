#pragma once
#include <stdbool.h>
#include <stdint.h>

void idle_init(void);
void idle_tick(void);
void idle_note_activity(void);

// Set the "awake" brightness target (0..255). idle owns display brightness
// (it fades between this and 0), so user brightness control routes through
// here. Applied immediately if the screen is currently fully awake; otherwise
// picked up by the next fade-in. See brightness.{h,cpp}.
void idle_set_awake_brightness(uint8_t level);

// Sets the current "awake → sleep" delay used by the STATE_AWAKE check in
// idle_tick(). main.cpp recomputes this every loop() from how stale/heavy
// usage looks (see idle_cfg.h) and pushes it in here — idle.cpp itself has
// no notion of usage %, it just applies whatever delay it's given. Defaults
// to IDLE_TIMEOUT_MS until the first call.
void idle_set_timeout_ms(uint32_t ms);

// Returns true if this press was consumed as a wake-up (caller MUST skip the
// button's normal action). Returns false when already awake — also notes the
// activity, so callers don't need a separate idle_note_activity() call.
bool idle_consume_wake_press(void);

// Touch should NOT count as activity (avoids accidental wakes from pets,
// sleeves, etc.). Callers use this to silently drop touch events while the
// panel is dark.
bool idle_is_asleep(void);

// true só quando o fade-out terminou e o painel está de fato apagado
// (STATE_ASLEEP). Diferente de idle_is_asleep(), que também vale durante o
// fade-out: sleep_tick() usa esta pra só entrar em light-sleep com o brilho
// já em 0 — dormir no meio do fade deixava o AMOLED aceso o sono inteiro.
bool idle_is_dark(void);

#ifdef DIAG_SLEEP
void idle_debug_print(void);   // DIAG: estado, idade da última atividade, timeout efetivo
#endif
