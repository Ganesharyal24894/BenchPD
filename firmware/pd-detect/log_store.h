// Flash log store (plan section S4; decisions D20, D22, D23, D24).
//
// - Log area: 0x08008000-0x0800F7FF, 120 pages of 256 bytes. With LOG_TEST=1
//   the log has 4 pages only.
// - One entry per page. Append only: never wrap, never overwrite.
// - At boot, log_init() reads all pages. It finds the highest valid sequence
//   number, the next free page (the page after the last valid entry) and the
//   loop cap state.
// - Only log_erase_all() erases the log area.

#ifndef LOG_STORE_H
#define LOG_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "log_format.h"

#define LOG_START 0x08008000u
#if defined( LOG_TEST ) && LOG_TEST
#define LOG_PAGES 4u
#else
#define LOG_PAGES 120u
#endif
#define LOG_END ( LOG_START + LOG_PAGES * LOG_PAGE_SIZE - 1u )

// Loop cap (D24): number of last records with a boot entry and no capture
// entry that stops the next boot entry.
#define LOG_LOOP_CAP_RECORDS 8u

// Read all pages and set the state.
void log_init( void );

// Return the address of page index i (0 .. LOG_PAGES-1).
uint32_t log_page_addr( uint32_t i );

// Return the entry in page i if the magic and the CRC are valid, else NULL.
const log_page_t *log_entry( uint32_t i );

// Sequence number for the next record: the highest valid number + 1.
uint32_t log_next_seq( void );

// Number of pages up to and with the last valid entry. Pages from this index
// on are free.
uint32_t log_used_pages( void );
uint32_t log_free_pages( void );
uint32_t log_write_errors( void );
bool log_full( void );
bool log_loop_cap_active( void );

// Complete the header of page (magic, version, kind, seq, CRC), then erase
// and program the next free page. Read back and compare after the program.
// Return 0 if the entry is written, -1 if the log is full, -2 on a write
// error (the page does not hold the entry; the write error count goes up).
int log_append( log_page_t *page, uint8_t kind, uint32_t seq );

// Erase all log pages, one page at a time. The USB interrupt runs between the
// pages. Return the number of erased pages.
uint32_t log_erase_all( void );

#endif
