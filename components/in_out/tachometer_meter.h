#pragma once

#include <stdbool.h>
#include <stdint.h>

// Опрос PCNT ограничивает погрешность времени фронта и не зависит от частоты входа.
#define TACHO_POLL_MS 5
#define TACHO_DENSE_PULSES 8

typedef struct {
    uint32_t count;
    int64_t us;
} tacho_sample_t;

typedef struct {
    tacho_sample_t window;       // начало окна публикации
    tacho_sample_t anchor;       // последний фронт предыдущего измерения
    tacho_sample_t edge;         // последний замеченный фронт
    bool have_edge;
    double pulse_us;             // средний период одного учитываемого фронта
} tacho_meter_t;

static inline void tacho_meter_reset(tacho_meter_t *m, tacho_sample_t now)
{
    *m = (tacho_meter_t){ .window = now, .edge = now };
}

static inline void tacho_meter_observe(tacho_meter_t *m, tacho_sample_t now, unsigned group)
{
    // Вычитание в uint32_t сохраняет приращение при переходе счётчика через ноль.
    uint32_t pulses = now.count - m->edge.count;
    if (!m->have_edge && pulses > 0) {
        m->anchor = m->edge = now;
        m->have_edge = true;
    } else if (pulses >= group) {
        // Для front:any измеряем между одноимёнными фронтами, даже при узкой метке.
        m->edge.count += pulses - pulses % group;
        m->edge.us = now.us;
    }
}

// Вызывается после observe на каждом такте публикации. Возвращает фронты в секунду.
static inline double tacho_meter_hz(tacho_meter_t *m, tacho_sample_t now, unsigned group)
{
    uint32_t pulses = now.count - m->window.count;
    int64_t elapsed_us = now.us - m->window.us;
    uint32_t edge_pulses = m->edge.count - m->anchor.count;
    m->window = now;

    // Оконный подсчёт применяем, когда на опрос приходится хотя бы один фронт
    // и окно содержит достаточно фронтов для оценки за один такт публикации.
    if (pulses >= TACHO_DENSE_PULSES && elapsed_us > 0 &&
        (int64_t)pulses * (1000 * TACHO_POLL_MS) >= elapsed_us) {
        m->pulse_us = (double)elapsed_us / pulses;
    } else if (m->have_edge && edge_pulses > 0) {
        m->pulse_us = (double)(m->edge.us - m->anchor.us) / edge_pulses;
    }
    m->anchor = m->edge;
    if (m->pulse_us <= 0) {
        return 0;
    }

    double expected_us = m->pulse_us * group;
    double age_us = (double)(now.us - m->edge.us);
    // Допуск на дискретность опроса, чтобы штатный фронт не выглядел опоздавшим.
    double overdue_us = age_us - TACHO_POLL_MS * 1000;
    if (overdue_us >= 2 * expected_us) {
        tacho_meter_reset(m, now);
        return 0;
    }
    // Если фронт опаздывает, прошедшее время даёт верхнюю оценку скорости.
    if (overdue_us > expected_us) {
        return 1000000.0 * group / overdue_us;
    }
    return 1000000.0 / m->pulse_us;
}
