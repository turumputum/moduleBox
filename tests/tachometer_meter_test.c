#include <assert.h>
#include <stdio.h>
#include "tachometer_meter.h"

static void slow_rotation(unsigned report_ms, bool both_edges)
{
    tacho_meter_t meter;
    tacho_sample_t sample = {0};
    tacho_meter_reset(&meter, sample);
    const unsigned group = both_edges ? 2 : 1;
    int last_rpm = 0;
    // Три оборота с периодом 6 с. Узкая метка даёт второй фронт через 20 мс.
    for (unsigned ms = 5; ms <= 26100; ms += 5) {
        if (ms < 18000 && (ms % 6000 == 35 || (both_edges && ms % 6000 == 55))) {
            ++sample.count;
        }
        sample.us = (int64_t)ms * 1000;
        tacho_meter_observe(&meter, sample, group);
        if (ms % report_ms != 0) {
            continue;
        }
        int rpm = (int)(tacho_meter_hz(&meter, sample, group) * 60 / group + 0.5);
        if (ms < 6035) {
            assert(rpm == 0);
        } else if (ms <= 18035) {
            assert(rpm == 10);
        } else if (ms < 24040) {
            assert(rpm > 0 && rpm <= last_rpm);
        } else {
            assert(rpm == 0);
        }
        last_rpm = rpm;
    }
}

static void speed_changes(void)
{
    tacho_meter_t meter;
    tacho_sample_t sample = {0};
    tacho_meter_reset(&meter, sample);
    // Старт с двух редких фронтов, разгон до 100 кГц, остановка и новый старт.
    for (unsigned ms = 5; ms <= 20000; ms += 5) {
        if (ms == 100 || ms == 6100 || ms == 7000 || ms == 13000) {
            ++sample.count;
        }
        if (ms > 6100 && ms <= 6500) {
            sample.count += 500;
        }
        sample.us = (int64_t)ms * 1000;
        tacho_meter_observe(&meter, sample, 1);
        if (ms % 100 == 0) {
            double hz = tacho_meter_hz(&meter, sample, 1);
            if (ms > 6100 && ms <= 6500) {
                assert(hz == 100000);
            } else if (ms == 6100 || (ms >= 13000 && ms <= 19000)) {
                assert((int)(hz * 60 + 0.5) == 10);
            } else if (ms < 13000) {
                assert(hz == 0);
            }
        }
    }
}

static void one_hz_with_poll_jitter(void)
{
    tacho_meter_t meter;
    tacho_sample_t sample = {0};
    tacho_meter_reset(&meter, sample);
    int64_t next_report_us = 100000;
    for (unsigned i = 0; sample.us < 5000000; ++i) {
        sample.us += i % 2 == 0 ? 4300 : 5900;
        sample.count = (uint32_t)((sample.us + 73000) / 1000000);
        tacho_meter_observe(&meter, sample, 1);
        if (sample.us >= next_report_us) {
            double hz = tacho_meter_hz(&meter, sample, 1);
            if (sample.count >= 2) {
                assert((int)(hz * 60 + 0.5) == 60);
            } else {
                assert(hz == 0);
            }
            next_report_us += 100000;
        }
    }
}

static void dense_signal(uint32_t baseline)
{
    tacho_meter_t meter;
    tacho_sample_t sample = { .count = baseline, .us = 9000000000LL };
    tacho_meter_reset(&meter, sample);
    // 2 МГц, нерегулярные интервалы опроса и два вида перехода 32-битного счётчика.
    const unsigned intervals_us[] = {5700, 8300, 2000, 134000};
    for (unsigned i = 0; i < sizeof(intervals_us) / sizeof(intervals_us[0]); i++) {
        sample.us += intervals_us[i];
        sample.count += 2 * intervals_us[i];
        tacho_meter_observe(&meter, sample, 1);
        assert(tacho_meter_hz(&meter, sample, 1) == 2000000);
    }
    sample.count += 900000; // накоплено, пока слот был выключен
    tacho_meter_reset(&meter, sample);
    sample.us += 100000;
    tacho_meter_observe(&meter, sample, 1);
    assert(tacho_meter_hz(&meter, sample, 1) == 0);
}

int main(void)
{
    slow_rotation(100, false);
    slow_rotation(10, false);
    slow_rotation(1000, true);
    one_hz_with_poll_jitter();
    speed_changes();
    dense_signal(INT32_MAX - 1000u);
    dense_signal(UINT32_MAX - 1000u);
    puts("tachometer_meter_test passed");
    return 0;
}
