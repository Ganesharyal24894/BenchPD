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

bool board_service_mode( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOA;
	funDigitalWrite( PA5, FUN_HIGH ); // OUTDR 1: pull-up
	funPinMode( PA5, GPIO_CFGLR_IN_PUPD );
	// Only a pin that stays low is a pressed knob: a pin that the pull-up
	// still charges must not look pressed.
	for ( int i = 0; i < 50; i++ )
	{
		Delay_Ms( 1 );
		if ( funDigitalRead( PA5 ) )
			return false;
	}
	return true;
}

void board_debug_pins_to_uart( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_AFIO | RCC_APB2Periph_GPIOC;
	// One read-modify-write (RM section 8.3.2): SW_CFG = 100 turns the SDI
	// pins off; USART3_RM = 01 puts TX on PC18 and RX on PC19.
	uint32_t v = AFIO->PCFR1;
	v &= ~( AFIO_PCFR1_SWJ_CFG | AFIO_PCFR1_USART3_REMAP );
	v |= AFIO_PCFR1_SWJ_CFG_DISABLE | AFIO_PCFR1_USART3_REMAP_0;
	AFIO->PCFR1 = v;
	// PC16-PC23 use CFGXR, 4 bits per pin (RM section 8.3.1.8);
	// funPinMode() reaches only CFGLR and CFGHR.
	GPIOC->OUTDR |= 1u << 19; // PC19 pull-up
	uint32_t c = GPIOC->CFGXR;
	c &= ~( ( 0xFu << ( 4 * ( 18 - 16 ) ) ) | ( 0xFu << ( 4 * ( 19 - 16 ) ) ) );
	c |= ( (uint32_t)GPIO_CFGLR_OUT_10Mhz_AF_PP << ( 4 * ( 18 - 16 ) ) ) |
		( (uint32_t)GPIO_CFGLR_IN_PUPD << ( 4 * ( 19 - 16 ) ) );
	GPIOC->CFGXR = c;
}
