// Host tests for src/lib: CRC-32 and the output ring.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "lib/crc32.h"
#include "lib/out.h"
#include "test.h"

// Output ring buffer for test_out_ring (same size as in sink_fixture.c).
static char s_text[8192];

// ---------------------------------------------------------------- CRC

static uint32_t crc_bits( const uint8_t *d, size_t len )
{
	// Bit loop of firmware/pd-detect/crc32.c (bench-proven).
	uint32_t reg = 0xFFFFFFFFu;
	for ( size_t i = 0; i < len; i++ )
	{
		reg ^= d[i];
		for ( int b = 0; b < 8; b++ )
			reg = ( reg >> 1 ) ^ ( 0xEDB88320u & ( 0u - ( reg & 1u ) ) );
	}
	return ~reg;
}

static void test_crc( void )
{
	const uint8_t check[] = "123456789";
	CHECK( crc32( check, 9 ) == 0xCBF43926u ); // standard CRC-32 check value

	uint8_t buf[40];
	for ( int i = 0; i < 40; i++ )
		buf[i] = (uint8_t)( i * 37 + 11 );
	for ( size_t n = 0; n <= 36; n++ )
		CHECK( crc32( buf, n ) == crc_bits( buf, n ) );

	// A real message: the bench Source_Capabilities with its CRC bytes
	// "3c c9 7b 67" (s7-results.md).
	uint8_t msg[26];
	msg[0] = BENCH_CAPS_HDR & 0xFF;
	msg[1] = BENCH_CAPS_HDR >> 8;
	for ( int i = 0; i < 5; i++ )
		for ( int b = 0; b < 4; b++ )
			msg[2 + 4 * i + b] = (uint8_t)( BENCH_PDO[i] >> ( 8 * b ) );
	msg[22] = 0x3c;
	msg[23] = 0xc9;
	msg[24] = 0x7b;
	msg[25] = 0x67;
	CHECK( crc32_check( msg, 26 ) );
	msg[5] ^= 1;
	CHECK( !crc32_check( msg, 26 ) );
}

static void test_out_ring( void )
{
	out_init();
	char big[300];
	memset( big, 'x', sizeof( big ) - 1 );
	big[sizeof( big ) - 1] = 0;
	for ( int i = 0; i < 10; i++ )
		out_puts( big );
	CHECK( out_dropped() > 0 ); // ring full: text dropped, no wait
	CHECK( out_take( s_text, (int)sizeof( s_text ) ) == (int)OUT_RING_SIZE - 1 );
	out_init();
}

int main( void )
{
	test_crc();
	test_out_ring();
	return test_summary();
}
