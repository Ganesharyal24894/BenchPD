// Fast page erase and fast page program of the CH32X035 main flash
// (F6, RM sections 20.4.2 and 20.4.4-20.4.6).
//
// One page is 256 bytes. The CPU stalls while the flash is busy (U6). Do not
// call these functions from an interrupt (D23).

#ifndef FLASH_FAST_H
#define FLASH_FAST_H

#include <stdint.h>

// Erase one page. addr is the page start address (0x08xxxx00).
void flash_erase_page( uint32_t addr );

// Program one erased page with 64 words. addr is the page start address.
void flash_program_page( uint32_t addr, const uint32_t *words );

#endif
