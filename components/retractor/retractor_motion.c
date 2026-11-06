#include "retractor_motion.h"

float retractor_motor_velocity(float logical_rpm)
{
    return -logical_rpm / 60.0f;
}

int retractor_close_direction(int logical_rpm)
{
    return logical_rpm > 0 ? 1 : -1;
}

int retractor_decode_encoder(const uint8_t *data, unsigned len,
                             retractor_encoder_sample_t *sample)
{
    if (len != 8 || data[0] != 0x55 || data[1] != 0x55) return 0;
    uint32_t raw = (uint32_t)data[2] | ((uint32_t)data[3] << 8);
    if (raw >= 32768) return 0;
    // Округление вниз сохраняет диапазон 0..35999, не превращая 359,999 в 360.
    sample->angle = (int32_t)(raw * 36000 / 32768);
    sample->speed_raw = (int16_t)((uint16_t)data[4] | ((uint16_t)data[5] << 8));
    sample->turns = (int16_t)((uint16_t)data[6] | ((uint16_t)data[7] << 8));
    return 1;
}

retractor_close_result_t retractor_close_begin(retractor_close_motion_t *motion,
    int32_t angle, int32_t stop_angle, int direction, int32_t tolerance, uint32_t now_ms)
{
    motion->previous_angle = angle;
    motion->direction = direction;
    motion->progress = 0;
    motion->started_ms = now_ms;
    int32_t distance = (stop_angle - angle) * direction;
    if (distance < 0) distance += 36000;
    motion->distance = distance;
    if (distance <= tolerance || 36000 - distance <= tolerance) return RETRACTOR_CLOSED;
    return RETRACTOR_CLOSING;
}

retractor_close_result_t retractor_close_update(retractor_close_motion_t *motion,
    int32_t angle, uint32_t encoder_age_ms, uint32_t now_ms,
    uint32_t timeout_ms, uint32_t encoder_timeout_ms, int32_t tolerance)
{
    if ((uint32_t)(now_ms - motion->started_ms) >= timeout_ms) return RETRACTOR_CLOSE_TIMEOUT;
    if (encoder_age_ms >= encoder_timeout_ms) return RETRACTOR_ENCODER_LOST;
    int32_t delta = angle - motion->previous_angle;
    if (delta > 18000) delta -= 36000;
    if (delta < -18000) delta += 36000;
    motion->previous_angle = angle;
    motion->progress += delta * motion->direction;
    if (motion->progress >= motion->distance - tolerance) return RETRACTOR_CLOSED;
    // Допуск на дрожание датчика - минимум один градус обратного хода.
    int32_t reverse_limit = tolerance > 100 ? tolerance : 100;
    if (motion->progress < -reverse_limit) return RETRACTOR_WRONG_DIRECTION;
    return RETRACTOR_CLOSING;
}
