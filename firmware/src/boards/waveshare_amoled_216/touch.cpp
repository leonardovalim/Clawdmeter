#include "../../hal/touch_hal.h"
#include "../../hal/imu_hal.h"
#include "board.h"
#include <Arduino.h>
#include <Wire.h>
#include <TouchDrvCSTXXX.hpp>

static TouchDrvCST92xx touch;

static volatile bool     touch_data_ready = false;
static volatile bool     touch_pressed = false;
static volatile uint16_t touch_x = 0;
static volatile uint16_t touch_y = 0;

#ifdef DIAG_SLEEP
#include <soc/gpio_struct.h>
static volatile uint32_t isr_count = 0;
#endif

static void IRAM_ATTR touch_isr(void) {
    touch_data_ready = true;
#ifdef DIAG_SLEEP
    isr_count = isr_count + 1;
#endif
}

void touch_hal_init(void) {
    touch.setPins(TP_RST, TP_INT);
    if (!touch.begin(Wire, CST9220_ADDR, IIC_SDA, IIC_SCL)) {
        Serial.println("Touch init failed");
        return;
    }
    touch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
    touch.setSwapXY(true);
    touch.setMirrorXY(true, false);
    pinMode(TP_INT, INPUT_PULLUP);
    attachInterrupt(TP_INT, touch_isr, FALLING);
    Serial.println("Touch init OK");
}

// The CO5300 can't rotate in hardware, so display.cpp rotates every strip on
// the CPU at flush time (see rotate_strip). LVGL therefore keeps drawing in an
// unrotated coordinate space while the panel — and the touch controller bonded
// to it — report physical coordinates. Undo the display's rotation here so a
// finger on a widget lands on that widget in LVGL space.
//
// rotate_strip maps LVGL (x,y) -> panel:
//   r=1 (90° CW)  (x,y) -> (S-1-y, x)
//   r=2 (180°)    (x,y) -> (S-1-x, S-1-y)
//   r=3 (270° CW) (x,y) -> (y, S-1-x)
// What follows is the exact inverse of each.
static void unrotate_touch(uint16_t* x, uint16_t* y) {
    const uint16_t S = LCD_WIDTH;   // panel is square, so one side suffices
    const uint16_t px = *x, py = *y;
    switch (imu_hal_rotation_quadrant()) {
    case 1: *x = py;            *y = S - 1 - px;   break;
    case 2: *x = S - 1 - px;    *y = S - 1 - py;   break;
    case 3: *x = S - 1 - py;    *y = px;           break;
    default: break;                                 // r=0: identity
    }
}

// O CST9220 segura o INT em LOW até o dado ser lido. Com o ISR só em FALLING,
// um INT que já está baixo nunca gera outra borda: se uma leitura I2C falhar
// uma vez (getPoint devolve 0 em silêncio), o toque morreria pra sempre. Por
// isso lê também quando o INT está em LOW, e recupera o barramento depois de
// falhas seguidas.
#define TOUCH_I2C_RECOVER_AFTER   3       // leituras seguidas sem dado com INT em LOW
#define TOUCH_I2C_RECOVER_MIN_MS  10000   // intervalo mínimo entre recuperações
#define TOUCH_LOW_RETRY_PAUSE_MS  1000    // pausa nas leituras por INT em LOW após falhar
static uint8_t  touch_fail_count = 0;
static uint32_t touch_last_recover_ms = 0;
static uint32_t touch_next_low_poll_ms = 0;   // só limita as leituras puxadas pelo INT em LOW

static void touch_i2c_recover(void) {
    Serial.println("touch: INT preso em LOW com I2C sem resposta — recuperando barramento");
    Wire.end();
    Wire.begin(IIC_SDA, IIC_SCL);
}

void touch_hal_read(uint16_t* x, uint16_t* y, bool* pressed) {
    const uint32_t now = millis();
    const bool int_low = (digitalRead(TP_INT) == LOW);
    // Leitura por INT em LOW (sem borda do ISR) respeita a pausa: um controlador
    // que fica em LOW sem dado não pode virar I2C a cada leitura do LVGL.
    const bool poll_low = int_low && (int32_t)(now - touch_next_low_poll_ms) >= 0;
    if (touch_data_ready || poll_low) {
        touch_data_ready = false;   // zera ANTES de ler: borda durante o getPoint não se perde
        int16_t tx[5], ty[5];
        uint8_t n = touch.getPoint(tx, ty, touch.getSupportTouchPoint());
        if (n == 0 && int_low) {
            if (++touch_fail_count >= TOUCH_I2C_RECOVER_AFTER) {
                touch_fail_count = 0;
                touch_next_low_poll_ms = now + TOUCH_LOW_RETRY_PAUSE_MS;
                // Wire.end/begin só reinicia o periférico do ESP: não reseta o
                // CST9220 nem libera um escravo segurando SDA. Por isso é raro
                // (≥ 10 s entre tentativas) e não substitui o diagnóstico.
                if (now - touch_last_recover_ms >= TOUCH_I2C_RECOVER_MIN_MS) {
                    touch_last_recover_ms = now;
                    touch_i2c_recover();
                }
            }
        } else {
            touch_fail_count = 0;
        }
        if (n > 0) {
            touch_pressed = true;
            // The CST9220's reported frame (even after setSwapXY/setMirrorXY) is
            // rotated 90° from the panel. This never mattered while every screen
            // only did whole-screen taps, but position-based touch (media tap
            // zones) needs the true panel frame. Correction verified by a 4-corner
            // tap calibration: panel TL/TR/BR/BL came back as controller
            // (452,28)/(444,465)/(50,462)/(30,45) → x=ry, y=S-1-rx. unrotate_touch
            // then applies the IMU quadrant on top of this corrected base.
            uint16_t rx = (uint16_t)tx[0];
            uint16_t ry = (uint16_t)ty[0];
            touch_x = ry;
            touch_y = (uint16_t)(LCD_WIDTH - 1 - rx);
        } else {
            touch_pressed = false;
        }
    }
    *x = touch_x;
    *y = touch_y;
    *pressed = touch_pressed;
    unrotate_touch(x, y);
}

void touch_hal_flush(void) {
    // Zera a flag ANTES de ler: uma borda que chegue durante o getPoint fica
    // registrada em vez de ser apagada com o INT em LOW.
    touch_data_ready = false;
    touch_pressed = false;
    touch_fail_count = 0;
    int16_t tx[5], ty[5];
    touch.getPoint(tx, ty, touch.getSupportTouchPoint());
}

#ifdef DIAG_SLEEP
static void probe_i2c(const char* name, uint8_t addr) {
    uint32_t t0 = micros();
    Wire.beginTransmission(addr);
    uint8_t rc = Wire.endTransmission();
    Serial.printf("  i2c %-6s @0x%02X rc=%u (%lu us)\n", name, addr, rc,
                  (unsigned long)(micros() - t0));
}

void touch_hal_debug(void) {
    uint32_t v = GPIO.pin[TP_INT].val;
    Serial.printf("touch: INT lvl=%d isr_count=%lu data_ready=%d pressed=%d\n",
                  digitalRead(TP_INT), (unsigned long)isr_count,
                  (int)touch_data_ready, (int)touch_pressed);
    // int_type = bits 7..9 (0 off,1 rise,2 fall,3 any,4 low,5 high),
    // wakeup_enable = bit 10, int_ena = bits 13..17
    Serial.printf("touch: GPIO%d pin.val=0x%08lX int_type=%lu wakeup_en=%lu int_ena=0x%lX\n",
                  TP_INT, (unsigned long)v, (unsigned long)((v >> 7) & 7),
                  (unsigned long)((v >> 10) & 1), (unsigned long)((v >> 13) & 0x1F));
    probe_i2c("AXP", AXP2101_ADDR);
    probe_i2c("CST", CST9220_ADDR);
    probe_i2c("IMU", 0x6B);
    // Leitura real: se isso "revive" o toque, o problema é INT preso/ISR.
    int16_t tx[5], ty[5];
    uint32_t t0 = micros();
    uint8_t n = touch.getPoint(tx, ty, touch.getSupportTouchPoint());
    Serial.printf("touch: getPoint n=%u (%lu us) -> INT lvl=%d isr_count=%lu\n", n,
                  (unsigned long)(micros() - t0), digitalRead(TP_INT),
                  (unsigned long)isr_count);
}
#endif
