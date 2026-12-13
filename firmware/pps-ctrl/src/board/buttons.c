// Raw read of the two buttons. See buttons.h.

#include "ch32fun.h"

#include "board/buttons.h"

#define PIN_FWD  PA5
#define PIN_BACK PA0

void buttons_init( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOA;
	// Input with pull-up: mode IN_PUPD and OUTDR 1.
	funDigitalWrite( PIN_FWD, FUN_HIGH );
	funDigitalWrite( PIN_BACK, FUN_HIGH );
	funPinMode( PIN_FWD, GPIO_CFGLR_IN_PUPD );
	funPinMode( PIN_BACK, GPIO_CFGLR_IN_PUPD );
	Delay_Us( 10 ); // the pull-ups charge the pins
}

uint8_t buttons_raw( void )
{
	uint8_t r = 0;
	if ( !funDigitalRead( PIN_FWD ) )
		r |= BTN_FWD;
	if ( !funDigitalRead( PIN_BACK ) )
		r |= BTN_BACK;
	return r;
}
