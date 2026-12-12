// Host test only: flash and CDC functions for the host build.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../flash_fast.h"
#include "../log_store.h"
#include "../usb_cdc.h"
#include "host_flash.h"

static uint8_t s_flash[LOG_PAGES * LOG_PAGE_SIZE];
uint32_t host_erased_word = 0xFFFFFFFFu;
int host_fail_next_program;
int host_truncated;

#define OUT_SIZE 65536
char host_out[OUT_SIZE];
static size_t s_outLen;

const uint8_t *host_flash_ptr( uint32_t addr )
{
	return s_flash + ( addr - LOG_START );
}

void host_flash_fill( uint32_t value )
{
	for ( size_t i = 0; i < sizeof( s_flash ); i += 4 )
		memcpy( s_flash + i, &value, 4 );
}

void host_flash_poke( uint32_t addr, const void *data, uint32_t len )
{
	memcpy( s_flash + ( addr - LOG_START ), data, len );
}

void flash_erase_page( uint32_t addr )
{
	uint8_t *p = s_flash + ( addr - LOG_START );
	for ( uint32_t i = 0; i < LOG_PAGE_SIZE; i += 4 )
		memcpy( p + i, &host_erased_word, 4 );
}

void flash_program_page( uint32_t addr, const uint32_t *words )
{
	uint8_t *p = s_flash + ( addr - LOG_START );
	memcpy( p, words, LOG_PAGE_SIZE );
	if ( host_fail_next_program )
	{
		p[100] ^= 0x01;
		host_fail_next_program = 0;
	}
}

void host_out_clear( void )
{
	s_outLen = 0;
	host_out[0] = 0;
}

int cdc_write( const char *buf, int len )
{
	if ( s_outLen + (size_t)len + 1 > OUT_SIZE )
		return -1;
	memcpy( host_out + s_outLen, buf, len );
	s_outLen += len;
	host_out[s_outLen] = 0;
	return 0;
}

int cdc_puts( const char *s )
{
	return cdc_write( s, (int)strlen( s ) );
}

int cdc_printf( const char *fmt, ... )
{
	char line[96];
	va_list va;
	va_start( va, fmt );
	int n = vsnprintf( line, sizeof( line ), fmt, va );
	va_end( va );
	if ( n < 0 )
		return -1;
	if ( n > (int)sizeof( line ) - 1 )
	{
		fprintf( stderr, "cdc_printf: line longer than the firmware buffer: %s\n", line );
		host_truncated++;
		n = sizeof( line ) - 1;
	}
	return cdc_write( line, n );
}
