// CRC-32 for PD messages (PD32 section 5.3.1.1.4).
//
// Polynomial 0x04C11DB7, initial value 0xFFFFFFFF, bit 0 of each byte
// first, remainder complemented. The code uses the bit-reversed polynomial
// 0xEDB88320, because bit 0 goes first. Same CRC as
// firmware/pd-detect/crc32.c, which the bench test S7 confirmed (CRC byte
// order "normal").
//
// This version uses a 16-entry table (4 bits per step). It is about four
// times faster than the bit loop. The interrupt handler checks the CRC
// before it sends GoodCRC, so the time is important (tTransmit, PD32
// Table 7.9).

#ifndef CRC32_H
#define CRC32_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CRC32_INIT 0xFFFFFFFFu

// Full CRC-32 of a buffer (initial value and final complement included).
uint32_t crc32( const uint8_t *data, size_t len );

// True if the last 4 bytes of buf (little-endian) are the CRC-32 of the
// bytes before them. len includes the 4 CRC bytes and must be 4 or more.
bool crc32_check( const uint8_t *buf, size_t len );

#endif
