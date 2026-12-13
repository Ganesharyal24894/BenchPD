// Host test only: 2 flash pages in RAM. See fake_flash.h.

#include <string.h>

#include "fake_flash.h"

uint8_t fake_page[2][FLASH_PORT_PAGE_BYTES];
int fake_erases;
int fake_programs;
bool fake_tear;
int fake_flip = -1;

static const uint8_t *page( uint8_t i )
{
	return fake_page[i & 1u];
}

static void erase( uint8_t i )
{
	memset( fake_page[i & 1u], 0xFF, FLASH_PORT_PAGE_BYTES );
	fake_erases++;
}

static void program( uint8_t i, const uint32_t *words )
{
	fake_programs++;
	if ( fake_tear )
	{
		fake_tear = false;
		return;
	}
	uint8_t *p = fake_page[i & 1u];
	for ( unsigned k = 0; k < FLASH_PORT_PAGE_WORDS; k++ )
		for ( unsigned b = 0; b < 4u; b++ )
			p[4u * k + b] &= (uint8_t)( words[k] >> ( 8u * b ) ); // flash programs 1 -> 0 only
	if ( fake_flip >= 0 )
	{
		p[fake_flip] ^= 0x01u;
		fake_flip = -1;
	}
}

const flash_port_t fake_flash_port = { page, erase, program };

void fake_flash_reset( void )
{
	memset( fake_page, 0xFF, sizeof( fake_page ) );
	fake_erases = 0;
	fake_programs = 0;
	fake_tear = false;
	fake_flip = -1;
}
