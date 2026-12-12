// Host test only: a RAM copy of the log area and test controls.

#ifndef HOST_FLASH_H
#define HOST_FLASH_H

#include <stdint.h>

// Pointer to the byte at flash address addr (log area only).
const uint8_t *host_flash_ptr( uint32_t addr );

// Fill the full log area with one 32-bit value (the erased value under test).
void host_flash_fill( uint32_t value );

// Value that flash_erase_page() writes in each word.
extern uint32_t host_erased_word;

// If not 0, the next flash_program_page() changes one byte (write error test).
extern int host_fail_next_program;

// Number of cdc_printf() lines that were longer than the firmware buffer.
extern int host_truncated;

// Write raw bytes into the log area (torn write test).
void host_flash_poke( uint32_t addr, const void *data, uint32_t len );

// Text that the cdc_* functions wrote since the last host_out_clear().
extern char host_out[];
void host_out_clear( void );

#endif
