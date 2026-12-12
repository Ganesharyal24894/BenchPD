// Function types that connect a text transport (board/) to the text
// source and sink in the main loop, without a board-to-app include.

#ifndef TEXT_PORT_H
#define TEXT_PORT_H

#include <stdint.h>

// Sink of received bytes for a transport.
typedef void ( *text_rx_fn )( uint8_t ch );

// Source of text for a transport: copy up to max bytes to dst, return the
// count.
typedef int ( *text_take_fn )( char *dst, int max );

#endif
