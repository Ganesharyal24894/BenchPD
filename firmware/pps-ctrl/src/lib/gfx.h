// Framebuffer for a 128x64 monochrome display (SSD1306 layout).
//
// 8 pages of 128 column bytes; bit 0 of a byte is the top pixel of its
// page. A byte that changes marks its chunk dirty: one dirty bit for each
// GFX_CHUNK_COLS columns of one page. The display driver sends only dirty
// chunks. No hardware access here.

#ifndef LIB_GFX_H
#define LIB_GFX_H

#include <stdbool.h>
#include <stdint.h>

#define GFX_W 128
#define GFX_H 64
#define GFX_PAGES 8       // 8 pixel rows per page (SSD1306 layout)
#define GFX_CHUNK_COLS 32 // 4 chunks per page, 32 chunks in all
#define GFX_CHUNKS_PER_PAGE ( GFX_W / GFX_CHUNK_COLS )

typedef struct
{
	uint8_t px[GFX_PAGES][GFX_W]; // column bytes, bit 0 = top pixel
	uint32_t dirty;               // bit (page * 4 + x / 32): chunk changed
} gfx_t;

// Dirty bit of the chunk that holds column x of a page.
#define GFX_CHUNK_BIT( page, x ) ( 1u << ( (page) * GFX_CHUNKS_PER_PAGE + (x) / GFX_CHUNK_COLS ) )

void gfx_init( gfx_t *g );  // all off, all chunks dirty
void gfx_clear( gfx_t *g ); // all off; marks only changed chunks

// Draw s with font_8x8.h at (x, y) in pixels. scale 1 = 8x8 pixels per
// character, scale 2 = 16x16. The character cell is drawn opaque (the
// pixels between the strokes go off). Pixels outside the screen are cut.
void gfx_text( gfx_t *g, uint8_t x, uint8_t y, const char *s, uint8_t scale );

// Set (on) or clear a rectangle of w x h pixels at (x, y).
void gfx_fill( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on );

// Invert a rectangle of w x h pixels at (x, y).
void gfx_invert( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h );

// Pixel value; false outside the screen.
bool gfx_get( const gfx_t *g, uint8_t x, uint8_t y );

#endif
