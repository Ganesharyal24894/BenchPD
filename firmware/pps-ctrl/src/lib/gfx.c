// Framebuffer for a 128x64 monochrome display. See gfx.h.
//
// The 7-seg glyphs follow seg7_glyph() of the control panel canvas
// renderer (w 11, h 21, t 3, gap 2), in integer arithmetic.

#include <stddef.h>
#include <string.h>

#include "lib/font5x7.h"
#include "lib/gfx.h"

#define OP_OFF 0
#define OP_ON  1
#define OP_INV 2

// 4 framebuffer bytes at a time (clear, sync). may_alias: the bytes are
// read and written through this type.
typedef uint32_t __attribute__( ( may_alias ) ) word_t;
#define CHUNK_WORDS ( GFX_CHUNK_COLS / 4 )
// The word access needs px 4-byte aligned and the rows and chunks whole
// words.
_Static_assert( offsetof( gfx_t, px ) % 4 == 0, "px must start on a 4-byte edge" );
_Static_assert( _Alignof( gfx_t ) >= 4, "gfx_t must be 4-byte aligned" );
_Static_assert( GFX_W % 4 == 0 && GFX_CHUNK_COLS % 4 == 0, "rows and chunks must be whole words" );

// Apply op to the bits of mask in one column byte.
static inline __attribute__( ( always_inline ) ) void put( gfx_t *g, int page, int x, uint8_t mask, int op )
{
	uint8_t *b = &g->px[page][x];
	uint8_t v = *b;
	if ( op == OP_ON )
		v |= mask;
	else if ( op == OP_OFF )
		v &= (uint8_t)~mask;
	else
		v ^= mask;
	if ( v != *b )
	{
		*b = v;
		g->dirty |= GFX_CHUNK_BIT( (unsigned)page, (unsigned)x );
	}
}

// Apply op to a column of up to 24 pixels: bit k of bits = row y + k
// (y >= 0). One column byte per page that the column covers.
static void column( gfx_t *g, int x, int y, uint32_t bits, int op )
{
	if ( x < 0 || x >= GFX_W )
		return;
	uint32_t m = bits << ( y & 7 );
	for ( int p = y >> 3; m && p < GFX_PAGES; p++, m >>= 8 )
		if ( m & 0xFFu )
			put( g, p, x, (uint8_t)m, op );
}

// Apply op to a box, whole bytes per page where the box covers them.
static void box( gfx_t *g, int x, int y, int w, int h, int op )
{
	int x0 = x < 0 ? 0 : x, x1 = x + w > GFX_W ? GFX_W : x + w;
	int y0 = y < 0 ? 0 : y, y1 = y + h > GFX_H ? GFX_H : y + h;
	if ( x0 >= x1 || y0 >= y1 )
		return;
	for ( int p = y0 / 8; p * 8 < y1; p++ )
	{
		int lo = y0 > p * 8 ? y0 - p * 8 : 0;
		int hi = y1 < p * 8 + 8 ? y1 - p * 8 : 8;
		uint8_t mask = (uint8_t)( ( ( 1u << ( hi - lo ) ) - 1u ) << lo );
		for ( int i = x0; i < x1; i++ )
			put( g, p, i, mask, op );
	}
}

void gfx_init( gfx_t *g )
{
	memset( g->px, 0, sizeof( g->px ) );
	g->dirty = 0xFFFFFFFFu;
}

void gfx_clear( gfx_t *g )
{
	// 4 bytes at a time; a chunk is marked only if it had a lit pixel.
	for ( unsigned p = 0; p < GFX_PAGES; p++ )
		for ( unsigned c = 0; c < GFX_CHUNKS_PER_PAGE; c++ )
		{
			word_t *w = (word_t *)&g->px[p][c * GFX_CHUNK_COLS];
			uint32_t any = 0;
			for ( unsigned i = 0; i < CHUNK_WORDS; i++ )
			{
				any |= w[i];
				w[i] = 0;
			}
			if ( any )
				g->dirty |= 1u << ( p * GFX_CHUNKS_PER_PAGE + c );
		}
}

void gfx_text( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on )
{
	// A glyph column byte covers page y / 8 and, when y is not on a page
	// edge, the next page.
	int op = on ? OP_ON : OP_OFF;
	int p = y >> 3, sh = y & 7;
	bool two = sh && p + 1 < GFX_PAGES;
	if ( p >= GFX_PAGES )
		return;
	int cx = x;
	for ( ; *s && cx < GFX_W; s++, cx += FONT5X7_ADVANCE )
	{
		unsigned c = (unsigned char)*s;
		if ( c < FONT5X7_FIRST || c >= FONT5X7_FIRST + FONT5X7_COUNT )
			continue;
		const uint8_t *glyph = &font5x7[( c - FONT5X7_FIRST ) * FONT5X7_COLS];
		for ( int i = 0; i < FONT5X7_COLS && cx + i < GFX_W; i++ )
		{
			unsigned m = (unsigned)glyph[i] << sh;
			if ( m & 0xFFu )
				put( g, p, cx + i, (uint8_t)m, op );
			if ( two && ( m >> 8 ) )
				put( g, p + 1, cx + i, (uint8_t)( m >> 8 ), op );
		}
	}
}

uint8_t gfx_text_w( const char *s )
{
	return (uint8_t)( strlen( s ) * FONT5X7_ADVANCE );
}

void gfx_text2( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on )
{
	int op = on ? OP_ON : OP_OFF;
	int cx = x;
	for ( ; *s && cx < GFX_W; s++, cx += 2 * FONT5X7_ADVANCE )
	{
		unsigned c = (unsigned char)*s;
		if ( c < FONT5X7_FIRST || c >= FONT5X7_FIRST + FONT5X7_COUNT )
			continue;
		const uint8_t *glyph = &font5x7[( c - FONT5X7_FIRST ) * FONT5X7_COLS];
		for ( int i = 0; i < FONT5X7_COLS; i++ )
		{
			// Each row bit becomes 2 rows.
			uint32_t b = glyph[i], m = 0;
			for ( int r = 0; r < 8; r++ )
				if ( b & ( 1u << r ) )
					m |= 3u << ( 2 * r );
			column( g, cx + 2 * i, y, m, op );
			column( g, cx + 2 * i + 1, y, m, op );
		}
	}
}

uint8_t gfx_text2_w( const char *s )
{
	return (uint8_t)( 2u * gfx_text_w( s ) );
}

void gfx_pointer( gfx_t *g, uint8_t x, uint8_t ymid )
{
	// Column i has the rows ymid - (3 - i) .. ymid + (3 - i).
	for ( int i = 0; i < 4; i++ )
		box( g, x + i, ymid - ( 3 - i ), 1, 2 * ( 3 - i ) + 1, OP_ON );
}

// Segments a-g as bits 0-6 (a top, b top right, c bottom right, d bottom,
// e bottom left, f top left, g middle). 0: not a segment character.
static uint8_t seg7_segs( char c )
{
	static const uint8_t digits[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
	if ( c >= '0' && c <= '9' )
		return digits[c - '0'];
	if ( c == 'A' )
		return 0x77;
	return 0;
}

// Horizontal segment (a, g, d) with its centre row cy: columns 2-8, 3 rows
// thick, bevelled ends (column x has the rows cy - k .. cy + k, k = the
// lower of 1, x - 2 and 8 - x).
static void seg_h( uint32_t col[GFX_SEG7_W], int cy )
{
	for ( int x = 2; x <= 8; x++ )
	{
		int k = x - 2 < 8 - x ? x - 2 : 8 - x;
		if ( k > 1 )
			k = 1;
		col[x] |= ( ( 1u << ( 2 * k + 1 ) ) - 1u ) << ( cy - k );
	}
}

// Vertical segment (b, c, e, f) with its centre column cx, rows ys + 1 ..
// ye - 1, bevelled ends (column cx + d has the rows ys + 1 + |d| ..
// ye - 1 - |d|).
static void seg_v( uint32_t col[GFX_SEG7_W], int cx, int ys, int ye )
{
	for ( int d = -1; d <= 1; d++ )
	{
		int ad = d < 0 ? -d : d;
		col[cx + d] |= ( 1u << ( ye - ad ) ) - ( 1u << ( ys + 1 + ad ) );
	}
}

// Pixel columns of one 7-seg glyph of height h (bit y = row y). Returns
// the advance.
static int seg7_glyph( char c, uint32_t col[GFX_SEG7_W], int h )
{
	// Geometry for w 11, t 3: cross offsets -1..1, left centre column 1,
	// right centre column 9, rows a 1, g h / 2, d h - 2 (h 21: 10, 19).
	const int xl = 1, xr = 9, ya = 1, yg = h / 2, yd = h - 2;
	for ( int i = 0; i < GFX_SEG7_W; i++ )
		col[i] = 0;
	uint8_t segs = seg7_segs( c );
	if ( segs )
	{
		if ( segs & 0x01u )
			seg_h( col, ya ); // a
		if ( segs & 0x02u )
			seg_v( col, xr, ya, yg ); // b
		if ( segs & 0x04u )
			seg_v( col, xr, yg, yd ); // c
		if ( segs & 0x08u )
			seg_h( col, yd ); // d
		if ( segs & 0x10u )
			seg_v( col, xl, yg, yd ); // e
		if ( segs & 0x20u )
			seg_v( col, xl, ya, yg ); // f
		if ( segs & 0x40u )
			seg_h( col, yg ); // g
		return GFX_SEG7_ADV;
	}
	if ( c == '.' )
	{
		for ( int x = 1; x <= 3; x++ )
			col[x] = 0x7u << ( h - 3 );
		return GFX_SEG7_DOT;
	}
	if ( c == 'V' )
	{
		// Two 3 px strokes, slope 4 / (h - 1): centre columns 1 + k and
		// 9 - k with k = rint( 4y / (h - 1) ) = (8y + h - 1) / (2h - 2)
		// (the rounding of the renderer; 8y + h - 1 is odd, so no ties).
		for ( int y = 0; y < h; y++ )
		{
			int k = ( 8 * y + h - 1 ) / ( 2 * h - 2 );
			int cl = 1 + k, cr = 9 - k;
			for ( int d = -1; d <= 1; d++ )
			{
				col[cl + d] |= 1u << y;
				col[cr + d] |= 1u << y;
			}
		}
	}
	return GFX_SEG7_ADV;
}

void gfx_seg7_h( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on, uint8_t h )
{
	int cx = x;
	uint32_t col[GFX_SEG7_W];
	for ( ; *s && cx < GFX_W; s++ )
	{
		int adv = seg7_glyph( *s, col, h );
		for ( int i = 0; i < GFX_SEG7_W; i++ )
		{
			// column() shifts the bits by up to 7 rows in 32 bits: a glyph
			// taller than 25 rows goes in two halves.
			if ( h <= 25u )
				column( g, cx + i, y, col[i], on ? OP_ON : OP_OFF );
			else
			{
				column( g, cx + i, y, col[i] & 0xFFFFu, on ? OP_ON : OP_OFF );
				column( g, cx + i, y + 16, col[i] >> 16, on ? OP_ON : OP_OFF );
			}
		}
		cx += adv;
	}
}

void gfx_seg7( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on )
{
	gfx_seg7_h( g, x, y, s, on, GFX_SEG7_H );
}

uint8_t gfx_seg7_w( const char *s )
{
	unsigned w = 0;
	for ( ; *s; s++ )
		w += *s == '.' ? GFX_SEG7_DOT : GFX_SEG7_ADV;
	return (uint8_t)w;
}

void gfx_fill( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on )
{
	box( g, x, y, w, h, on ? OP_ON : OP_OFF );
}

void gfx_pixel( gfx_t *g, int x, int y, bool on )
{
	if ( (unsigned)x >= GFX_W || (unsigned)y >= GFX_H )
		return;
	put( g, y >> 3, x, (uint8_t)( 1u << ( y & 7 ) ), on ? OP_ON : OP_OFF );
}

void gfx_fill_round( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h )
{
	box( g, x, y, w, h, OP_ON );
	// Radius 2: the corner pixel and its 2 neighbours on the edges.
	int l = x, r = x + w - 1, t = y, b = y + h - 1;
	static const int8_t c[3][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 } };
	for ( int k = 0; k < 3; k++ )
	{
		int dx = c[k][0], dy = c[k][1];
		box( g, l + dx, t + dy, 1, 1, OP_OFF );
		box( g, r - dx, t + dy, 1, 1, OP_OFF );
		box( g, l + dx, b - dy, 1, 1, OP_OFF );
		box( g, r - dx, b - dy, 1, 1, OP_OFF );
	}
}

void gfx_invert( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h )
{
	box( g, x, y, w, h, OP_INV );
}

void gfx_sync( gfx_t *dst, const gfx_t *src )
{
	// 4 bytes at a time; a chunk is marked only if a byte changes.
	for ( unsigned p = 0; p < GFX_PAGES; p++ )
		for ( unsigned c = 0; c < GFX_CHUNKS_PER_PAGE; c++ )
		{
			word_t *d = (word_t *)&dst->px[p][c * GFX_CHUNK_COLS];
			const word_t *s = (const word_t *)&src->px[p][c * GFX_CHUNK_COLS];
			uint32_t diff = 0;
			for ( unsigned i = 0; i < CHUNK_WORDS; i++ )
			{
				diff |= d[i] ^ s[i];
				d[i] = s[i];
			}
			if ( diff )
				dst->dirty |= 1u << ( p * GFX_CHUNKS_PER_PAGE + c );
		}
}

bool gfx_get( const gfx_t *g, uint8_t x, uint8_t y )
{
	if ( x >= GFX_W || y >= GFX_H )
		return false;
	return ( g->px[y / 8u][x] >> ( y % 8u ) ) & 1u;
}
