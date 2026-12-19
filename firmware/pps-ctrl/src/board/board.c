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
	// Forced pressed so every boot keeps SDI on. The first flash of this
	// image still needs the knob. Later flashes do not.
	return true;
}

// Two flashes: 80 ms on, 80 ms off, 80 ms on, then off.
#define LED_ON_MS  80u
#define LED_OFF_MS 80u

static bool s_ledArm;
static bool s_ledRun;
static uint32_t s_ledT0;

void led_init( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOB;
	funPinMode( PB12, GPIO_CFGLR_OUT_10Mhz_PP );
	funDigitalWrite( PB12, FUN_LOW );
}

void led_ok( void )
{
	s_ledArm = true;
}

void led_step( uint32_t now )
{
	if ( s_ledArm )
	{
		s_ledArm = false;
		s_ledRun = true;
		s_ledT0 = now;
	}
	if ( !s_ledRun )
		return;
	uint32_t e = now - s_ledT0;
	bool on = e < LED_ON_MS || ( e >= LED_ON_MS + LED_OFF_MS && e < 2u * LED_ON_MS + LED_OFF_MS );
	funDigitalWrite( PB12, on ? FUN_HIGH : FUN_LOW );
	if ( e >= 2u * ( LED_ON_MS + LED_OFF_MS ) )
		s_ledRun = false;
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
