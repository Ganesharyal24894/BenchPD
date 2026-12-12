// Listen-only PD capture. See pd_listen.h.
//
// Based on USBPD_Init(), GetActiveCCLine(), SwitchRXMode() and the interrupt
// handler of ch32fun examples_x035/usbpd_sink/usbpd.h (2025-06-21 Bogdan
// Ionescu, MIT licence, see ../ch32fun/LICENSE), with these changes:
// - No transmit code. The interrupt handler only copies the message.
// - PC14/PC15 are floating inputs (D10).
// - PHY at 3.3 V and high-threshold input (F2).
// - Attach at 0.22 V and Rp class counts (D9), as in WCH EVT PD_Detect().
// - DMA buffer of 512 bytes (D11).
// - Writes to PORT_CC1/2 change only the comparator level bits 7:5 (F2).

#include "ch32fun.h"
#include <string.h>

#include "pd_capture.h"
#include "pd_listen.h"

#define TICKS_PER_US ( FUNCONF_SYSTEM_CORE_CLOCK / 1000000u )
#define RING_SLOTS   8u

typedef enum
{
	ST_ATTACH,
	ST_RECEIVE,
	ST_DONE,
} state_e;

// DMA receive buffer (D11). The DMA has no length limit and a packet can have
// up to 510 bytes (F5).
static __attribute__( ( aligned( 4 ) ) ) uint8_t s_dmaBuf[512];

// RAM ring. The interrupt handler writes at s_head, the main loop reads at
// s_tail.
static pd_rx_t s_ring[RING_SLOTS];
static volatile uint8_t s_head;
static volatile uint8_t s_tail;

// Counts of the interrupt handler.
static volatile uint16_t s_overruns;
static volatile uint16_t s_hardResets;
static volatile uint16_t s_cableResets;
static volatile uint16_t s_bufErrors;

static uint32_t s_t0;
static state_e s_state;
static uint32_t s_lastPollUs;
static uint8_t s_lastLine;
static uint8_t s_sameCount;
static bool s_attached;

void pd_time_init( uint32_t t0 )
{
	s_t0 = t0;
}

uint32_t pd_time_us( void )
{
	return ( SysTick->CNTL - s_t0 ) / TICKS_PER_US;
}

// Start (or start again) the receiver. The transmit enable bit stays 0.
static void rx_start( void )
{
	USBPD->BMC_CLK_CNT = UPD_TMR_RX;
	USBPD->CONTROL = ( USBPD->CONTROL & ~PD_TX_EN ) | BMC_START;
}

// Set the comparator level of one CC port and read the comparator output.
static bool cc_above( volatile uint16_t *port, uint16_t level )
{
	*port = ( *port & ~CC_CMP_MASK ) | level;
	Delay_Us( 2 );
	return ( *port & PA_CC_AI ) != 0;
}

static uint8_t attach_line( void )
{
	bool cc1 = cc_above( &USBPD->PORT_CC1, CC_CMP_22 );
	bool cc2 = cc_above( &USBPD->PORT_CC2, CC_CMP_22 );
	if ( cc1 && cc2 )
		return CAP_CC_BOTH;
	if ( cc1 )
		return CAP_CC1;
	if ( cc2 )
		return CAP_CC2;
	return CAP_CC_NONE;
}

// Count the Rp class of the active line (D9).
static void sample_rp( log_capture_t *c, volatile uint16_t *port )
{
	for ( uint32_t i = 0; i < PD_RP_SAMPLES; i++ )
	{
		uint8_t cls = RP_NONE;
		if ( cc_above( port, CC_CMP_22 ) )
		{
			cls = RP_DEFAULT;
			if ( cc_above( port, CC_CMP_66 ) )
			{
				cls = RP_1A5;
				if ( cc_above( port, CC_CMP_123 ) )
					cls = RP_3A0;
			}
		}
		c->rpCount[cls]++;
		Delay_Us( 100 );
	}
}

void USBPD_IRQHandler( void ) INTERRUPT_DECORATOR;
void USBPD_IRQHandler( void )
{
	// No print, no flash, no decode here.
	uint8_t st = USBPD->STATUS;

	if ( st & IF_RX_ACT )
	{
		uint8_t aux = st & BMC_AUX_MASK;
		uint16_t count = USBPD->BMC_BYTE_CNT;
		uint8_t head = s_head;
		if ( (uint8_t)( head - s_tail ) < RING_SLOTS )
		{
			pd_rx_t *slot = &s_ring[head % RING_SLOTS];
			uint16_t n = count < PD_RX_KEEP ? count : PD_RX_KEEP;
			for ( uint16_t i = 0; i < n; i++ )
				slot->data[i] = s_dmaBuf[i];
			slot->count = count;
			slot->aux = aux;
			slot->timeUs = pd_time_us();
			__asm volatile( "" ::: "memory" );
			s_head = head + 1;
		}
		else
		{
			s_overruns++;
		}
		rx_start();
		USBPD->STATUS = IF_RX_ACT;
	}

	if ( st & IF_RX_RESET )
	{
		uint8_t aux = st & BMC_AUX_MASK;
		if ( aux == PD_AUX_SOP1 )
			s_hardResets++;
		else if ( aux == PD_AUX_SOP2 )
			s_cableResets++;
		rx_start();
		USBPD->STATUS = IF_RX_RESET;
	}

	if ( st & BUF_ERR )
	{
		s_bufErrors++;
		USBPD->STATUS = BUF_ERR;
	}
}

void pd_listen_start( log_capture_t *c, bool crcCheck )
{
	cap_reset( c, crcCheck );
	s_head = s_tail = 0;
	s_overruns = s_hardResets = s_cableResets = s_bufErrors = 0;
	s_state = ST_ATTACH;
	s_lastPollUs = 0;
	s_lastLine = CAP_CC_NONE;
	s_sameCount = 0;
	s_attached = false;

	RCC->APB2PCENR |= RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO;
	RCC->AHBPCENR |= RCC_USBPD;

	// PC14 (CC1) and PC15 (CC2): floating input (D10, F4).
	GPIOC->CFGHR = ( GPIOC->CFGHR & ~( 0xFFu << 24 ) ) | ( GPIO_CFGLR_IN_FLOAT << 24 ) |
		( GPIO_CFGLR_IN_FLOAT << 28 );

	// PHY uses VDD = 3.3 V directly, high-threshold input (F2).
	AFIO->CTLR |= USBPD_IN_HVT | USBPD_PHY_V33;

	USBPD->CONFIG |= PD_ALL_CLR;
	USBPD->CONFIG &= ~PD_ALL_CLR;
	USBPD->DMA = (uint32_t)s_dmaBuf;
	// Receive interrupts only. No transmit interrupt, no chip reset on a
	// received Hard Reset (F1.4).
	USBPD->CONFIG = IE_RX_ACT | IE_RX_RESET | PD_DMA_EN | PD_FILT_EN;
	USBPD->STATUS = BUF_ERR | IF_RX_BIT | IF_RX_BYTE | IF_RX_ACT | IF_RX_RESET | IF_TX_END;
}

static void drain_ring( log_capture_t *c )
{
	while ( s_tail != s_head )
	{
		__asm volatile( "" ::: "memory" );
		cap_add_message( c, &s_ring[s_tail % RING_SLOTS] );
		s_tail = s_tail + 1;
	}
}

static void finish( log_capture_t *c, uint32_t now )
{
	NVIC_DisableIRQ( USBPD_IRQn );
	// The PHY stays in receive state. Nothing is sent (D8).
	drain_ring( c );
	c->overruns = s_overruns;
	c->hardResets = s_hardResets;
	c->cableResets = s_cableResets;
	c->bufErrors = s_bufErrors;
	c->endUs = now;
	cap_finish( c, s_attached );
	s_state = ST_DONE;
}

bool pd_listen_poll( log_capture_t *c )
{
	uint32_t now = pd_time_us();

	switch ( s_state )
	{
	case ST_ATTACH:
		if ( now >= PD_CAPTURE_MAX_US )
		{
			finish( c, now );
			break;
		}
		if ( now - s_lastPollUs < PD_ATTACH_POLL_US )
			break;
		s_lastPollUs = now;
		{
			uint8_t line = attach_line();
			if ( line == CAP_CC_NONE || line != s_lastLine )
			{
				s_lastLine = line;
				s_sameCount = line == CAP_CC_NONE ? 0 : 1;
				break;
			}
			if ( ++s_sameCount < PD_ATTACH_DEBOUNCE )
				break;
		}
		// Attach seen.
		s_attached = true;
		c->ccLine = s_lastLine;
		c->attachUs = now;
		{
			bool useCc2 = ( s_lastLine == CAP_CC2 );
			sample_rp( c, useCc2 ? &USBPD->PORT_CC2 : &USBPD->PORT_CC1 );
			// Comparator level for the receive time, as in ch32fun.
			cc_above( &USBPD->PORT_CC1, CC_CMP_66 );
			cc_above( &USBPD->PORT_CC2, CC_CMP_66 );
			if ( useCc2 )
				USBPD->CONFIG |= CC_SEL;
			else
				USBPD->CONFIG &= ~CC_SEL;
		}
		USBPD->STATUS = IF_RX_ACT | IF_RX_RESET | BUF_ERR;
		rx_start();
		NVIC_EnableIRQ( USBPD_IRQn );
		s_state = ST_RECEIVE;
		break;

	case ST_RECEIVE:
		drain_ring( c );
		{
			uint32_t end = PD_CAPTURE_MAX_US;
			if ( cap_have_valid_caps( c ) )
				end = c->firstCapsUs + PD_CAPTURE_AFTER_CAPS_US;
			if ( now >= end )
				finish( c, now );
		}
		break;

	case ST_DONE:
		break;
	}

	return s_state == ST_DONE;
}
