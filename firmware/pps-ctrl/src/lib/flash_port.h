// Flash port: the page functions that the settings record uses (control
// panel D43). board/flash.c fills it in the firmware, test/fakes/fake_flash.c
// on the host. Same idea as text_port.h.

#ifndef FLASH_PORT_H
#define FLASH_PORT_H

#include <stdint.h>

#define FLASH_PORT_PAGE_BYTES 256u // one page (CH32X035)
#define FLASH_PORT_PAGE_WORDS 64u

typedef struct
{
	// Read pointer of page i (0 = page A, 1 = page B).
	const uint8_t *( *page )( uint8_t i );
	// Erase page i (all bytes 0xFF).
	void ( *erase )( uint8_t i );
	// Program page i with 64 words (after an erase).
	void ( *program )( uint8_t i, const uint32_t *words );
} flash_port_t;

#endif
