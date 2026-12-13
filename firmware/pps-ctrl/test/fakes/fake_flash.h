// Host test only: 2 flash pages in RAM for the settings record (the
// flash port of board/flash.c).

#ifndef FAKE_FLASH_H
#define FAKE_FLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "lib/flash_port.h"

extern uint8_t fake_page[2][FLASH_PORT_PAGE_BYTES];
extern int fake_erases;   // erase count
extern int fake_programs; // program count
extern bool fake_tear;    // the next program does nothing (power loss after the erase)
extern int fake_flip;     // >= 0: the next program changes this byte of the page

extern const flash_port_t fake_flash_port;

void fake_flash_reset( void ); // both pages blank, counts 0

#endif
