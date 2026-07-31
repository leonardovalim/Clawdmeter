#pragma once
#include <stdint.h>

// Optional accelerometer-driven orientation tracker. Returns 0..3 (quarter
// turns CW from default mounting). Boards without an IMU — or boards with
// rotation intentionally disabled, like AMOLED-1.8 fixed at 0° — return 0
// from imu_hal_rotation_quadrant() and no-op on init/tick.

void    imu_hal_init(void);
void    imu_hal_tick(void);
uint8_t imu_hal_rotation_quadrant(void);

// Edge-triggered motion detector for the light-sleep 1s poll: returns true
// once when acceleration moved more than the board's threshold since the last
// call. Boards without a meaningful IMU (or where motion-wake is undesirable)
// return false always.
bool imu_hal_motion_detected(void);
