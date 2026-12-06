#ifndef PROJECT3_RADIO_H
#define PROJECT3_RADIO_H

#include "protocol.h"

/* Adapter supplied by the board. A transfer holds CSN low for all bytes. */
static void radio_transfer(uint8_t *data, unsigned size);
static void radio_ce(int enabled);
static void radio_wait_ms(unsigned ms);

static void radio_write(unsigned reg, uint8_t value) {
    uint8_t bytes[] = { (uint8_t)(0x20 | reg), value };
    radio_transfer(bytes, sizeof bytes);
}

static unsigned radio_read(unsigned reg) {
    uint8_t bytes[] = { (uint8_t)reg, 0xff };
    radio_transfer(bytes, sizeof bytes);
    return bytes[1];
}

static void radio_command(uint8_t command) {
    radio_transfer(&command, 1);
}

static int radio_init(void) {
    uint8_t rx[] = { 0x2a, 'E', 'X', 'A', 'M', '3' };
    uint8_t tx[] = { 0x30, 'E', 'X', 'A', 'M', '3' };
    radio_ce(0);
    radio_wait_ms(100);
    radio_write(0x01, 0);       /* App-level request/result, no automatic ACK. */
    radio_write(0x02, 1);
    radio_write(0x03, 3);
    radio_write(0x05, 76);      /* 2476 MHz */
    radio_write(0x06, 0x02);    /* 1 Mbps, -12 dBm */
    radio_transfer(rx, sizeof rx);
    radio_transfer(tx, sizeof tx);
    radio_write(0x11, sizeof(RadioPacket));
    radio_write(0x1c, 0);
    radio_write(0x1d, 0);
    radio_write(0x07, 0x70);
    radio_command(0xe1);
    radio_command(0xe2);
    radio_write(0x00, 0x0e);
    radio_wait_ms(5);
    return radio_read(0x05) == 76 && radio_read(0x11) == sizeof(RadioPacket);
}

static void radio_listen(void) {
    radio_ce(0);
    radio_write(0x00, 0x0f);
    radio_ce(1);
    radio_wait_ms(1);
}

static int radio_send(const RadioPacket *packet) {
    uint8_t bytes[1 + sizeof *packet];
    const uint8_t *src = (const uint8_t *)packet;
    radio_ce(0);
    radio_write(0x00, 0x0e);
    radio_command(0xe1);
    radio_write(0x07, 0x70);
    bytes[0] = 0xa0;
    for (unsigned i = 0; i < sizeof *packet; ++i) bytes[i + 1] = src[i];
    radio_transfer(bytes, sizeof bytes);
    radio_ce(1);
    radio_wait_ms(1);
    radio_ce(0);
    return (radio_read(0x07) & 0x20) != 0;
}

static int radio_receive(RadioPacket *packet) {
    if (radio_read(0x17) & 1) return 0;
    uint8_t bytes[1 + sizeof *packet] = {0x61};
    uint8_t *dst = (uint8_t *)packet;
    radio_transfer(bytes, sizeof bytes);
    for (unsigned i = 0; i < sizeof *packet; ++i) dst[i] = bytes[i + 1];
    radio_write(0x07, 0x40);
    return packet->magic == PROTOCOL_MAGIC;
}

#endif

