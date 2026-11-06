#ifndef BRITER_CANOPEN_PROTOCOL_H
#define BRITER_CANOPEN_PROTOCOL_H

#include <stdbool.h>
#include <stdint.h>

#define BRITER_COUNTS_PER_TURN UINT32_C(131072)

typedef enum {
    BRITER_SDO_IGNORE,
    BRITER_SDO_POSITION,
    BRITER_SDO_ABORT
} briter_sdo_result_t;

// 6004:00 is Unsigned32 - accept only a complete expedited upload or abort
// from the configured node, never a PDO with an unverified mapping.
static inline briter_sdo_result_t briter_decode_position(
    uint8_t node, uint32_t id, bool extended, bool rtr,
    const uint8_t *data, uint8_t length, uint32_t *value)
{
    if (node < 1 || node > 127 || extended || rtr ||
        id != 0x580U + node || length != 8 || !data || !value ||
        data[1] != 0x04 || data[2] != 0x60 || data[3] != 0) {
        return BRITER_SDO_IGNORE;
    }
    // 0x42 is expedited with unspecified length; the object has a known u32 type.
    if (data[0] != 0x43 && data[0] != 0x42 && data[0] != 0x80) {
        return BRITER_SDO_IGNORE;
    }
    *value = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
             ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
    return data[0] == 0x80 ? BRITER_SDO_ABORT : BRITER_SDO_POSITION;
}

#endif
