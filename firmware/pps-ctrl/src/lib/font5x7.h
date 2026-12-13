// Adafruit 5x7 text font: printable ASCII 32-126.
//
// 5 column bytes per character, bit 0 = top pixel (the SSD1306 page
// layout). A drawn character is 6 px wide: 5 glyph columns and 1 blank
// column. Bit 7 holds the descenders (g, j, p, q, y). Licence: font5x7.c.

#ifndef LIB_FONT5X7_H
#define LIB_FONT5X7_H

#include <stdint.h>

#define FONT5X7_FIRST   32 // ' '
#define FONT5X7_COUNT   95 // ' ' to '~'
#define FONT5X7_COLS    5  // glyph columns per character
#define FONT5X7_ADVANCE 6  // px per character (5 glyph + 1 blank column)
#define FONT5X7_ROWS    8  // pixel rows of a cell (7 + descender row)

extern const uint8_t font5x7[FONT5X7_COUNT * FONT5X7_COLS];

#endif
