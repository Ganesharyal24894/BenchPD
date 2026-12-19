// Framebuffer for a 128x64 monochrome display (SSD1306 layout).
//
// 8 pages of 128 column bytes; bit 0 of a byte is the top pixel of its
// page. A byte that changes marks its chunk dirty: one dirty bit for each
// GFX_CHUNK_COLS columns of one page. The display driver sends only dirty
// chunks. No hardware access here. Integer arithmetic only.
//
// Text: Adafruit 5x7 (font5x7.h). Digits: 7-seg 11x21 with 3 px segments.
// Both are transparent: they write only the glyph pixels, on or off.
// Pixels outside the screen are cut.

#ifndef LIB_GFX_H
#define LIB_GFX_H

#include <stdbool.h>
#include <stdint.h>

#define GFX_W 128
#define GFX_H 64
#define GFX_PAGES 8       // 8 pixel rows per page (SSD1306 layout)
#define GFX_CHUNK_COLS 32 // 4 chunks per page, 32 chunks in all
#define GFX_CHUNKS_PER_PAGE ( GFX_W / GFX_CHUNK_COLS )

// 7-seg glyph size.
#define GFX_SEG7_W   11
#define GFX_SEG7_H   21
#define GFX_SEG7_H27 27 // the tall form of the full-screen home (D58)
#define GFX_SEG7_ADV 13 // digit, A, V, unknown character
#define GFX_SEG7_DOT 5  // '.'

typedef struct
{
	uint8_t px[GFX_PAGES][GFX_W]; // column bytes, bit 0 = top pixel
	uint32_t dirty;               // bit (page * 4 + x / 32): chunk changed
} gfx_t;

// Dirty bit of the chunk that holds column x of a page.
#define GFX_CHUNK_BIT( page, x ) ( 1u << ( (page) * GFX_CHUNKS_PER_PAGE + (x) / GFX_CHUNK_COLS ) )

void gfx_init( gfx_t *g );  // all off, all chunks dirty
void gfx_clear( gfx_t *g ); // all off; marks only changed chunks

// Draw s with the 5x7 font at (x, y), y = top row of the 8-row cell.
// Advance 6 px. A character outside 32-126 draws nothing and advances
// 6 px.
void gfx_text( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on );
uint8_t gfx_text_w( const char *s ); // 6 x characters

// The same at 2x (each pixel 2 x 2): advance 12 px (control panel D47).
void gfx_text2( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on );
uint8_t gfx_text2_w( const char *s ); // 12 x characters

// Focus pointer: a solid triangle 4 px wide and 7 px tall, tip to the
// right, rows ymid - 3 .. ymid + 3 (control panel D45, D47).
void gfx_pointer( gfx_t *g, uint8_t x, uint8_t ymid );

// Draw s with the 7-seg font: 0-9, A, V and '.'. Advance 13 px (5 for
// '.'); another character draws nothing and advances 13 px.
void gfx_seg7( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on );
// The same with the height h (GFX_SEG7_H or GFX_SEG7_H27; width,
// segment thickness and advances stay): rows a 1, g h / 2, d h - 2.
void gfx_seg7_h( gfx_t *g, uint8_t x, uint8_t y, const char *s, bool on, uint8_t h );
uint8_t gfx_seg7_w( const char *s ); // sum of the advances

// Set (on) or clear a box of w x h pixels at (x, y).
void gfx_fill( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on );

// Set or clear one pixel. A pixel outside the screen is cut.
void gfx_pixel( gfx_t *g, int x, int y, bool on );

// Set a box with radius-2 corners: 3 pixels stay off at each corner.
void gfx_fill_round( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h );

// Invert a box of w x h pixels at (x, y).
void gfx_invert( gfx_t *g, uint8_t x, uint8_t y, uint8_t w, uint8_t h );

// Copy the pixels of src into dst; mark only the chunks of dst whose
// bytes change. src->dirty is not used.
void gfx_sync( gfx_t *dst, const gfx_t *src );

// Pixel value; false outside the screen.
bool gfx_get( const gfx_t *g, uint8_t x, uint8_t y );

#endif
