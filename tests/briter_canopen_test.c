#include <assert.h>
#include <stdio.h>
#include "briter_canopen_protocol.h"

static briter_sdo_result_t decode(const uint8_t *data, uint8_t length, uint32_t *value)
{
    return briter_decode_position(1, 0x581, false, false, data, length, value);
}

int main(void)
{
    // Manufacturer SDO upload layout; 50 * 2^17 - 1 = 6553599.
    uint8_t frame[8] = {0x43, 0x04, 0x60, 0, 0xFF, 0xFF, 0x63, 0};
    uint32_t value = 0;
    assert(decode(frame, 8, &value) == BRITER_SDO_POSITION);
    assert(value == 50 * BRITER_COUNTS_PER_TURN - 1);
    frame[4] = 0; frame[5] = 0; frame[6] = 2;
    assert(decode(frame, 8, &value) == BRITER_SDO_POSITION);
    assert(value == BRITER_COUNTS_PER_TURN);
    frame[4] = 0xFF; frame[5] = 0xFF; frame[6] = 0xFF; frame[7] = 0xFF;
    assert(decode(frame, 8, &value) == BRITER_SDO_POSITION && value == UINT32_MAX);
    frame[0] = 0x42;
    assert(decode(frame, 8, &value) == BRITER_SDO_POSITION);
    frame[0] = 0x80;
    frame[4] = 0; frame[5] = 0; frame[6] = 2; frame[7] = 6;
    assert(decode(frame, 8, &value) == BRITER_SDO_ABORT && value == 0x06020000);

    frame[0] = 0x43;
    value = 123;
    for (uint8_t len = 0; len < 8; ++len) assert(decode(frame, len, &value) == BRITER_SDO_IGNORE);
    assert(decode(frame, 9, &value) == BRITER_SDO_IGNORE);
    assert(decode(NULL, 8, &value) == BRITER_SDO_IGNORE);
    assert(decode(frame, 8, NULL) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(2, 0x581, false, false, frame, 8, &value) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(1, 0x181, false, false, frame, 8, &value) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(1, 0x581, true, false, frame, 8, &value) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(1, 0x581, false, true, frame, 8, &value) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(0, 0x580, false, false, frame, 8, &value) == BRITER_SDO_IGNORE);
    assert(briter_decode_position(128, 0x600, false, false, frame, 8, &value) == BRITER_SDO_IGNORE);
    frame[3] = 1;
    assert(decode(frame, 8, &value) == BRITER_SDO_IGNORE);
    frame[3] = 0; frame[2] = 0x65;
    assert(decode(frame, 8, &value) == BRITER_SDO_IGNORE);
    frame[2] = 0x60; frame[1] = 3;
    assert(decode(frame, 8, &value) == BRITER_SDO_IGNORE);
    frame[1] = 4;
    const uint8_t invalid_commands[] = {0x40, 0x41, 0x47, 0x4B, 0x4F, 0x60, 0};
    for (unsigned i = 0; i < sizeof(invalid_commands); ++i) {
        frame[0] = invalid_commands[i];
        assert(decode(frame, 8, &value) == BRITER_SDO_IGNORE);
    }
    assert(value == 123); // Malformed and unrelated frames cannot overwrite a sample.
    puts("briter CANopen: all tests passed");
    return 0;
}
