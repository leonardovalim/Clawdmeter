#pragma once
#include <stdint.h>

enum ble_state_t {
    BLE_STATE_INIT,
    BLE_STATE_ADVERTISING,
    BLE_STATE_CONNECTED,
    BLE_STATE_DISCONNECTED,
};

void ble_init(void);
void ble_tick(void);
ble_state_t ble_get_state(void);
const char* ble_get_device_name(void);
const char* ble_get_mac_address(void);
void ble_clear_bonds(void);
bool ble_has_bonds(void);
// Dumps link/bond/encryption state to serial (the `ble` serial command). The
// answer to "daemon says connected but no data arrives" lives here: a link with
// enc=0 has every RX write dropped.
void ble_debug_status(void);

// Light-sleep hooks. prepare() tears the whole NimBLE stack down so the BT
// controller can power-gate during light sleep; wake() re-runs ble_init().
// Bonds live in NVS and survive deinit — the host reconnects without
// re-pairing, and the daemon's dropout-reconnect machinery does the rest.
void ble_sleep_prepare(void);
void ble_sleep_wake(void);
bool ble_has_data(void);
const char* ble_get_data(void);
// Album art: true when the art state changed since the last call. *buf == nullptr
// means "cleared" (no art for the current track). Always false on PSRAM-less boards.
bool ble_take_album_art(const uint8_t** buf, int* w, int* h);
struct UsageData;
void ble_send_telemetry(int battery_pct, int screen_id, bool charging,
                        const struct UsageData* ud = nullptr);
// Pushes the real battery % into the standard BLE Battery Service (0x2A19)
// so the OS's own Bluetooth device list shows it (not just our custom data
// channel above). pct < 0 (no battery on this board) is a no-op. Safe to
// call before ble_init() completes bonding — it just sets/notifies the GATT
// value, independent of the custom data-service connection state.
void ble_set_battery_level(int pct);
void ble_send_nack(void);
void ble_request_refresh(void);

// Transport commands pushed to the host over REQ_CHAR (same channel as the
// 0x01 refresh request). The daemon applies them to the active media session.
#define MEDIA_CMD_PLAYPAUSE 0x10
#define MEDIA_CMD_NEXT      0x11
#define MEDIA_CMD_PREV      0x12
void ble_send_media_cmd(uint8_t cmd);

// BLE HID keyboard
void ble_keyboard_press(uint8_t key, uint8_t modifier);
void ble_keyboard_release(void);

// BLE HID consumer control (media keys) — one-shot tap, no press/release pair
// needed since these are triggered by discrete touch gestures, not held buttons.
void ble_media_play_pause(void);
void ble_media_next_track(void);
void ble_media_prev_track(void);

#ifdef DIAG_SLEEP
void ble_send_diag(const char* json);
#endif
