// USART3, polled test form. See uart.h.

#include "ch32fun.h"

#include "board/uart.h"

void uart_init( void )
{
	RCC->APB1PCENR |= RCC_APB1Periph_USART3; // APB1 bit 18
	// RM section 14.3: baud = HCLK / (16 x USARTDIV). BRR holds USARTDIV
	// x 16 (mantissa and 4-bit fraction), so BRR = HCLK / baud, rounded
	// (plan step 1a rule 4). 48 MHz / 115200: 417, 0.08 % fast.
	USART3->BRR = ( FUNCONF_SYSTEM_CORE_CLOCK + UART_BAUD / 2u ) / UART_BAUD;
	USART3->CTLR1 = USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE; // 8N1
}

static void put( uint8_t b )
{
	while ( !( USART3->STATR & USART_STATR_TXE ) )
		;
	USART3->DATAR = b;
}

void uart_test_banner( const char *s )
{
	for ( ; *s; s++ )
		put( (uint8_t)*s );
}

void uart_test_echo( void )
{
	if ( USART3->STATR & USART_STATR_RXNE )
		put( (uint8_t)USART3->DATAR );
}
