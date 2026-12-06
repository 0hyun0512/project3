#ifndef PROJECT3_PROTOCOL_H
#define PROJECT3_PROTOCOL_H

#include <stdint.h>

enum { PROTOCOL_MAGIC = 0xA3, SAMPLE_COUNT = 12, SAMPLE_TARGET = 6,
       METAL = 1, COIL = 2 };
enum { VALID = 1, HIT = 2, RADIO_POLL = 0x51, RADIO_RESULT = 0x52 };

typedef struct {
    uint8_t magic, type, sequence, session, mode, flags, metal_count, coil_count;
    int16_t samples[SAMPLE_COUNT];
} RadioPacket;

typedef char radio_packet_must_be_32_bytes[sizeof(RadioPacket) == 32 ? 1 : -1];

static inline uint8_t pick_sensor(unsigned metal, unsigned coil, uint8_t failed) {
    if (metal >= SAMPLE_TARGET && coil >= SAMPLE_TARGET) return 0;
    if (metal >= SAMPLE_TARGET) return COIL;
    if (coil >= SAMPLE_TARGET) return METAL;
    if (failed == METAL) return COIL;
    if (failed == COIL) return METAL;
    return metal <= coil ? METAL : COIL;
}

#endif

