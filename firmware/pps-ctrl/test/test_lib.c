// Host tests for src/lib: CRC-32, the output ring and the framebuffer.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "lib/crc32.h"
#include "lib/gfx.h"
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

// ---------------------------------------------------------------- gfx

// 'A' (0x41) in font_8x8.h: row bytes, MSB = left pixel.
static const uint8_t GLYPH_A[8] = { 0x38, 0x6c, 0xc6, 0xfe, 0xc6, 0xc6, 0xc6, 0x00 };

static bool glyph_px( unsigned col, unsigned row )
{
	return ( GLYPH_A[row] >> ( 7u - col ) ) & 1u;
}

static gfx_t s_g;

static void test_gfx_text( void )
{
	gfx_init( &s_g );
	CHECK( s_g.dirty == 0xFFFFFFFFu );
	CHECK( !gfx_get( &s_g, 0, 0 ) && !gfx_get( &s_g, 127, 63 ) );

	// Scale 1 at (0, 0): the rows of the font become column bytes.
	s_g.dirty = 0;
	gfx_text( &s_g, 0, 0, "A", 1 );
	int bad = 0;
	for ( unsigned r = 0; r < 8; r++ )
		for ( unsigned c = 0; c < 8; c++ )
			bad += gfx_get( &s_g, (uint8_t)c, (uint8_t)r ) != glyph_px( c, r );
	CHECK( bad == 0 );
	CHECK( s_g.px[0][0] == 0x7C && s_g.px[0][1] == 0x7E && s_g.px[0][2] == 0x0B );
	CHECK( s_g.dirty == GFX_CHUNK_BIT( 0, 0 ) );

	// The same draw again changes no byte and marks no chunk.
	s_g.dirty = 0;
	gfx_text( &s_g, 0, 0, "A", 1 );
	CHECK( s_g.dirty == 0 );

	// Scale 2 at (10, 20), not on a page edge: each font pixel is 2 x 2.
	gfx_init( &s_g );
	s_g.dirty = 0;
	gfx_text( &s_g, 10, 20, "A", 2 );
	bad = 0;
	uint32_t want = 0;
	for ( unsigned r = 0; r < 8; r++ )
		for ( unsigned c = 0; c < 8; c++ )
			for ( unsigned d = 0; d < 4; d++ )
			{
				unsigned x = 10 + c * 2 + ( d & 1u ), y = 20 + r * 2 + ( d >> 1 );
				bad += gfx_get( &s_g, (uint8_t)x, (uint8_t)y ) != glyph_px( c, r );
				if ( glyph_px( c, r ) )
					want |= GFX_CHUNK_BIT( y / 8u, x );
			}
	CHECK( bad == 0 );
	CHECK( s_g.dirty == want && want == ( GFX_CHUNK_BIT( 2, 0 ) | GFX_CHUNK_BIT( 3, 0 ) | GFX_CHUNK_BIT( 4, 0 ) ) );
	CHECK( !gfx_get( &s_g, 9, 24 ) && !gfx_get( &s_g, 26, 24 ) ); // outside the cell

	// Opaque cell: a space clears the character.
	gfx_text( &s_g, 10, 20, " ", 2 );
	bad = 0;
	for ( unsigned y = 0; y < GFX_H; y++ )
		for ( unsigned x = 0; x < GFX_W; x++ )
			bad += gfx_get( &s_g, (uint8_t)x, (uint8_t)y );
	CHECK( bad == 0 );

	// Clip at the right and bottom edge: no write outside the buffer.
	gfx_init( &s_g );
	gfx_text( &s_g, 124, 0, "AA", 1 );
	bad = 0;
	for ( unsigned r = 0; r < 8; r++ )
		for ( unsigned c = 0; c < 4; c++ )
			bad += gfx_get( &s_g, (uint8_t)( 124 + c ), (uint8_t)r ) != glyph_px( c, r );
	CHECK( bad == 0 );
	CHECK( s_g.px[1][0] == 0 && s_g.px[0][0] == 0 ); // no wrap to the next row
	gfx_text( &s_g, 0, 56, "A", 2 );                   // rows 56..71: half cut
	CHECK( gfx_get( &s_g, 4, 56 ) == glyph_px( 2, 0 ) && gfx_get( &s_g, 0, 62 ) == glyph_px( 0, 3 ) );
	s_g.dirty = 0;
	gfx_text( &s_g, 200, 70, "A", 1 ); // all outside
	CHECK( s_g.dirty == 0 );
	CHECK( !gfx_get( &s_g, 200, 10 ) && !gfx_get( &s_g, 10, 200 ) );
}

static void test_gfx_fill( void )
{
	// A changed byte marks only its chunk.
	gfx_init( &s_g );
	s_g.dirty = 0;
	gfx_fill( &s_g, 40, 9, 1, 1, true );
	CHECK( s_g.dirty == GFX_CHUNK_BIT( 1, 40 ) && GFX_CHUNK_BIT( 1, 40 ) == ( 1u << 5 ) );
	CHECK( gfx_get( &s_g, 40, 9 ) && !gfx_get( &s_g, 40, 8 ) && !gfx_get( &s_g, 41, 9 ) );
	// Chunk edge: columns 31 and 32 are in two chunks.
	s_g.dirty = 0;
	gfx_fill( &s_g, 31, 63, 2, 1, true );
	CHECK( s_g.dirty == ( GFX_CHUNK_BIT( 7, 31 ) | GFX_CHUNK_BIT( 7, 32 ) ) );
	CHECK( GFX_CHUNK_BIT( 7, 127 ) == 0x80000000u );
	// Fill off where all is off: no chunk.
	s_g.dirty = 0;
	gfx_fill( &s_g, 64, 0, 64, 8, false );
	CHECK( s_g.dirty == 0 );
	// Clear marks only the chunks that change.
	gfx_clear( &s_g );
	CHECK( s_g.dirty == ( GFX_CHUNK_BIT( 1, 40 ) | GFX_CHUNK_BIT( 7, 31 ) | GFX_CHUNK_BIT( 7, 32 ) ) );
	CHECK( !gfx_get( &s_g, 40, 9 ) );
	s_g.dirty = 0;
	gfx_clear( &s_g );
	CHECK( s_g.dirty == 0 );

	// Invert: all pixels of the box flip; twice gives the start.
	gfx_text( &s_g, 0, 0, "A", 1 );
	gfx_invert( &s_g, 0, 0, 8, 8 );
	int bad = 0;
	for ( unsigned r = 0; r < 8; r++ )
		for ( unsigned c = 0; c < 8; c++ )
			bad += gfx_get( &s_g, (uint8_t)c, (uint8_t)r ) == glyph_px( c, r );
	CHECK( bad == 0 );
	CHECK( !gfx_get( &s_g, 8, 0 ) && !gfx_get( &s_g, 0, 8 ) );
	gfx_invert( &s_g, 0, 0, 8, 8 );
	CHECK( s_g.px[0][0] == 0x7C && s_g.px[0][1] == 0x7E );
	// Fill and invert are cut at the screen edge.
	gfx_fill( &s_g, 120, 60, 20, 20, true );
	CHECK( gfx_get( &s_g, 127, 63 ) && gfx_get( &s_g, 120, 60 ) && !gfx_get( &s_g, 119, 63 ) );
	gfx_invert( &s_g, 120, 60, 20, 20 );
	CHECK( !gfx_get( &s_g, 127, 63 ) && s_g.px[7][120] == 0 );
}

int main( void )
{
	test_crc();
	test_out_ring();
	test_gfx_text();
	test_gfx_fill();
	return test_summary();
}
