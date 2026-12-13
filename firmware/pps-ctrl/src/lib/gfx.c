// Framebuffer for a 128x64 monochrome display. See gfx.h.

#include <string.h>

#include "lib/gfx.h"

// font_8x8.h (ch32fun extralibs, MIT licence, see ../ch32fun/LICENSE):
// 256 characters x 8 row bytes, MSB = left pixel. It is data only
// (control panel decision D24). It declares "const static", which
// -Wextra reports; the pinned header is not changed.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-declaration"
#include "font_8x8.h"
#pragma GCC diagnostic pop

// Op codes for one pixel.
#define PX_OFF 0
#define PX_ON  1
#define PX_INV 2

static void pixel( gfx_t *g, unsigned x, unsigned y, int op )
{
	if ( x >= GFX_W || y >= GFX_H )
		return;
	uint8_t *b = &g->px[y / 8u][x];
	uint8_t bit = (uint8_t)( 1u << ( y % 8u ) );
	uint8_t v = *b;
	if ( op == PX_ON )
		v |= bit;
	else if ( op == PX_OFF )
		v &= (uint8_t)~bit;
	else
		v ^= bit;
	if ( v != *b )
	{
		*b = v;
		g->dirty |= GFX_CHUNK_BIT( y / 8u, x );
	}
}

static void rect( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h, int op )
{
	for ( unsigned j = 0; j < h; j++ )
		for ( unsigned i = 0; i < w; i++ )
			pixel( g, x + i, y + j, op );
}

void gfx_init( gfx_t *g )
{
	memset( g->px, 0, sizeof( g->px ) );
	g->dirty = 0xFFFFFFFFu;
}

void gfx_clear( gfx_t *g )
{
	rect( g, 0, 0, GFX_W, GFX_H, PX_OFF );
}

void gfx_text( gfx_t *g, uint8_t x, uint8_t y, const char *s, uint8_t scale )
{
	if ( scale == 0 )
		return;
	unsigned cx = x;
	for ( ; *s; s++ )
	{
		if ( cx >= GFX_W )
			return;
		const unsigned char *glyph = &fontdata[(unsigned char)*s * 8u];
		for ( unsigned row = 0; row < 8u; row++ )
			for ( unsigned col = 0; col < 8u; col++ )
			{
				int op = ( glyph[row] & ( 0x80u >> col ) ) ? PX_ON : PX_OFF;
				for ( unsigned dy = 0; dy < scale; dy++ )
					for ( unsigned dx = 0; dx < scale; dx++ )
						pixel( g, cx + col * scale + dx, y + row * scale + dy, op );
			}
		cx += 8u * scale;
	}
}

void gfx_fill( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on )
{
	rect( g, x, y, w, h, on ? PX_ON : PX_OFF );
}

void gfx_invert( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h )
{
	rect( g, x, y, w, h, PX_INV );
}

bool gfx_get( const gfx_t *g, uint8_t x, uint8_t y )
{
	if ( x >= GFX_W || y >= GFX_H )
		return false;
	return ( g->px[y / 8u][x] >> ( y % 8u ) ) & 1u;
}
