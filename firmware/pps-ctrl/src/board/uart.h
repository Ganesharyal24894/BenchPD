// USART3 on the debug header (TX PC18, RX PC19 after
// board_debug_pins_to_uart()), 115200 8N1, the shell transport in normal
// mode (control panel D7, D8, D9).
//
// RX: the USART3 interrupt puts each byte into a 128-byte ring (a full
// ring drops the byte). TX: uart_poll() moves text into a 64-byte ring;
// the TXE interrupt sends from it. The interrupt only moves bytes.

#ifndef UART_H
#define UART_H

#include <stdint.h>

#include "lib/text_port.h"

#define UART_BAUD 115200u
#define UART_RX_RING 128u // power of 2
#define UART_TX_RING 64u  // power of 2

// USART3 clock on, 8N1 at UART_BAUD, TX and RX on, RX interrupt on
// (NVIC IRQ 42).
void uart_init( void );

// Same shape as sdi_poll(): give the received bytes to rx(), then move
// text from take() into the TX ring. Never waits.
void uart_poll( text_rx_fn rx, text_take_fn take );

#endif
