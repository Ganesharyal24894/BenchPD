// Fast page erase and program of the CH32X035 code flash for the settings
// record (control panel D40, D42, D43). One page is 256 bytes (64 words).
// Page A = 0x0800F600, page B = 0x0800F700: the last two pages of the
// 62 KB code flash (the Makefile keeps the image below page A).
//
// The CPU can stall while the flash is busy (up to 3 ms for an erase).
// Main loop context only, never from an interrupt.

#ifndef FLASH_H
#define FLASH_H

#include <stdint.h>

#include "lib/flash_port.h"

#define FLASH_PAGE_A 0x0800F600u
#define FLASH_PAGE_B 0x0800F700u

// The flash port for settings_init().
extern const flash_port_t flash_port;

#endif
