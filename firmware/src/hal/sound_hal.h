#pragma once

// Optional audio output (a passive piezo buzzer driven by LEDC PWM). Used to
// chime when the Claude session limit resets. Boards without a buzzer — the
// AMOLED-1.8 and the C6, whose stock hardware has no speaker output — no-op on
// init/tick and ignore play requests.
//
// Playback is non-blocking: sound_hal_play_reset() only *queues* the chime and
// returns immediately; sound_hal_tick() (called every loop) advances the notes
// so the LVGL render loop never stalls.

void sound_hal_init(void);
void sound_hal_tick(void);
void sound_hal_play_reset(void);

// Short celebratory jingle, fired when sprint tasks land in Done between two
// refreshes. Same non-blocking, ignore-if-unsupported contract as _play_reset.
void sound_hal_play_celebrate(void);

// Two-note descending warning: "at this pace you hit the 5 h limit before the
// reset". Same non-blocking, ignore-if-unsupported contract.
void sound_hal_play_warn(void);

// Very short blip acknowledging an on-screen button tap.
void sound_hal_play_click(void);
