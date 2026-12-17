#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>
#include <ArduinoJson.h>
#include <esp_heap_caps.h>
#include <esp_task_wdt.h>
#include <esp_system.h>

#include "data.h"
#include "ui.h"
#include "ble.h"
#include "splash.h"
#include "usage_rate.h"
#include "limit_alert.h"
#include "reset_fmt.h"
#include "idle.h"
#include "idle_cfg.h"
#include "sleep.h"
#include "brightness.h"
#include "sprint_net.h"
#include "wifi_portal.h"

#include "hal/board_caps.h"
#include "hal/display_hal.h"
#include "hal/touch_hal.h"
#include "hal/input_hal.h"
#include "hal/power_hal.h"
#include "hal/imu_hal.h"
#include "hal/sound_hal.h"

static UsageData usage = {};

// Adaptive idle timeout inputs (see idle_cfg.h for the formula). Tracks how
// long session_pct has gone unchanged; usage_rate_per_hour() covers the
// "heavy pace" side, no separate state needed for that.
static float    last_seen_session_pct = -1.0f;  // sentinel: no sample yet
static LimitAlertState limit_alert_state = {false, false};
static uint32_t last_pct_change_ms = 0;

// Slides IDLE_TIMEOUT_MS down toward IDLE_TIMEOUT_MIN_MS the longer
// session_pct has sat unchanged (nobody's likely at the machine), and up
// toward +IDLE_TIMEOUT_HEAVY_BONUS_MS the closer usage pace is to the Heavy
// tier (someone's clearly at the machine, working hard). Called every
// loop() so the stale side keeps sliding even between BLE payloads.
static uint32_t compute_idle_timeout_ms(uint32_t now) {
    uint32_t stale_ms = now - last_pct_change_ms;
    float stale_frac = (float)stale_ms / (float)PCT_STALE_RAMP_MS;
    if (stale_frac > 1.0f) stale_frac = 1.0f;

    float rate = usage_rate_per_hour();  // -1 while warming up/unknown
    float rate_frac = (rate <= 0.0f) ? 0.0f : rate / USAGE_RATE_HEAVY_PCT_PER_HOUR;
    if (rate_frac > 1.0f) rate_frac = 1.0f;

    float ms = (float)IDLE_TIMEOUT_MS
             - (float)(IDLE_TIMEOUT_MS - IDLE_TIMEOUT_MIN_MS) * stale_frac
             + (float)IDLE_TIMEOUT_HEAVY_BONUS_MS * rate_frac;
    if (ms < (float)IDLE_TIMEOUT_MIN_MS) ms = (float)IDLE_TIMEOUT_MIN_MS;
    return (uint32_t)ms;
}

// ---- LVGL draw buffers (partial render mode) ----
// PSRAM-equipped boards (S3) can comfortably hold larger strips. PSRAM-free
// boards (e.g. ESP32-C6) allocate from internal SRAM, so we shrink the strip
// — 480×20 RGB565 = 19 KB × 2 buffers = 38 KB, fits beside everything else.
#ifdef BOARD_HAS_PSRAM
#define BUF_LINES 40
#define LV_BUF_CAPS (MALLOC_CAP_SPIRAM)
#else
#define BUF_LINES 20
#define LV_BUF_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#endif
static uint16_t* buf1 = nullptr;
static uint16_t* buf2 = nullptr;

static uint32_t my_tick(void) { return millis(); }

static void my_flush_cb(lv_display_t* disp, const lv_area_t* area, uint8_t* px_map) {
    int32_t w = area->x2 - area->x1 + 1;
    int32_t h = area->y2 - area->y1 + 1;
    display_hal_draw_bitmap(area->x1, area->y1, w, h, (uint16_t*)px_map);
    lv_display_flush_ready(disp);
}

static void rounder_cb(lv_event_t* e) {
    lv_area_t* area = (lv_area_t*)lv_event_get_param(e);
    display_hal_round_area(&area->x1, &area->y1, &area->x2, &area->y2);
}

// Touch policy is driven by IDLE_WAKE_ON_TOUCH:
//   true  → a press edge while asleep wakes the device and the first touch is
//           swallowed (mirrors the button wake-consumption); a press while
//           awake counts as activity.
//   false → touch never counts as activity and is fully swallowed while the
//           panel is dark, so pets/sleeves can't wake it overnight and LVGL
//           can't quietly toggle splash<->usage on a black panel.
static void my_touch_cb(lv_indev_t* indev, lv_indev_data_t* data) {
    uint16_t x, y;
    bool pressed;
    touch_hal_read(&x, &y, &pressed);
    const bool raw_pressed = pressed;

    if (IDLE_WAKE_ON_TOUCH) {
        static bool touch_was = false;
        static bool touch_wake_swallowed = false;
        if (raw_pressed && !touch_was) {
            // Press edge — consume as wake if asleep.
            if (idle_consume_wake_press()) {
                touch_wake_swallowed = true;
                pressed = false;
            }
        } else if (!raw_pressed && touch_was) {
            // Release edge.
            if (touch_wake_swallowed) {
                touch_wake_swallowed = false;
                pressed = false;
            }
        } else if (raw_pressed && touch_wake_swallowed) {
            // Held finger through wake — keep hiding until release.
            pressed = false;
        }
        touch_was = raw_pressed;
    } else if (idle_is_asleep()) {
        pressed = false;
    }

    if (pressed) {
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

// Parse a JSON line into UsageData.
static bool parse_json(const char* json, UsageData* out) {
    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, json);
    if (err) {
        Serial.printf("JSON parse error: %s\n", err.c_str());
        return false;
    }

    out->session_pct = doc["s"] | 0.0f;
    out->session_reset_mins = doc["sr"] | -1;
    out->weekly_pct = doc["w"] | 0.0f;
    out->weekly_reset_mins = doc["wr"] | -1;
    strlcpy(out->status, doc["st"] | "unknown", sizeof(out->status));
    out->chime = doc["c"] | false;   // absent (old daemon / chime off) → stay silent
    const char* acct = doc["acct"] | "pro";
    out->enterprise = (strcmp(acct, "ent") == 0);
    out->time_pct = doc["tp"] | 0;
    out->period_days = doc["pd"] | 30;
    strlcpy(out->reset_date, doc["rd"] | "", sizeof(out->reset_date));
    out->clock_epoch = doc["t"] | 0L;
    out->data_age_s = doc["ag"] | 0;
    out->local_epoch = doc["lt"] | (doc["t"] | 0L);   // older daemons only send "t" (clock on)
    out->clock_fmt = doc["tf"] | 24;
    out->ok = doc["ok"] | false;

    // Stats screen
    out->cache_hit_pct = doc["ch"] | -1;
    JsonArray hm = doc["hm"];
    if (hm) {
        for (int i = 0; i < 24; i++) out->hourly[i] = hm[i] | 0;
    } else {
        memset(out->hourly, 0, sizeof(out->hourly));
    }

    // Media screen
    JsonObject mi = doc["mi"];
    if (mi) {
        out->has_media = true;
        strlcpy(out->media_title,  mi["t"] | "", sizeof(out->media_title));
        strlcpy(out->media_artist, mi["a"] | "", sizeof(out->media_artist));
        out->media_playing = (mi["p"] | 0) == 1;
        out->media_pos = mi["ps"] | -1;
        out->media_dur = mi["d"]  | 0;
    } else {
        out->has_media = false;
        out->media_title[0]  = '\0';
        out->media_artist[0] = '\0';
        out->media_playing   = false;
        out->media_pos       = -1;
        out->media_dur       = 0;
    }

    // Burndown screen
    out->bd_source_wifi = false;   // acabou de vir do BLE — sprint_net_get
                                   // vira pra true depois se sobrescrever.
    JsonObject bd = doc["bd"];
    if (bd) {
        out->has_burndown = true;
        out->bd_todo  = bd["td"] | 0;
        out->bd_doing = bd["dg"] | 0;
        out->bd_done  = bd["dn"] | 0;
        out->bd_total = bd["tt"] | 0;
        strlcpy(out->bd_name, bd["sn"] | "", sizeof(out->bd_name));

        JsonArray bi = bd["bi"];   // ideal remaining per day
        JsonArray ba = bd["ba"];   // actual remaining per day (-1 = future)
        uint8_t n = 0;
        uint8_t mx = 0;
        for (JsonVariant v : bi) {
            if (n >= BD_MAX_DAYS) break;
            int iv = v | 0;
            if (iv < 0) iv = 0;
            out->bd_ideal[n] = (uint8_t)iv;
            if (iv > mx) mx = (uint8_t)iv;
            int av = n < ba.size() ? (ba[n] | -1) : -1;
            out->bd_actual[n] = (int16_t)av;
            if (av > mx) mx = (uint8_t)av;
            n++;
        }
        out->bd_days = n;
        out->bd_max  = mx;
    } else {
        out->has_burndown = false;
        out->bd_todo = out->bd_doing = out->bd_done = out->bd_total = 0;
        out->bd_name[0] = '\0';
        out->bd_days = 0;
        out->bd_max  = 0;
    }

    out->valid = true;
    return true;
}

// Compare only os campos bd_* de duas fotos de UsageData. Usado pelo
// arbiter WiFi/BLE em loop() pra decidir se um fetch WiFi fresco mudou
// alguma coisa que valha redraw. bd_source_wifi ENTRA na comparação: sem
// isso o badge nunca flipa de BLE→WiFi quando os números coincidem (o
// caso comum, já que a Vercel entrega o mesmo shape do daemon).
static bool bd_snapshot_equal(const UsageData& a, const UsageData& b) {
    return a.bd_todo == b.bd_todo && a.bd_doing == b.bd_doing &&
           a.bd_done == b.bd_done && a.bd_total == b.bd_total &&
           a.bd_days == b.bd_days && a.bd_max == b.bd_max &&
           a.bd_source_wifi == b.bd_source_wifi &&
           strncmp(a.bd_name, b.bd_name, sizeof(a.bd_name)) == 0 &&
           memcmp(a.bd_ideal,  b.bd_ideal,  sizeof(a.bd_ideal))  == 0 &&
           memcmp(a.bd_actual, b.bd_actual, sizeof(a.bd_actual)) == 0;
}

// ---- Serial command buffer ----
#define CMD_BUF_SIZE 64
static char cmd_buf[CMD_BUF_SIZE];
static int cmd_pos = 0;

static void send_screenshot() {
#ifndef BOARD_HAS_PSRAM
    // A full RGB565 framebuffer doesn't fit in internal SRAM on PSRAM-free
    // boards (e.g. 480×480×2 = 460 KB). Capture is unsupported there.
    Serial.println("SCREENSHOT_UNSUPPORTED");
    return;
#else
    const uint32_t w = board_caps().width;
    const uint32_t h = board_caps().height;
    const uint32_t row_bytes = w * 2;
    const uint32_t buf_size = row_bytes * h;
    uint8_t* sbuf = (uint8_t*)heap_caps_malloc(buf_size, MALLOC_CAP_SPIRAM);
    if (!sbuf) {
        Serial.println("SCREENSHOT_ERR");
        return;
    }

    lv_draw_buf_t draw_buf;
    lv_draw_buf_init(&draw_buf, w, h, LV_COLOR_FORMAT_RGB565, row_bytes, sbuf, buf_size);

    lv_result_t res = lv_snapshot_take_to_draw_buf(lv_screen_active(), LV_COLOR_FORMAT_RGB565, &draw_buf);
    if (res != LV_RESULT_OK) {
        heap_caps_free(sbuf);
        Serial.println("SCREENSHOT_ERR");
        return;
    }

    Serial.printf("SCREENSHOT_START %lu %lu %lu\n",
        (unsigned long)w, (unsigned long)h, (unsigned long)buf_size);
    Serial.flush();
    Serial.write(sbuf, buf_size);
    Serial.flush();
    Serial.println();
    Serial.println("SCREENSHOT_END");
    heap_caps_free(sbuf);
#endif
}

static const char* reset_reason_str(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_POWERON:   return "POWERON (power-on / cabo plugado)";
        case ESP_RST_EXT:       return "EXT (reset externo/botão)";
        case ESP_RST_SW:        return "SW (esp_restart / esptool)";
        case ESP_RST_PANIC:     return "PANIC (crash/exceção)";
        case ESP_RST_INT_WDT:   return "INT_WDT (interrupt watchdog)";
        case ESP_RST_TASK_WDT:  return "TASK_WDT (nosso watchdog do loop travado)";
        case ESP_RST_WDT:       return "WDT (outro watchdog)";
        case ESP_RST_BROWNOUT:  return "BROWNOUT (queda de tensão)";
        case ESP_RST_SDIO:      return "SDIO";
        case ESP_RST_USB:       return "USB (reset via porta USB nativa, ex: flash/esptool)";
        case ESP_RST_JTAG:      return "JTAG";
        case ESP_RST_EFUSE:     return "EFUSE (erro de efuse)";
        case ESP_RST_PWR_GLITCH: return "PWR_GLITCH (glitch de energia)";
        case ESP_RST_CPU_LOCKUP: return "CPU_LOCKUP (dupla exceção)";
        default:                return "outro/desconhecido";
    }
}

// Última etapa do loop() alcançada, em RTC_NOINIT: sobrevive ao reset do TWDT e
// diz ONDE o loop travou (0 = nunca rodou). Custo: uma escrita de inteiro.
static RTC_NOINIT_ATTR uint32_t loop_stage_magic;
static RTC_NOINIT_ATTR uint32_t loop_stage_val;
// Cópia (RAM normal) da etapa do boot ANTERIOR, tirada no início do setup(): o
// loop() sobrescreve loop_stage_val na primeira volta, e o comando "status" roda
// dentro do próprio loop, então lê-lo ao vivo mostraria sempre o boot atual.
static uint32_t prev_loop_stage = 0xFFFFFFFFu;
#define LSTAGE(n) (loop_stage_val = (n))
static const char* const LSTAGE_NAMES[] = {"-", "idle_tick", "sleep_tick", "lv_timer_handler",
    "ui_tick_anim", "ble_tick", "wifi_portal_tick", "sprint_net_tick", "power_hal_tick",
    "imu_tick", "sound/splash tick", "display_hal_tick", "botoes/ble/telemetria", "ble_has_data/parse",
    "ui_update", "delay"};

// Serial "status": motivo do último reset + uptime, pra distinguir um wake
// normal do light-sleep de uma recuperação real do watchdog sem precisar
// reflashar (o que apagaria o registrador de reset antes de lermos).
static void print_status(void) {
    Serial.printf("reset reason: %s\n", reset_reason_str(esp_reset_reason()));
    if (prev_loop_stage != 0xFFFFFFFFu) {
        Serial.printf("loop: ultima etapa do boot anterior = %s\n",
            prev_loop_stage < (sizeof(LSTAGE_NAMES) / sizeof(LSTAGE_NAMES[0])) ? LSTAGE_NAMES[prev_loop_stage] : "?");
    }
    Serial.printf("uptime_ms: %lu\n", (unsigned long)millis());
    Serial.printf("free heap: %u bytes\n", (unsigned)esp_get_free_heap_size());
    // Pool interno do LVGL: com LV_ASSERT_MALLOC o esgotamento vira while(1) e o
    // watchdog reinicia. Se used_pct ficar perto de 100 depois de passar pelas
    // telas (ex.: confete), é hora de aumentar LV_MEM_SIZE.
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    Serial.printf("lvgl pool: %u%% usado (livre %u de %u bytes, maior bloco %u, frag %u%%)\n",
                  (unsigned)mon.used_pct, (unsigned)mon.free_size, (unsigned)mon.total_size,
                  (unsigned)mon.free_biggest_size, (unsigned)mon.frag_pct);
}

static void check_serial_cmd() {
    while (Serial.available()) {
        char c = Serial.read();
        if (c == '\n' || c == '\r') {
            cmd_buf[cmd_pos] = '\0';
            if (strcmp(cmd_buf, "screenshot") == 0) send_screenshot();
            else if (strcmp(cmd_buf, "buzz") == 0)  sound_hal_play_reset();
            else if (strcmp(cmd_buf, "wifi") == 0)  sprint_net_debug_status();
            else if (strcmp(cmd_buf, "ble") == 0)   ble_debug_status();
            else if (strcmp(cmd_buf, "portal") == 0) wifi_portal_start(true);
            else if (strcmp(cmd_buf, "status") == 0) print_status();
#ifdef DIAG_SLEEP
            else if (strcmp(cmd_buf, "touchdbg") == 0) {
                print_status();
                idle_debug_print();
                sleep_diag_print();
                power_hal_debug();
                touch_hal_debug();
            }
#endif
            cmd_pos = 0;
        } else if (cmd_pos < CMD_BUF_SIZE - 1) {
            cmd_buf[cmd_pos++] = c;
        }
    }
}

// Each board provides this. Must bring up the shared I2C bus (Wire.begin
// with the board's SDA/SCL pins) and any board-private hardware that has
// to settle before display/touch (e.g. an IO expander gating the LCD
// reset line). Called exactly once at the start of setup().
extern "C" void board_init(void);

// Catches a fully wedged loop() — e.g. a blocking I2C or BLE call that never
// returns inside the sleep/wake path — and reboots with a backtrace instead
// of requiring a manual power cycle. Fed once per loop() iteration and once
// per sleep_cycle() iteration (sleep.cpp), so legitimate long light-sleep
// stretches never trip it; only a single iteration/call hanging past
// timeout_ms does.
static void watchdog_init(void) {
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms = 12000,
        .idle_core_mask = 0,
        .trigger_panic = true,
    };
    if (esp_task_wdt_init(&wdt_cfg) == ESP_ERR_INVALID_STATE) {
        esp_task_wdt_reconfigure(&wdt_cfg);  // arduino-esp32 already init'd it for idle tasks
    }
    esp_task_wdt_add(NULL);  // subscribe the loop task
}

void setup() {
    // RTC_NOINIT só é confiável quando não foi power-on (aí tem lixo).
    if (loop_stage_magic == 0x4C535447u && esp_reset_reason() != ESP_RST_POWERON)
        prev_loop_stage = loop_stage_val;
    loop_stage_magic = 0;
    Serial.begin(115200);
    delay(300);
    Serial.println("{\"ready\":true}");

    watchdog_init();

    board_init();

    display_hal_init();
    display_hal_begin();
    idle_init();        // takes over panel brightness and starts the idle timer
    last_pct_change_ms = millis();  // avoid looking "stale" before the first payload
    brightness_init();  // load the user's saved brightness level and apply via idle

    power_hal_init();
    imu_hal_init();
    sound_hal_init();
    touch_hal_init();

    // ---- LVGL ----
    const int W = board_caps().width;
    const int H = board_caps().height;

    lv_init();
    lv_tick_set_cb(my_tick);

    buf1 = (uint16_t*)heap_caps_malloc(W * BUF_LINES * 2, LV_BUF_CAPS);
    buf2 = (uint16_t*)heap_caps_malloc(W * BUF_LINES * 2, LV_BUF_CAPS);

    lv_display_t* disp = lv_display_create(W, H);
    lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(disp, my_flush_cb);
    lv_display_set_buffers(disp, buf1, buf2, W * BUF_LINES * 2,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_add_event_cb(disp, rounder_cb, LV_EVENT_INVALIDATE_AREA, NULL);

    lv_indev_t* indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, my_touch_cb);

    ble_init();
    sprint_net_init();
    input_hal_init();

    ui_init();
    ui_update_ble_status(ble_get_state(), ble_get_device_name(), ble_get_mac_address());
    ui_update_battery(power_hal_battery_pct(), power_hal_is_charging());
    ui_show_screen(SCREEN_SPLASH);

    Serial.printf("Dashboard ready (%s, %dx%d), waiting for data on BLE...\n",
        board_caps().name, W, H);
}

static ble_state_t last_ble_state = BLE_STATE_INIT;

// Map the IMU rotation quadrant to a screen. Runs every loop after imu_hal_tick().
// Quadrant → screen: 0 portrait=Usage, 1 landscape-right=Media,
//                    2 upside-down=Pace, 3 landscape-left=Burndown.
// Ignored while on SCREEN_SPLASH so the boot animation survives a tilted desk.
static void imu_screen_tick(void) {
    if (ui_get_current_screen() == SCREEN_SPLASH) return;
    static uint8_t last_q = 255;
    uint8_t q = imu_hal_rotation_quadrant();
    if (q == last_q || q > 3) return;
    last_q = q;
    static const screen_t qmap[4] = {
        SCREEN_USAGE, SCREEN_MEDIA, SCREEN_PACE, SCREEN_BURNDOWN
    };
    ui_show_screen(qmap[q]);
}

// Hold-to-pair gesture: hold the PWR button ~3s, then RELEASE → clear all BLE
// bonds and re-advertise. Clearing on *release* (not while held) is deliberate:
// holding to power the device OFF (AXP hardware shutdown at 8s) must not wipe
// the bond — a power-off hold never releases before shutdown. To stop a
// "chicken-out" release just before 8s from pairing, the gesture disarms at 6s.
//
//   ~1.5s long-press edge → PENDING
//   3.0s (+1500)          → ARMED   (release from here clears bonds)
//   6.0s (+4500)          → DISARMED (no clear; AXP powers off at 8s)
#define PAIR_ARM_AFTER_LONG_MS    1500   // 3.0s total
#define PAIR_DISARM_AFTER_LONG_MS 4500   // 6.0s total

// WiFi-reset gesture: hold both side buttons this long → forget creds + portal.
#define WIFI_RESET_HOLD_MS 5000
#define WIFI_RESET_ARM_MS  1200   // só mostra a contagem depois disso (evita flash acidental)

// Auto WiFi-setup: sem WiFi conectado E sem BLE por este tempo → sobe o portal.
#define WIFI_AUTO_PORTAL_MS 30000
enum pair_state_t { PAIR_IDLE, PAIR_PENDING, PAIR_ARMED };
static pair_state_t pair_state        = PAIR_IDLE;
static uint32_t     pair_long_seen_ms = 0;

static void pair_tick(void) {
    if (pair_state == PAIR_IDLE && power_hal_pwr_long_pressed()) {
        pair_state = PAIR_PENDING;
        pair_long_seen_ms = millis();
        (void)power_hal_pwr_released();  // drain any stale release edge
        Serial.println("PWR long-press: hold to ~3s then release to pair");
        return;
    }
    if (pair_state == PAIR_IDLE) return;

    if (power_hal_pwr_released()) {
        if (pair_state == PAIR_ARMED) {
            Serial.println("Pair: released in window — clearing bonds, advertising");
            ble_clear_bonds();
        } else {
            Serial.println("Pair: released too early — cancelled");
        }
        pair_state = PAIR_IDLE;
        return;
    }

    uint32_t held = millis() - pair_long_seen_ms;
    if (pair_state == PAIR_PENDING && held >= PAIR_ARM_AFTER_LONG_MS) {
        pair_state = PAIR_ARMED;
        Serial.println("Pair: armed — release to pair");
    } else if (pair_state == PAIR_ARMED && held >= PAIR_DISARM_AFTER_LONG_MS) {
        pair_state = PAIR_IDLE;  // power-off territory; don't pair
        Serial.println("Pair: disarmed (holding toward power-off)");
    }
}

void loop() {
    esp_task_wdt_reset();
    loop_stage_magic = 0x4C535447u;
    // Recomputed every loop() (not just on fresh BLE data) so the stale side
    // of the ramp keeps sliding even while disconnected or between polls.
    if (usage.valid) idle_set_timeout_ms(compute_idle_timeout_ms(millis()));
#ifdef DIAG_SLEEP
    sleep_diag_poll();
#endif
    LSTAGE(1); idle_tick();
    LSTAGE(2); sleep_tick();   // se o painel apagou, bloqueia em light-sleep até um wake
    LSTAGE(3); lv_timer_handler();
    LSTAGE(4); ui_tick_anim();
    LSTAGE(5); ble_tick();
    LSTAGE(6); wifi_portal_tick();
    // No WiFi fetch while the setup AP is up — the portal owns the radio and we
    // want the memory headroom free (no concurrent TLS handshake).
    LSTAGE(7); if (!wifi_portal_active()) sprint_net_tick();
    LSTAGE(8); power_hal_tick();
    LSTAGE(9); imu_hal_tick();
    // Enquanto o portal de setup está no ar, congela a troca de tela por
    // orientação — senão o QR (que só vive na tela Sprint) sairia de vista.
    if (!wifi_portal_active()) imu_screen_tick();
    LSTAGE(10); sound_hal_tick();
    splash_tick();
    // Rotation transition (blank + ramp) would fight the idle fade — skip
    // ticks while the panel is dark. A rotation that happens during sleep
    // is detected by the next tick after wake and ramped in then.
    LSTAGE(11); if (!idle_is_asleep()) display_hal_tick();
    LSTAGE(12);

    // ---- Physical buttons ----
    //   PRIMARY   → HID Space  (Claude Code voice-mode PTT)
    //   SECONDARY → HID Shift+Tab  (mode toggle; only if the board has one)
    //   PWR       → on splash: cycle animations; on usage: cycle brightness;
    //               hold ~3s + release: pairing mode
    // First press from sleep is consumed as a wake-only event by
    // idle_consume_wake_press(); the normal action fires from the second
    // press. Activity bookkeeping happens inside idle_consume_wake_press
    // so no separate idle_note_activity() call is needed here.
    {
        // ---- Reset de WiFi: segurar os 2 botões laterais ~5s ----
        // Gesto deliberado (o PWR-hold já é o reset de BLE). Enquanto ativo,
        // suprime o Space/Shift+Tab dos botões individuais e mostra a contagem;
        // ao completar, apaga as creds do NVS e sobe o portal de setup.
        static uint32_t combo_since = 0;
        static bool combo_done = false;   // gesto já completou: espera soltar os botões
        static bool primary_was = false, primary_wake_swallowed = false;
        static bool secondary_was = false, secondary_wake_swallowed = false;
        bool combo = board_caps().button_count >= 2 &&
                     input_hal_is_held(INPUT_BTN_PRIMARY) &&
                     input_hal_is_held(INPUT_BTN_SECONDARY);
        if (combo) {
            if (combo_since == 0) { combo_since = millis(); ble_keyboard_release(); }
            // Mantém o "estado anterior" em dia durante o gesto: senão, ao soltar
            // um botão antes do outro, o que sobra gera uma borda de "pressionado"
            // falsa e vaza Space / Shift+Tab pro host.
            primary_was = true;
            secondary_was = true;
            uint32_t held = millis() - combo_since;
            if (combo_done) {
                // já resetou o WiFi neste gesto; não repete enquanto segurar
            } else if (held >= WIFI_RESET_ARM_MS) {
                int rem = (int)((WIFI_RESET_HOLD_MS + 999 - held) / 1000);
                ui_wifi_reset_countdown(rem > 0 ? rem : 0);
            }
            if (!combo_done && held >= WIFI_RESET_HOLD_MS) {
                ui_wifi_reset_countdown(-1);
                Serial.println("WiFi reset gesture: forget creds + portal");
                sprint_net_forget();
                wifi_portal_start(true);
                combo_done = true;
            }
        } else {
        if (combo_since != 0) { combo_since = 0; ui_wifi_reset_countdown(-1); }
        combo_done = false;

        bool primary_now = input_hal_is_held(INPUT_BTN_PRIMARY);
        if (primary_now != primary_was) {
            if (primary_now) {
                if (idle_consume_wake_press()) primary_wake_swallowed = true;
                else                            ble_keyboard_press(0x2C, 0);  // HID Space, no mods
            } else {
                if (primary_wake_swallowed) primary_wake_swallowed = false;
                else                        ble_keyboard_release();
            }
            primary_was = primary_now;
        }

        if (board_caps().button_count >= 2) {
            bool secondary_now = input_hal_is_held(INPUT_BTN_SECONDARY);
            if (secondary_now != secondary_was) {
                if (secondary_now) {
                    if (idle_consume_wake_press()) secondary_wake_swallowed = true;
                    else                            ble_keyboard_press(0x2B, 0x02);  // HID Tab + LEFT_SHIFT
                } else {
                    if (secondary_wake_swallowed) secondary_wake_swallowed = false;
                    else                          ble_keyboard_release();
                }
                secondary_was = secondary_now;
            }
        }
        }  // fim do else (combo inativo)

        if (power_hal_pwr_pressed()) {
            if (!idle_consume_wake_press()) {
                // On splash: cycle animations. On the usage view: cycle
                // screen brightness (single non-splash view, no more screens).
                if (ui_get_current_screen() == SCREEN_SPLASH) splash_next();
                else                                          brightness_cycle();
            }
        }

        pair_tick();
    }

    ble_state_t bs = ble_get_state();
    if (bs != last_ble_state) {
        last_ble_state = bs;
        ui_update_ble_status(bs, ble_get_device_name(), ble_get_mac_address());
    }

    // Auto WiFi-setup: sem WiFi conectado E sem BLE por ~30s → sobe o portal
    // sozinho (onboarding). Cai quando WiFi ou BLE aparece — mas só se o portal
    // foi automático; o manual (gesto dos 2 botões) fica até o reboot pós-save.
    // BLE é sempre prioridade: só dispara sozinho num dispositivo que nunca
    // parou (sem bond salvo) — um dropout temporário de um dispositivo já
    // pareado antes (ex: o host perdeu a retenção do link) não deve sequestrar
    // a tela pro setup de WiFi; ele só precisa esperar o BLE reconectar.
    static uint32_t both_down_since = 0;
    bool data_link = sprint_net_wifi_up() || (ble_get_state() == BLE_STATE_CONNECTED);
    if (data_link) {
        both_down_since = 0;
        if (wifi_portal_active() && !wifi_portal_is_manual()) wifi_portal_stop();
    } else if (!wifi_portal_active() && ble_get_state() == BLE_STATE_INIT
               && !ble_has_bonds()) {
        // Só dispara o portal se o BLE nem inicializou. Se está anunciando,
        // espera — o host pode só estar demorando pra conectar/re-bond.
        // ATENÇÃO: ble_init() anuncia logo no boot, então BLE_STATE_INIT quase
        // nunca é visto aqui e este auto-onboarding está na prática desligado
        // (decisão do commit b020400: BLE tem prioridade). O portal abre pelo
        // gesto dos 2 botões ou pelo comando serial "portal". (ble_has_bonds()
        // por último: é caro e esta condição é avaliada a cada loop.)
        if (both_down_since == 0) both_down_since = millis();
        else if (millis() - both_down_since >= WIFI_AUTO_PORTAL_MS) wifi_portal_start(false);
    }

    // WiFi-setup QR overlay follows the SoftAP portal state (no-op without WiFi).
    static bool last_portal = false;
    bool portal_now = wifi_portal_active();
    if (portal_now != last_portal) {
        last_portal = portal_now;
        ui_set_wifi_setup(portal_now);
        // Ao subir o portal, pula pra tela Sprint pra o QR já ficar visível
        // (com o imu_screen_tick congelado acima, ele fica lá até o portal cair).
        if (portal_now) ui_show_screen(SCREEN_BURNDOWN);
    }

    static int  last_pct      = -2;
    static bool last_charging = false;
    static screen_t last_telem_screen = SCREEN_COUNT;
    static uint32_t last_telem_ms = 0;
    int  pct      = power_hal_battery_pct();
    bool charging = power_hal_is_charging();
    bool bat_changed = (pct != last_pct || charging != last_charging);
    if (bat_changed) {
        last_pct = pct;
        last_charging = charging;
        ui_update_battery(pct, charging);
        ble_set_battery_level(pct);
    }
    // Send telemetry on battery change or screen switch (throttled to 10s
    // so IMU rotation doesn't flood BLE — battery changes at 2s anyway).
    screen_t cur_screen = ui_get_current_screen();
    uint32_t now_ms = millis();
    bool screen_changed = (cur_screen != last_telem_screen);
    if ((bat_changed || screen_changed) &&
        (now_ms - last_telem_ms >= 10000 || screen_changed)) {
        ble_send_telemetry(pct, (int)cur_screen, charging);
        last_telem_screen = cur_screen;
        last_telem_ms = now_ms;
    }

    check_serial_cmd();
    LSTAGE(13);

    {
        const uint8_t* art;
        int aw, ah;
        if (ble_take_album_art(&art, &aw, &ah)) ui_set_album_art(art, aw, ah);
    }

    if (ble_has_data()) {
        if (parse_json(ble_get_data(), &usage)) {
            // Feeds the adaptive idle timeout's stale side (see idle_cfg.h);
            // epsilon avoids float jitter from re-parsing the same value.
            if (last_seen_session_pct < 0.0f ||
                fabsf(usage.session_pct - last_seen_session_pct) > 0.05f) {
                last_seen_session_pct = usage.session_pct;
                last_pct_change_ms = millis();
            }
            // Arma o wake por deadline: se o device dormir (BLE off) antes do
            // reset da sessão, sleep_cycle() acorda na hora e toca o chime.
            // Só vale a pena se havia algo a "zerar" (>=5%).
            sleep_set_reset_deadline(
                usage.chime && usage.session_pct >= 5.0f && usage.session_reset_mins >= 0,
                millis() + (uint32_t)usage.session_reset_mins * 60000UL + 20000UL);
            int g_before = usage_rate_group();
            bool session_reset = usage_rate_sample(usage.session_pct);
            int g_after = usage_rate_group();
            // 5-hour session limit refilled → chime so the user knows they can
            // use Claude again (no-op on boards without a buzzer). Gated on the
            // daemon's opt-in `chime` config; the `buzz` serial cmd ignores it.
            if (session_reset && usage.chime && !sleep_take_reset_chimed()) {
                Serial.println("session reset detected — chime");
                sound_hal_play_reset();
            }
            // Alerta de ritmo: "nesse ritmo bate o limite antes do reset".
            if (session_reset) limit_alert_reset(&limit_alert_state);
            {
                LimitAlertInput li = {usage.session_pct, usage_rate_per_hour(),
                                      usage.session_reset_mins, usage.data_age_s};
                bool just_fired = false;
                usage.limit_alert_mins = limit_alert_eval(li, &limit_alert_state, &just_fired);
                if (just_fired) {
                    Serial.printf("limit alert: limite em ~%d min (s=%.1f%%, %.1f%%/h)\n",
                                  usage.limit_alert_mins, usage.session_pct, li.rate_per_hour);
                    if (usage.chime) sound_hal_play_warn();
                }
            }
            if (g_after != g_before) {
                Serial.printf("usage rate: group %d -> %d (s=%.2f%%)\n",
                    g_before, g_after, usage.session_pct);
                if (splash_is_active()) splash_pick_for_current_rate();
            }
            // Sampled just above, so the Pace screen projects off the freshest
            // window. -1 until the rate window warms up (~4 min).
            ui_set_usage_rate(usage_rate_per_hour());
            // WiFi Sprint wins when fresh; otherwise the BLE bd already in
            // `usage` stays (fallback). No-op stub on non-WiFi boards.
            sprint_net_get(&usage);
            LSTAGE(14); ui_update(&usage);
            // Send telemetry on every data receipt so the daemon always has a
            // fresh battery+screen snapshot to pair with this payload in the log.
            ble_send_telemetry(pct, (int)cur_screen, charging, &usage);
            last_telem_ms = now_ms;
        } else {
            ble_send_nack();
        }
    } else {
        // No new BLE payload this tick — a WiFi Sprint fetch (every 5 min,
        // sprint_net_tick above) can still land between BLE polls (~60s
        // cadence from the daemon). Re-render only if the WiFi bd actually
        // differs from what's already on screen, so this stays a no-op on
        // non-WiFi boards and on every loop iteration where nothing changed.
        UsageData wifi_probe = usage;
        if (sprint_net_get(&wifi_probe) && !bd_snapshot_equal(wifi_probe, usage)) {
            usage = wifi_probe;
            LSTAGE(14); ui_update(&usage);
        }
    }

    LSTAGE(15); delay(5);
}
