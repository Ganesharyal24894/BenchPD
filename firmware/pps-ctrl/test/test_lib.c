// Host tests for src/lib: CRC-32, the output ring, the 5x7 font and the
// framebuffer (text, 7-seg, boxes, sync).
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "lib/crc32.h"
#include "lib/font5x7.h"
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

static gfx_t s_g;
static gfx_t s_h;

// Glyph bytes in glcdfont.c (Adafruit GFX): 'A' and 'g' (descender in
// bit 7).
static const uint8_t GLYPH_A[5] = { 0x7c, 0x12, 0x11, 0x12, 0x7c };
static const uint8_t GLYPH_g[5] = { 0x18, 0xa4, 0xa4, 0x9c, 0x78 };

static int count_on( const gfx_t *g )
{
	int n = 0;
	for ( unsigned y = 0; y < GFX_H; y++ )
		for ( unsigned x = 0; x < GFX_W; x++ )
			n += gfx_get( g, (uint8_t)x, (uint8_t)y );
	return n;
}

static void test_font( void )
{
	CHECK( memcmp( &font5x7[( 'A' - 32 ) * 5], GLYPH_A, 5 ) == 0 );
	CHECK( memcmp( &font5x7[( 'g' - 32 ) * 5], GLYPH_g, 5 ) == 0 );
	static const uint8_t tilde[5] = { 0x02, 0x01, 0x02, 0x04, 0x02 };
	CHECK( font5x7[0] == 0 && memcmp( &font5x7[94 * 5], tilde, 5 ) == 0 ); // ' ' and '~'
	CHECK( sizeof( font5x7 ) == 475 );
}

static void test_gfx_text( void )
{
	gfx_init( &s_g );
	CHECK( s_g.dirty == 0xFFFFFFFFu && count_on( &s_g ) == 0 );

	// 'A' at (0, 0): the column bytes are the glyph bytes.
	s_g.dirty = 0;
	gfx_text( &s_g, 0, 0, "A", true );
	CHECK( memcmp( &s_g.px[0][0], GLYPH_A, 5 ) == 0 && s_g.px[0][5] == 0 );
	CHECK( s_g.dirty == GFX_CHUNK_BIT( 0, 0 ) );
	// The same draw again marks no chunk.
	s_g.dirty = 0;
	gfx_text( &s_g, 0, 0, "A", true );
	CHECK( s_g.dirty == 0 );

	// 'g' at (40, 13), not on a page edge: 8 rows, bit 7 = row 20.
	gfx_init( &s_g );
	gfx_text( &s_g, 40, 13, "g", true );
	int bad = 0;
	for ( unsigned c = 0; c < 5; c++ )
		for ( unsigned r = 0; r < 8; r++ )
			bad += gfx_get( &s_g, (uint8_t)( 40 + c ), (uint8_t)( 13 + r ) ) != ( ( GLYPH_g[c] >> r ) & 1u );
	CHECK( bad == 0 && count_on( &s_g ) == 16 );
	CHECK( gfx_get( &s_g, 41, 20 ) ); // descender
	CHECK( s_g.dirty == 0xFFFFFFFFu );

	// Advance 6: "AA" draws the second A at x 6.
	gfx_init( &s_g );
	gfx_text( &s_g, 10, 0, "AA", true );
	CHECK( memcmp( &s_g.px[0][16], GLYPH_A, 5 ) == 0 && s_g.px[0][15] == 0 );
	CHECK( gfx_text_w( "AA" ) == 12 && gfx_text_w( "" ) == 0 );
	// A character outside 32-126 draws nothing and advances 6.
	gfx_init( &s_g );
	gfx_text( &s_g, 0, 0, "\001A\177", true );
	CHECK( memcmp( &s_g.px[0][6], GLYPH_A, 5 ) == 0 && count_on( &s_g ) == 16 );

	// Transparent: on a lit box, an "off" A clears only the glyph pixels.
	gfx_init( &s_g );
	gfx_fill( &s_g, 0, 0, 20, 8, true );
	gfx_text( &s_g, 2, 0, "A", false );
	bad = 0;
	for ( unsigned x = 0; x < 20; x++ )
		for ( unsigned y = 0; y < 8; y++ )
		{
			bool glyph = x >= 2 && x < 7 && ( ( GLYPH_A[x - 2] >> y ) & 1u );
			bad += gfx_get( &s_g, (uint8_t)x, (uint8_t)y ) == glyph;
		}
	CHECK( bad == 0 );
	// An "on" text on a lit box changes nothing.
	gfx_init( &s_g );
	gfx_fill( &s_g, 0, 0, 20, 8, true );
	s_g.dirty = 0;
	gfx_text( &s_g, 2, 0, "A", true );
	CHECK( s_g.dirty == 0 && count_on( &s_g ) == 160 );

	// Clip at the right and bottom edges.
	gfx_init( &s_g );
	gfx_text( &s_g, 124, 60, "AA", true );
	bad = 0;
	for ( unsigned c = 0; c < 4; c++ )
		for ( unsigned r = 0; r < 4; r++ )
			bad += gfx_get( &s_g, (uint8_t)( 124 + c ), (uint8_t)( 60 + r ) ) != ( ( GLYPH_A[c] >> r ) & 1u );
	CHECK( bad == 0 );
	CHECK( s_g.px[0][0] == 0 && s_g.px[7][0] == 0 );
	s_g.dirty = 0;
	gfx_text( &s_g, 200, 70, "A", true );
	CHECK( s_g.dirty == 0 );
}

// 7-seg pixel by the renderer rules (w 11, h 21, t 3), as a reference.
static bool seg_px( const char *segs, int x, int y )
{
	for ( ; *segs; segs++ )
		for ( int d = -1; d <= 1; d++ )
		{
			int ad = d < 0 ? -d : d;
			char s = *segs;
			if ( s == 'a' || s == 'g' || s == 'd' )
			{
				int cy = s == 'a' ? 1 : s == 'g' ? 10 : 19;
				if ( y == cy + d && x >= 2 + ad && x < 9 - ad )
					return true;
			}
			else
			{
				int cx = ( s == 'f' || s == 'e' ) ? 1 : 9;
				int ys = ( s == 'f' || s == 'b' ) ? 1 : 10, ye = ( s == 'f' || s == 'b' ) ? 10 : 19;
				if ( x == cx + d && y >= ys + 1 + ad && y < ye - ad )
					return true;
			}
		}
	return false;
}

static void test_gfx_seg7( void )
{
	// '8': all segments.
	gfx_init( &s_g );
	gfx_seg7( &s_g, 3, 5, "8", true );
	int bad = 0, n = 0;
	for ( int y = 0; y < 21; y++ )
		for ( int x = 0; x < 13; x++ )
		{
			bool want = x < 11 && seg_px( "abcdefg", x, y );
			n += want;
			bad += gfx_get( &s_g, (uint8_t)( 3 + x ), (uint8_t)( 5 + y ) ) != want;
		}
	CHECK( bad == 0 && n > 0 && count_on( &s_g ) == n );
	// A corner of the bevel: (2, 0) off, (3, 0) on (segment a, row 0).
	CHECK( !gfx_get( &s_g, 3 + 2, 5 + 0 ) && gfx_get( &s_g, 3 + 3, 5 + 0 ) );

	// '.': 3 x 3 at x 1-3, rows 18-20; advance 5.
	gfx_init( &s_g );
	gfx_seg7( &s_g, 0, 0, ".", true );
	CHECK( count_on( &s_g ) == 9 && gfx_get( &s_g, 1, 18 ) && gfx_get( &s_g, 3, 20 ) );
	CHECK( !gfx_get( &s_g, 0, 18 ) && !gfx_get( &s_g, 4, 20 ) && !gfx_get( &s_g, 1, 17 ) );

	// 'V': centre columns 1 + (y + 2) / 5 and 9 - (y + 2) / 5, 3 px wide.
	// Reference: the renderer form rint(1 + y / 5) (no ties at y / 5).
	gfx_init( &s_g );
	gfx_seg7( &s_g, 0, 30, "V", true );
	bad = 0;
	for ( int y = 0; y < 21; y++ )
	{
		int cl = (int)( 1.0 + y / 5.0 + 0.5 ), cr = (int)( 9.0 - y / 5.0 + 0.5 );
		for ( int x = 0; x < 11; x++ )
		{
			bool want = ( x >= cl - 1 && x <= cl + 1 ) || ( x >= cr - 1 && x <= cr + 1 );
			bad += gfx_get( &s_g, (uint8_t)x, (uint8_t)( 30 + y ) ) != want;
		}
	}
	CHECK( bad == 0 );
	CHECK( gfx_get( &s_g, 5, 50 ) && gfx_get( &s_g, 4, 50 ) && gfx_get( &s_g, 6, 50 ) ); // the tip

	// Advances: "9.00V" = 13 + 5 + 13 + 13 + 13; the '0' after the '.' is
	// at x 18.
	CHECK( gfx_seg7_w( "9.00V" ) == 57 && gfx_seg7_w( "21.00V" ) == 70 && gfx_seg7_w( "." ) == 5 );
	gfx_init( &s_g );
	gfx_seg7( &s_g, 0, 0, "1.0", true );
	CHECK( gfx_get( &s_g, 9, 5 ) && gfx_get( &s_g, 14, 18 ) && !gfx_get( &s_g, 13, 18 ) );
	CHECK( gfx_get( &s_g, 18, 5 ) && gfx_get( &s_g, 20, 5 ) && !gfx_get( &s_g, 17, 5 ) );
	// An unknown character draws nothing and advances 13.
	gfx_init( &s_g );
	gfx_seg7( &s_g, 0, 0, "x1", true );
	CHECK( gfx_seg7_w( "x1" ) == 26 && gfx_get( &s_g, 13 + 9, 5 ) && count_on( &s_g ) > 0 );
	CHECK( !gfx_get( &s_g, 9, 5 ) );
	// Drawn off on a lit box: only the segment pixels go off.
	gfx_init( &s_g );
	gfx_fill( &s_g, 0, 0, 13, 21, true );
	gfx_seg7( &s_g, 0, 0, "8", false );
	CHECK( count_on( &s_g ) == 13 * 21 - n );
	// Clip at the bottom: no write outside the buffer.
	gfx_init( &s_g );
	gfx_seg7( &s_g, 120, 50, "88", true );
	CHECK( gfx_get( &s_g, 120 + 2, 50 + 1 ) && !gfx_get( &s_g, 0, 0 ) );
}

// 7-seg pixel by the renderer rules for w 11, t 3 and height h (rows a 1,
// g h / 2, d h - 2), as a reference.
static bool seg_px_h( const char *segs, int x, int y, int h )
{
	int ya = 1, yg = h / 2, yd = h - 2;
	for ( ; *segs; segs++ )
		for ( int d = -1; d <= 1; d++ )
		{
			int ad = d < 0 ? -d : d;
			char s = *segs;
			if ( s == 'a' || s == 'g' || s == 'd' )
			{
				int cy = s == 'a' ? ya : s == 'g' ? yg : yd;
				if ( y == cy + d && x >= 2 + ad && x < 9 - ad )
					return true;
			}
			else
			{
				int cx = ( s == 'f' || s == 'e' ) ? 1 : 9;
				int ys = ( s == 'f' || s == 'b' ) ? ya : yg, ye = ( s == 'f' || s == 'b' ) ? yg : yd;
				if ( x == cx + d && y >= ys + 1 + ad && y < ye - ad )
					return true;
			}
		}
	return false;
}

// The 11x27 7-seg (control panel D58, render.c seg7_text( ..., 11, 27, 3 )).
static void test_gfx_seg7_27( void )
{
	// '8' at a y where the glyph crosses 4 pages; the 21-row form equals
	// gfx_seg7().
	for ( int h = 21; h <= 27; h += 6 )
	{
		gfx_init( &s_g );
		gfx_seg7_h( &s_g, 3, 5, "8", true, (uint8_t)h );
		int bad = 0, n = 0;
		for ( int y = 0; y < 32; y++ )
			for ( int x = 0; x < 13; x++ )
			{
				bool want = x < 11 && y < h && seg_px_h( "abcdefg", x, y, h );
				n += want;
				bad += gfx_get( &s_g, (uint8_t)( 3 + x ), (uint8_t)( 5 + y ) ) != want;
			}
		CHECK( bad == 0 && n > 0 && count_on( &s_g ) == n );
	}
	// '.': 3 x 3 at x 1-3, rows 24-26.
	gfx_init( &s_g );
	gfx_seg7_h( &s_g, 0, 36, ".", true, 27 );
	CHECK( count_on( &s_g ) == 9 && gfx_get( &s_g, 1, 36 + 24 ) && gfx_get( &s_g, 3, 36 + 26 ) );
	// 'V': centre columns rint( 1 + 4y / 26 ) and rint( 9 - 4y / 26 ).
	gfx_init( &s_g );
	gfx_seg7_h( &s_g, 0, 1, "V", true, 27 );
	int bad = 0;
	for ( int y = 0; y < 27; y++ )
	{
		int cl = (int)( 1.0 + 4.0 * y / 26.0 + 0.5 ), cr = (int)( 9.0 - 4.0 * y / 26.0 + 0.5 );
		for ( int x = 0; x < 11; x++ )
		{
			bool want = ( x >= cl - 1 && x <= cl + 1 ) || ( x >= cr - 1 && x <= cr + 1 );
			bad += gfx_get( &s_g, (uint8_t)x, (uint8_t)( 1 + y ) ) != want;
		}
	}
	CHECK( bad == 0 );
	// Same advances as the 21-row form; the bottom row 62 of an I line at y 36.
	gfx_init( &s_g );
	gfx_seg7_h( &s_g, 2, 36, "8", true, 27 );
	CHECK( gfx_get( &s_g, 2 + 5, 36 + 26 ) && !gfx_get( &s_g, 2 + 5, 63 ) );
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
	CHECK( count_on( &s_g ) == 0 );
	s_g.dirty = 0;
	gfx_clear( &s_g );
	CHECK( s_g.dirty == 0 );
	// A box over 3 pages: whole bytes in the middle page.
	gfx_fill( &s_g, 10, 5, 4, 14, true );
	CHECK( s_g.px[0][10] == 0xE0 && s_g.px[1][10] == 0xFF && s_g.px[2][13] == 0x07 );
	CHECK( count_on( &s_g ) == 56 );

	// Invert: all pixels of the box flip; twice gives the start.
	gfx_init( &s_g );
	gfx_text( &s_g, 0, 0, "A", true );
	gfx_invert( &s_g, 0, 0, 8, 8 );
	CHECK( s_g.px[0][0] == (uint8_t)~GLYPH_A[0] && s_g.px[0][7] == 0xFF && s_g.px[0][8] == 0 );
	gfx_invert( &s_g, 0, 0, 8, 8 );
	CHECK( memcmp( &s_g.px[0][0], GLYPH_A, 5 ) == 0 && s_g.px[0][7] == 0 );
	// Fill and invert are cut at the screen edge.
	gfx_fill( &s_g, 120, 60, 20, 20, true );
	CHECK( gfx_get( &s_g, 127, 63 ) && gfx_get( &s_g, 120, 60 ) && !gfx_get( &s_g, 119, 63 ) );
	gfx_invert( &s_g, 120, 60, 20, 20 );
	CHECK( !gfx_get( &s_g, 127, 63 ) && s_g.px[7][120] == 0 );

	// Rounded box: 3 pixels off at each corner, the rest on.
	gfx_init( &s_g );
	gfx_fill_round( &s_g, 10, 20, 30, 10 );
	CHECK( count_on( &s_g ) == 30 * 10 - 12 );
	CHECK( !gfx_get( &s_g, 10, 20 ) && !gfx_get( &s_g, 11, 20 ) && !gfx_get( &s_g, 10, 21 ) );
	CHECK( gfx_get( &s_g, 11, 21 ) && gfx_get( &s_g, 12, 20 ) && gfx_get( &s_g, 10, 22 ) );
	CHECK( !gfx_get( &s_g, 39, 20 ) && !gfx_get( &s_g, 38, 20 ) && !gfx_get( &s_g, 39, 21 ) );
	CHECK( !gfx_get( &s_g, 10, 29 ) && !gfx_get( &s_g, 11, 29 ) && !gfx_get( &s_g, 10, 28 ) );
	CHECK( !gfx_get( &s_g, 39, 29 ) && !gfx_get( &s_g, 38, 29 ) && !gfx_get( &s_g, 39, 28 ) );
	CHECK( gfx_get( &s_g, 38, 28 ) && !gfx_get( &s_g, 40, 25 ) && !gfx_get( &s_g, 25, 30 ) );
	// Full-width bar at the top (the scan heading): corners at the edges.
	gfx_init( &s_g );
	gfx_fill_round( &s_g, 0, 0, GFX_W, 10 );
	CHECK( count_on( &s_g ) == GFX_W * 10 - 12 && !gfx_get( &s_g, 127, 0 ) && gfx_get( &s_g, 127, 2 ) );
}

// gfx_text2() (2x) and gfx_pointer() (control panel D47).
static void test_gfx_text2_pointer( void )
{
	gfx_init( &s_g );
	gfx_text2( &s_g, 10, 5, "A", true );
	int bad = 0;
	for ( unsigned c = 0; c < 5; c++ )
		for ( unsigned r = 0; r < 8; r++ )
			for ( unsigned d = 0; d < 4; d++ )
				bad += gfx_get( &s_g, (uint8_t)( 10 + 2 * c + ( d & 1u ) ), (uint8_t)( 5 + 2 * r + ( d >> 1 ) ) ) !=
					( ( GLYPH_A[c] >> r ) & 1u );
	CHECK( bad == 0 && count_on( &s_g ) == 4 * 16 );
	CHECK( gfx_text2_w( "12.00V" ) == 72 && gfx_text2_w( "on" ) == 24 );
	// Advance 12, transparent off on a lit box.
	gfx_init( &s_g );
	gfx_fill( &s_g, 0, 0, 30, 16, true );
	gfx_text2( &s_g, 0, 0, " A", false );
	CHECK( count_on( &s_g ) == 30 * 16 - 4 * 16 && gfx_get( &s_g, 14, 0 ) && !gfx_get( &s_g, 16, 0 ) && !gfx_get( &s_g, 17, 1 ) );

	// Pointer: rows ymid-3..ymid+3 in column 0, one row in column 3.
	gfx_init( &s_g );
	gfx_pointer( &s_g, 0, 21 );
	CHECK( count_on( &s_g ) == 7 + 5 + 3 + 1 );
	CHECK( gfx_get( &s_g, 0, 18 ) && gfx_get( &s_g, 0, 24 ) && !gfx_get( &s_g, 0, 17 ) && !gfx_get( &s_g, 0, 25 ) );
	CHECK( gfx_get( &s_g, 1, 19 ) && !gfx_get( &s_g, 1, 18 ) && gfx_get( &s_g, 3, 21 ) && !gfx_get( &s_g, 3, 20 ) );
	CHECK( !gfx_get( &s_g, 4, 21 ) );
}

static void test_gfx_sync( void )
{
	// Sync copies the pixels and marks only the chunks whose bytes change.
	gfx_init( &s_g );
	gfx_init( &s_h );
	s_g.dirty = 0;
	gfx_sync( &s_g, &s_h );
	CHECK( s_g.dirty == 0 );
	gfx_text( &s_h, 70, 40, "A", true );
	s_h.dirty = 0; // not used by sync
	gfx_sync( &s_g, &s_h );
	CHECK( s_g.dirty == GFX_CHUNK_BIT( 5, 70 ) && memcmp( s_g.px, s_h.px, sizeof( s_g.px ) ) == 0 );
	// A redraw of the same pixels into a cleared back buffer: no chunk.
	memset( s_h.px, 0, sizeof( s_h.px ) );
	gfx_text( &s_h, 70, 40, "A", true );
	s_g.dirty = 0;
	gfx_sync( &s_g, &s_h );
	CHECK( s_g.dirty == 0 );
	// One pixel off in the A, one on at the last column: only their chunks.
	CHECK( gfx_get( &s_h, 70, 42 ) );
	gfx_fill( &s_h, 70, 42, 1, 1, false );
	gfx_fill( &s_h, 127, 63, 1, 1, true );
	gfx_sync( &s_g, &s_h );
	CHECK( s_g.dirty == ( GFX_CHUNK_BIT( 5, 70 ) | GFX_CHUNK_BIT( 7, 127 ) ) );
	CHECK( memcmp( s_g.px, s_h.px, sizeof( s_g.px ) ) == 0 );
}

int main( void )
{
	test_crc();
	test_out_ring();
	test_font();
	test_gfx_text();
	test_gfx_seg7();
	test_gfx_seg7_27();
	test_gfx_fill();
	test_gfx_sync();
	test_gfx_text2_pointer();
	return test_summary();
}
