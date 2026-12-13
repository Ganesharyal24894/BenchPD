// SSD1306 128x64 display on the bit-bang I2C bus (address 0x3C or 0x3D).
//
// The driver sends the dirty chunks of a framebuffer, one chunk per call,
// so the main loop is never held for long (control panel D15). A NACK or
// a missing display never stops the loop. Main loop context only.

#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "lib/gfx.h"

#define DISPLAY_RETRY_MS 2000u // init again after this time with no display

// Probe 0x3C, then 0x3D; send the init sequence. Call after i2c_init().
void display_init( uint32_t now );

// One step: send the next dirty chunk of g (GFX_CHUNK_COLS columns of one
// page), then return. The chunk bit is cleared before the send; a draw
// during the send sets it again, so the chunk goes again later. After an
// init all chunks of g are sent again. With no display: init again each
// DISPLAY_RETRY_MS, else do nothing.
void display_poll( gfx_t *g, uint32_t now );

// 7-bit address that answered, 0 = no display.
uint8_t display_addr( void );

#endif
