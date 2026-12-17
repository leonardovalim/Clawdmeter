#include "usage_rate.h"
#include <Arduino.h>

// Thresholds in %/min. A 5-hour (300 min) session ÷ 100% = 0.33 %/min to fill
// exactly at the same pace as the session itself resets — the user wants the
// "heavy" tier to start right there (filling in 4–5 hours).
//   < 0.10  →  Idle    (17h+ to fill, basically dormant)
//   < 0.20  →  Normal  (8–17h to fill, slow steady use)
//   < 0.33  →  Active  (5–8h, heavy but not yet pace-matching)
//   >=0.33  →  Heavy   (≤5h, matching or beating the session reset)
#define RATE_THRESH_NORMAL  0.10f
#define RATE_THRESH_ACTIVE  0.20f
#define RATE_THRESH_HEAVY   0.33f

// Minimum span between oldest and newest sample before we trust the computed
// rate. The whole point of the ring buffer is to smooth out single-sample
// jitter — at 60s daemon polling, a 1% bump between two consecutive samples
// looks like 1 %/min (Heavy) but really just means you grew 1% in the last
// minute. We require ~4 min of accumulated history so the rate reflects a
// real trend, not one noisy delta. Side-effect: ~4 min warm-up after boot
// during which we report Idle.
#define MIN_WINDOW_MS       240000UL

#define RING_SIZE 6

// Intervalo mínimo entre amostras gravadas. O daemon reenvia o payload inteiro
// a cada TICK de 5 s enquanto toca música (o "mi" muda a cada tick); sem este
// filtro o ring de 6 posições enchia em ~25 s, nunca chegava a MIN_WINDOW_MS e
// o ritmo ficava preso em "medindo" (grupo 0). Com ~55 s (o poll normal é 60 s)
// o ring cobre ~5 min como sempre.
#define MIN_SAMPLE_GAP_MS   55000UL

struct Sample { uint32_t ms; float pct; };

static Sample ring[RING_SIZE];
static uint8_t count = 0;
static uint8_t head  = 0;  // index of next write slot

static inline uint8_t oldest_idx(void) {
    return (head + RING_SIZE - count) % RING_SIZE;
}

static void usage_rate_reset(void) {
    count = 0;
    head  = 0;
}

bool usage_rate_sample(float session_pct) {
    uint32_t now = millis();
    bool was_reset = false;

    if (count > 0) {
        uint8_t latest = (head + RING_SIZE - 1) % RING_SIZE;
        // Session reset: pct dropped substantially. Restart tracking.
        if (session_pct + 5.0f < ring[latest].pct) {
            usage_rate_reset();
            was_reset = true;
        }
    }

    // Amostra fora do intervalo mínimo: já checamos o reset acima, mas não
    // grava (ver MIN_SAMPLE_GAP_MS).
    if (count > 0 && !was_reset) {
        uint8_t latest = (head + RING_SIZE - 1) % RING_SIZE;
        if (now - ring[latest].ms < MIN_SAMPLE_GAP_MS) return false;
    }

    ring[head] = { now, session_pct };
    head = (head + 1) % RING_SIZE;
    if (count < RING_SIZE) count++;

    return was_reset;
}

// Rate over the full window in %/min, or -1 while warming up. Shared by the
// group classifier and the %/hour accessor so the warm-up rule lives once.
static float rate_pct_per_min(void) {
    if (count < 2) return -1.0f;

    uint8_t o = oldest_idx();
    uint8_t l = (head + RING_SIZE - 1) % RING_SIZE;
    uint32_t dt = ring[l].ms - ring[o].ms;
    if (dt < MIN_WINDOW_MS) return -1.0f;

    float dp = ring[l].pct - ring[o].pct;
    if (dp < 0.0f) dp = 0.0f;
    return dp * 60000.0f / (float)dt;
}

int usage_rate_group(void) {
    float rate = rate_pct_per_min();
    if (rate < RATE_THRESH_NORMAL) return 0;   // includes the -1 warm-up
    if (rate < RATE_THRESH_ACTIVE) return 1;
    if (rate < RATE_THRESH_HEAVY)  return 2;
    return 3;
}

float usage_rate_per_hour(void) {
    float rate = rate_pct_per_min();
    return (rate < 0.0f) ? -1.0f : rate * 60.0f;
}
