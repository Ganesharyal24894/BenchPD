// Rotary encoder on TIM2. See encoder.h.
//
// RM = CH32X035RM V2.0. TIM2 is an advanced-control timer with encoder
// mode (RM 12.1); TIM3 has none (RM 13.2.2). No other file uses TIM2.
//
// Pins: TIM2_RM = 000 is the reset value and puts CH1 on PA0 and CH2 on
// PA1 (RM 8.3.2.1), so this file does not write AFIO_PCFR1.
// board_debug_pins_to_uart() keeps these bits. The comparators CMP1 and
// CMP2 can also drive TIM2_CH1 and TIM2_CH2 (RM 17.2.3); they are off
// after reset (OPA_CTLR2 EN1 = EN2 = 0) and the firmware never turns them
// on.

#include "ch32fun.h"

#include "board/encoder.h"

#define PIN_A  PA0
#define PIN_B  PA1
#define PIN_SW PA5

// Count modulo 4 for the levels of A and B now (RM table 12-1, counting on
// both inputs: A leads B when the counter goes up).
static uint16_t phase( void )
{
	static const uint8_t p[4] = { 0, 1, 3, 2 }; // index: A + 2 x B
	uint32_t in = GPIOA->INDR; // both pins in one read
	return p[( in >> ( PIN_A & 15 ) & 1u ) | ( in >> ( PIN_B & 15 ) & 1u ) << 1];
}

void encoder_init( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOA;
	RCC->APB1PCENR |= RCC_APB1Periph_TIM2;
	// Input with pull-up: mode IN_PUPD and OUTDR 1. An alternate function
	// input uses a normal input mode (RM 8.2.4).
	funDigitalWrite( PIN_A, FUN_HIGH );
	funDigitalWrite( PIN_B, FUN_HIGH );
	funDigitalWrite( PIN_SW, FUN_HIGH );
	funPinMode( PIN_A, GPIO_CFGLR_IN_PUPD );
	funPinMode( PIN_B, GPIO_CFGLR_IN_PUPD );
	funPinMode( PIN_SW, GPIO_CFGLR_IN_PUPD );
	// The pull-ups charge the pins. The knob can rest with both contacts
	// closed, so a wait for a high level has no meaning. On the bench a pin
	// went from low to high in 30 us or less (control panel D67).
	Delay_Ms( 1 );

	// Channels off: CCxS is writable only then (RM 12.4.7). Not inverted.
	TIM2->CCER = 0;
	// CC1S = 01, CC2S = 01: IC1 on TI1, IC2 on TI2. IC1F = IC2F = 1111:
	// sampling at fDTS / 32, N = 8 (RM 12.4.7). With CKD = 10, fDTS = 48 MHz
	// / 4 (RM 12.4.1), so a level must stay for about 21 us. This removes
	// short spikes only. Contact bounce is longer: it counts up and down
	// again, and keys.c has the hysteresis for it.
	TIM2->CHCTLR1 = TIM_CC1S_0 | TIM_CC2S_0 | TIM_IC1F | TIM_IC2F;
	// SMS = 011: encoder mode 3, count on the edges of both inputs (RM
	// 12.3.10, 12.4.3).
	TIM2->SMCFGR = TIM_SMS_0 | TIM_SMS_1;
	TIM2->PSC = 0;         // each edge counts
	TIM2->ATRLR = 0xFFFFu; // full 16-bit range (RM 12.4.12)
	TIM2->CTLR1 = ( TIM2->CTLR1 & (uint16_t)~( TIM_CKD_0 | TIM_CKD_1 ) ) | TIM_CKD_1;
	TIM2->CTLR1 |= TIM_CEN; // encoder mode needs CEN (RM 12.4.1)
	Delay_Us( 100 );        // the filters take the pin levels
	// Give the counter the phase of A and B. Again if an edge came at the
	// same time.
	for ( int i = 0; i < 10; i++ )
	{
		uint16_t ph = phase();
		TIM2->CNT = ph;
		Delay_Us( 50 ); // more than the filter time
		if ( phase() == ph && TIM2->CNT == ph )
			break;
	}
}

uint16_t encoder_count( void )
{
	return TIM2->CNT;
}

bool encoder_down( void )
{
	return !funDigitalRead( PIN_SW );
}
