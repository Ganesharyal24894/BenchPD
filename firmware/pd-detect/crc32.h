// CRC-32 for PD messages (PD R3.2 section 5.3.1.1.4) and for log entries.
//
// Polynomial 0x04C11DB7, initial value 0xFFFFFFFF, bit 0 of each byte first,
// remainder complemented. This is the same CRC as USB 3 and Ethernet. The
// code uses the bit-reversed polynomial 0xEDB88320, because bit 0 goes first.

#ifndef CRC32_H
#define CRC32_H

#include <stddef.h>
#include <stdint.h>

#define CRC32_INIT 0xFFFFFFFFu

// Update a running CRC register (no final complement).
uint32_t crc32_update( uint32_t reg, const uint8_t *data, size_t len );

// Full CRC-32 of a buffer (initial value and final complement included).
uint32_t crc32( const uint8_t *data, size_t len );

#endif
