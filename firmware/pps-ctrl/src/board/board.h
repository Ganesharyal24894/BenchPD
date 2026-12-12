// Board start-up helpers.

#ifndef BOARD_H
#define BOARD_H

#include <stdint.h>

// Read RCC_RSTSCKR of this boot, then clear the flags (RMVF) for the next
// boot. Call once, after SystemInit().
uint32_t board_take_reset_flags( void );

#endif
