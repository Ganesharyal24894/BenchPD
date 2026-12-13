// USART3 with interrupt rings. See uart.h.

#include "ch32fun.h"

#include "board/uart.h"

// Single producer, single consumer: the interrupt writes s_rxHead and
// s_txTail, the main loop writes s_rxTail and s_txHead.
static volatile uint8_t s_rx[UART_RX_RING];
static volatile uint8_t s_rxHead, s_rxTail;
static volatile uint8_t s_tx[UART_TX_RING];
static volatile uint8_t s_txHead, s_txTail;

void USART3_IRQHandler( void ) INTERRUPT_DECORATOR;
void USART3_IRQHandler( void )
{
	uint32_t st = USART3->STATR;
	if ( st & ( USART_STATR_RXNE | USART_STATR_ORE ) )
	{
		// Reading DATAR after STATR also clears an overrun.
		uint8_t b = (uint8_t)USART3->DATAR;
		uint8_t next = (uint8_t)( ( s_rxHead + 1u ) & ( UART_RX_RING - 1u ) );
		if ( next != s_rxTail )
		{
			s_rx[s_rxHead] = b;
			s_rxHead = next;
		}
	}
	if ( ( USART3->CTLR1 & USART_CTLR1_TXEIE ) && ( st & USART_STATR_TXE ) )
	{
		if ( s_txTail != s_txHead )
		{
			USART3->DATAR = s_tx[s_txTail];
			s_txTail = (uint8_t)( ( s_txTail + 1u ) & ( UART_TX_RING - 1u ) );
		}
		else
			USART3->CTLR1 &= ~USART_CTLR1_TXEIE; // ring empty
	}
}

void uart_init( void )
{
	RCC->APB1PCENR |= RCC_APB1Periph_USART3; // APB1 bit 18
	// RM section 14.3: baud = HCLK / (16 x USARTDIV). BRR holds USARTDIV
	// x 16 (mantissa and 4-bit fraction), so BRR = HCLK / baud, rounded.
	// 48 MHz / 115200: 417, 0.08 % fast.
	USART3->BRR = ( FUNCONF_SYSTEM_CORE_CLOCK + UART_BAUD / 2u ) / UART_BAUD;
	s_rxHead = s_rxTail = 0;
	s_txHead = s_txTail = 0;
	USART3->CTLR1 = USART_CTLR1_UE | USART_CTLR1_TE | USART_CTLR1_RE | USART_CTLR1_RXNEIE; // 8N1
	NVIC_EnableIRQ( USART3_IRQn );
}

void uart_poll( text_rx_fn rx, text_take_fn take )
{
	while ( s_rxTail != s_rxHead )
	{
		uint8_t b = s_rx[s_rxTail];
		s_rxTail = (uint8_t)( ( s_rxTail + 1u ) & ( UART_RX_RING - 1u ) );
		rx( b );
	}
	// Free space of the TX ring (one slot stays empty).
	uint8_t used = (uint8_t)( ( s_txHead - s_txTail ) & ( UART_TX_RING - 1u ) );
	int room = (int)( UART_TX_RING - 1u - used );
	if ( room <= 0 )
		return;
	char buf[UART_TX_RING];
	int n = take( buf, room );
	for ( int i = 0; i < n; i++ )
	{
		s_tx[s_txHead] = (uint8_t)buf[i];
		s_txHead = (uint8_t)( ( s_txHead + 1u ) & ( UART_TX_RING - 1u ) );
	}
	if ( n > 0 )
		USART3->CTLR1 |= USART_CTLR1_TXEIE; // the interrupt sends
}
