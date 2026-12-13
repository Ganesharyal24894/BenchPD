// USART3 on the debug header (TX PC18, RX PC19 after
// board_debug_pins_to_uart()), 115200 8N1.
//
// Step 1a test form (control panel plan): polled, no interrupt, no ring.
// Step 1b replaces it with the interrupt form and uart_poll().

#ifndef UART_H
#define UART_H

#include <stdint.h>

#define UART_BAUD 115200u

// USART3 clock on, 8N1 at UART_BAUD, TX and RX on.
void uart_init( void );

// Send s, waiting for TXE before each byte (once, at boot).
void uart_test_banner( const char *s );

// One received byte (RXNE), if any, goes back (waits for TXE, at most
// one byte time). Never waits for input.
void uart_test_echo( void );

#endif
