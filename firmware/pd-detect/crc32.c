// CRC-32. See crc32.h.

#include "crc32.h"

uint32_t crc32_update( uint32_t reg, const uint8_t *data, size_t len )
{
	for ( size_t i = 0; i < len; i++ )
	{
		reg ^= data[i];
		for ( int b = 0; b < 8; b++ )
			reg = ( reg >> 1 ) ^ ( 0xEDB88320u & ( 0u - ( reg & 1u ) ) );
	}
	return reg;
}

uint32_t crc32( const uint8_t *data, size_t len )
{
	return ~crc32_update( CRC32_INIT, data, len );
}
