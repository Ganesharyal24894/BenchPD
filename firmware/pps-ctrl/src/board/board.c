// Board start-up helpers. See board.h.

#include "ch32fun.h"

#include "board/board.h"

uint32_t board_take_reset_flags( void )
{
	// Reset flags of this boot (RM section 3.4.8, plan.md F7). Keep them,
	// then clear them for the next boot (RMVF, as in pd-detect main.c).
	uint32_t resetFlags = RCC->RSTSCKR;
	RCC->RSTSCKR |= RCC_RMVF;
	return resetFlags;
}
