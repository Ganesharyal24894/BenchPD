// Framebuffer for a 128x64 monochrome display. See gfx.h.
//
// The 7-seg glyphs follow seg7_glyph() of the control panel canvas
// renderer (w 11, h 21, t 3, gap 2), in integer arithmetic.

#include <string.h>

#include "lib/font5x7.h"
#include "lib/gfx.h"

#define OP_OFF 0
#define OP_ON  1
#define OP_INV 2

// Apply op to the bits of mask in one column byte.
static void put( gfx_t *g, int page, int x, uint8_t mask, int op )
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

// Apply op to a column of up to 24 pixels: bit k of bits = row y + k.
static void column( gfx_t *g, int x, int y, uint32_t bits, int op )
{
	if ( x < 0 || x >= GFX_W || !bits )
		return;
	for ( int p = y / 8; p < GFX_PAGES && p * 8 < y + 24; p++ )
	{
		int s = y - p * 8;
		uint32_t m = s >= 0 ? bits << s : bits >> -s;
		if ( m & 0xFFu )
			put( g, p, x, (uint8_t)m, op );
	}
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
	box( g, 0, 0, GFX_W, GFX_H, OP_OFF );
}

void gfx_text( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on )
{
	int cx = x;
	for ( ; *s && cx < GFX_W; s++, cx += FONT5X7_ADVANCE )
	{
		unsigned c = (unsigned char)*s;
		if ( c < FONT5X7_FIRST || c >= FONT5X7_FIRST + FONT5X7_COUNT )
			continue;
		const uint8_t *glyph = &font5x7[( c - FONT5X7_FIRST ) * FONT5X7_COLS];
		for ( int i = 0; i < FONT5X7_COLS; i++ )
			column( g, cx + i, y, glyph[i], on ? OP_ON : OP_OFF );
	}
}

uint8_t gfx_text_w( const char *s )
{
	return (uint8_t)( strlen( s ) * FONT5X7_ADVANCE );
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

// Pixel columns of one 7-seg glyph (bit y = row y). Returns the advance.
static int seg7_glyph( char c, uint32_t col[GFX_SEG7_W] )
{
	// Geometry for w 11, h 21, t 3: cross offsets -1..1, left centre
	// column 1, right centre column 9, rows a 1, g 10, d 19.
	const int xl = 1, xr = 9, ya = 1, yg = 10, yd = 19;
	memset( col, 0, sizeof( uint32_t ) * GFX_SEG7_W );
	uint8_t segs = seg7_segs( c );
	if ( segs )
	{
		for ( int s = 0; s < 7; s++ )
		{
			if ( !( segs & ( 1u << s ) ) )
				continue;
			for ( int d = -1; d <= 1; d++ )
			{
				int ad = d < 0 ? -d : d;
				if ( s == 0 || s == 3 || s == 6 )
				{
					// a, d, g: horizontal, bevelled ends.
					int cy = s == 0 ? ya : s == 6 ? yg : yd;
					for ( int x = xl + 1 + ad; x < xr - ad; x++ )
						col[x] |= 1u << ( cy + d );
				}
				else
				{
					// b, c, e, f: vertical, bevelled ends.
					int cx = ( s == 4 || s == 5 ) ? xl : xr;
					int ys = ( s == 1 || s == 5 ) ? ya : yg;
					int ye = ( s == 1 || s == 5 ) ? yg : yd;
					for ( int y = ys + 1 + ad; y < ye - ad; y++ )
						col[cx + d] |= 1u << y;
				}
			}
		}
		return GFX_SEG7_ADV;
	}
	if ( c == '.' )
	{
		for ( int x = 1; x <= 3; x++ )
			col[x] = 0x7u << ( GFX_SEG7_H - 3 );
		return GFX_SEG7_DOT;
	}
	if ( c == 'V' )
	{
		// Two 3 px strokes, slope 1/5: centre columns 1 + (y + 2) / 5 and
		// 9 - (y + 2) / 5 (the rounding of the renderer, no ties).
		for ( int y = 0; y < GFX_SEG7_H; y++ )
		{
			int cl = 1 + ( y + 2 ) / 5, cr = 9 - ( y + 2 ) / 5;
			for ( int d = -1; d <= 1; d++ )
			{
				col[cl + d] |= 1u << y;
				col[cr + d] |= 1u << y;
			}
		}
	}
	return GFX_SEG7_ADV;
}

void gfx_seg7( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on )
{
	int cx = x;
	uint32_t col[GFX_SEG7_W];
	for ( ; *s && cx < GFX_W; s++ )
	{
		int adv = seg7_glyph( *s, col );
		for ( int i = 0; i < GFX_SEG7_W; i++ )
			column( g, cx + i, y, col[i], on ? OP_ON : OP_OFF );
		cx += adv;
	}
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
	for ( int p = 0; p < GFX_PAGES; p++ )
		for ( int x = 0; x < GFX_W; x++ )
			if ( dst->px[p][x] != src->px[p][x] )
			{
				dst->px[p][x] = src->px[p][x];
				dst->dirty |= GFX_CHUNK_BIT( (unsigned)p, (unsigned)x );
			}
}

bool gfx_get( const gfx_t *g, uint8_t x, uint8_t y )
{
	if ( x >= GFX_W || y >= GFX_H )
		return false;
	return ( g->px[y / 8u][x] >> ( y % 8u ) ) & 1u;
}
