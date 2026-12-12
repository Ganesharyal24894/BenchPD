// CRC-32. See crc32.h.

#include "lib/crc32.h"

// Entry i is the CRC register change for the 4-bit value i with the
// polynomial 0xEDB88320. The host test compares this table with the bit
// loop of firmware/pd-detect/crc32.c.
static const uint32_t s_nibble[16] = {
	0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
	0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
};

uint32_t crc32( const uint8_t *data, size_t len )
{
	uint32_t reg = CRC32_INIT;
	for ( size_t i = 0; i < len; i++ )
	{
		reg ^= data[i];
		reg = ( reg >> 4 ) ^ s_nibble[reg & 0xFu];
		reg = ( reg >> 4 ) ^ s_nibble[reg & 0xFu];
	}
	return ~reg;
}

bool crc32_check( const uint8_t *buf, size_t len )
{
	if ( len < 4 )
		return false;
	size_t n = len - 4;
	uint32_t rx = (uint32_t)buf[n] | ( (uint32_t)buf[n + 1] << 8 ) | ( (uint32_t)buf[n + 2] << 16 ) |
		( (uint32_t)buf[n + 3] << 24 );
	return crc32( buf, n ) == rx;
}
