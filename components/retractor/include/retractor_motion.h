#ifndef RETRACTOR_MOTION_H
#define RETRACTOR_MOTION_H

#include <stdint.h>

/* Штатный монтаж: положительная скорость затягивает кабель, угол растёт. */
float retractor_motor_velocity(float logical_rpm);
int retractor_close_direction(int logical_rpm);

/* Угол внутри одного оборота в сотых градуса - 0..35999. */
typedef struct {
    int32_t angle;
    int32_t turns;
    int32_t speed_raw;
} retractor_encoder_sample_t;

typedef enum {
    RETRACTOR_CLOSING = 0,
    RETRACTOR_CLOSED,
    RETRACTOR_CLOSE_TIMEOUT,
    RETRACTOR_ENCODER_LOST,
    RETRACTOR_WRONG_DIRECTION,
} retractor_close_result_t;

typedef struct {
    int32_t previous_angle;
    int32_t distance;
    int32_t progress;
    int32_t direction;
    uint32_t started_ms;
} retractor_close_motion_t;

/* Проверяет именно пакет положения 55 55, температура не обновляет положение. */
int retractor_decode_encoder(const uint8_t *data, unsigned len,
                             retractor_encoder_sample_t *sample);
retractor_close_result_t retractor_close_begin(retractor_close_motion_t *motion,
    int32_t angle, int32_t stop_angle, int direction, int32_t tolerance, uint32_t now_ms);
retractor_close_result_t retractor_close_update(retractor_close_motion_t *motion,
    int32_t angle, uint32_t encoder_age_ms, uint32_t now_ms,
    uint32_t timeout_ms, uint32_t encoder_timeout_ms, int32_t tolerance);

#endif
