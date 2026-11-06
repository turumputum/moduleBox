#include <assert.h>
#include <stdio.h>
#include "retractor_motion.h"

static void test_encoder(void)
{
    retractor_encoder_sample_t s = {0};
    uint8_t data[] = {0x55, 0x55, 0x1b, 0x71, 0x00, 0x00, 0xda, 0xff};
    assert(retractor_decode_encoder(data, 8, &s));
    assert(s.angle == 31810 && s.turns == -38 && s.speed_raw == 0);
    data[4] = 0xfe; data[5] = 0xff;
    assert(retractor_decode_encoder(data, 8, &s) && s.speed_raw == -2);
    assert(!retractor_decode_encoder(data, 7, &s));
    data[1] = 0x56;
    assert(!retractor_decode_encoder(data, 8, &s));
    data[1] = 0x55; data[2] = 0; data[3] = 0x80;
    assert(!retractor_decode_encoder(data, 8, &s));
    data[2] = 0xff; data[3] = 0x7f;
    assert(retractor_decode_encoder(data, 8, &s) && s.angle == 35998);
}

static void test_crossing(void)
{
    retractor_close_motion_t m;
    assert(retractor_close_begin(&m, 35000, 500, 1, 50, 0) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 35900, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 100, 0, 200, 30000, 500, 50) == RETRACTOR_CLOSING);
    // Перескочили цель между двумя отсчётами - точное равенство не требуется.
    assert(retractor_close_update(&m, 700, 0, 300, 30000, 500, 50) == RETRACTOR_CLOSED);
    assert(retractor_close_begin(&m, 500, 35000, -1, 50, 0) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 100, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 35900, 0, 200, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 34900, 0, 300, 30000, 500, 50) == RETRACTOR_CLOSED);
    assert(retractor_close_begin(&m, 35990, 0, 1, 50, 0) == RETRACTOR_CLOSED);
    assert(retractor_close_begin(&m, 10, 0, 1, 50, 0) == RETRACTOR_CLOSED);
    assert(retractor_close_begin(&m, 1000, 2000, 1, 50, 0) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 1950, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSED);
}

static void test_faults(void)
{
    retractor_close_motion_t m;
    retractor_close_begin(&m, 1000, 2000, 1, 50, 0);
    assert(retractor_close_update(&m, 999, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 800, 0, 200, 30000, 500, 50) == RETRACTOR_WRONG_DIRECTION);
    retractor_close_begin(&m, 1000, 2000, 1, 50, 0);
    assert(retractor_close_update(&m, 1000, 499, 499, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 1000, 500, 500, 30000, 500, 50) == RETRACTOR_ENCODER_LOST);
    assert(retractor_close_update(&m, 1000, 0, 30000, 30000, 500, 50) == RETRACTOR_CLOSE_TIMEOUT);
    // Монотонный 32-битный таймер переживает переполнение.
    retractor_close_begin(&m, 1000, 2000, 1, 50, UINT32_MAX - 100);
    assert(retractor_close_update(&m, 1100, 0, 99, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 1100, 0, 29900, 30000, 500, 50) == RETRACTOR_CLOSE_TIMEOUT);
}

static void test_fixed_installation(void)
{
    retractor_close_motion_t m;
    // Регрессия установки мотора и энкодера: затяжка отрицательной скоростью
    // мотора соответствует растущему углу - не должна давать wrongDirection.
    assert(retractor_motor_velocity(30.0f) == -0.5f);
    assert(retractor_close_begin(&m, 30800, 31900,
        retractor_close_direction(30), 50, 0) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 31000, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 31900, 0, 200, 30000, 500, 50) == RETRACTOR_CLOSED);
    // Обратная команда сохраняет согласованное изменение обоих направлений.
    assert(retractor_motor_velocity(-30.0f) == 0.5f);
    assert(retractor_close_begin(&m, 31900, 30800,
        retractor_close_direction(-30), 50, 0) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 31700, 0, 100, 30000, 500, 50) == RETRACTOR_CLOSING);
    assert(retractor_close_update(&m, 30800, 0, 200, 30000, 500, 50) == RETRACTOR_CLOSED);
    assert(retractor_motor_velocity(0.0f) == 0.0f);
}

int main(void)
{
    test_encoder();
    test_crossing();
    test_faults();
    test_fixed_installation();
    puts("retractor motion: all tests passed");
    return 0;
}
