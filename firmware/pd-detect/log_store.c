// Flash log store. See log_store.h.

#include <string.h>

#include "crc32.h"
#include "flash_fast.h"
#include "log_store.h"

#ifdef HOST_TEST
#include "test/host_flash.h"
#define FLASH_PTR( addr ) host_flash_ptr( addr )
#else
#define FLASH_PTR( addr ) ( (const uint8_t *)(uintptr_t)( addr ) )
#endif

// History of the last records, for the loop cap (D24).
typedef struct
{
	uint32_t seq;
	uint8_t hasBoot;
	uint8_t hasCapture;
} rec_hist_t;

static rec_hist_t s_hist[LOG_LOOP_CAP_RECORDS];
static uint32_t s_histCount; // number of records seen, not limited to 8
static uint32_t s_nextFree;  // index of the next free page
static uint32_t s_maxSeq;
static uint32_t s_writeErrors;

static void hist_add( uint32_t seq, uint8_t kind )
{
	rec_hist_t *last = s_histCount ? &s_hist[( s_histCount - 1 ) % LOG_LOOP_CAP_RECORDS] : 0;
	if ( !last || last->seq != seq )
	{
		last = &s_hist[s_histCount % LOG_LOOP_CAP_RECORDS];
		last->seq = seq;
		last->hasBoot = 0;
		last->hasCapture = 0;
		s_histCount++;
	}
	if ( kind == LOG_KIND_BOOT )
		last->hasBoot = 1;
	else
		last->hasCapture = 1;
}

// CRC of a page, with the crc field (bytes 12-15) set to 0.
static uint32_t page_crc( const uint8_t *p )
{
	static const uint8_t zero[4] = { 0, 0, 0, 0 };
	uint32_t reg = crc32_update( CRC32_INIT, p, 12 );
	reg = crc32_update( reg, zero, 4 );
	reg = crc32_update( reg, p + 16, LOG_PAGE_SIZE - 16 );
	return ~reg;
}

uint32_t log_page_addr( uint32_t i )
{
	return LOG_START + i * LOG_PAGE_SIZE;
}

const log_page_t *log_entry( uint32_t i )
{
	if ( i >= LOG_PAGES )
		return 0;
	const uint8_t *p = FLASH_PTR( log_page_addr( i ) );
	const log_page_t *e = (const log_page_t *)p;
	// Check the magic first, and the CRC only on a magic match.
	if ( e->hdr.magic != LOG_MAGIC )
		return 0;
	if ( e->hdr.version != LOG_LAYOUT_VERSION )
		return 0;
	if ( e->hdr.kind != LOG_KIND_BOOT && e->hdr.kind != LOG_KIND_CAPTURE )
		return 0;
	if ( page_crc( p ) != e->hdr.crc )
		return 0;
	return e;
}

void log_init( void )
{
	s_histCount = 0;
	s_nextFree = 0;
	s_maxSeq = 0;
	for ( uint32_t i = 0; i < LOG_PAGES; i++ )
	{
		const log_page_t *e = log_entry( i );
		if ( !e )
			continue; // free page, or a torn write
		s_nextFree = i + 1;
		if ( e->hdr.seq > s_maxSeq )
			s_maxSeq = e->hdr.seq;
		hist_add( e->hdr.seq, e->hdr.kind );
	}
}

uint32_t log_next_seq( void )
{
	return s_maxSeq + 1;
}

uint32_t log_used_pages( void )
{
	return s_nextFree;
}

uint32_t log_free_pages( void )
{
	return LOG_PAGES - s_nextFree;
}

uint32_t log_write_errors( void )
{
	return s_writeErrors;
}

bool log_full( void )
{
	return s_nextFree >= LOG_PAGES;
}

bool log_loop_cap_active( void )
{
	if ( s_histCount < LOG_LOOP_CAP_RECORDS )
		return false;
	for ( uint32_t i = 0; i < LOG_LOOP_CAP_RECORDS; i++ )
	{
		if ( !s_hist[i].hasBoot || s_hist[i].hasCapture )
			return false;
	}
	return true;
}

int log_append( log_page_t *page, uint8_t kind, uint32_t seq )
{
	if ( log_full() )
		return -1;

	page->hdr.magic = LOG_MAGIC;
	page->hdr.version = LOG_LAYOUT_VERSION;
	page->hdr.kind = kind;
	page->hdr.reserved = 0;
	page->hdr.seq = seq;
	page->hdr.crc = 0;
	page->hdr.crc = page_crc( page->bytes );

	uint32_t addr = log_page_addr( s_nextFree );
	flash_erase_page( addr );
	flash_program_page( addr, page->words );

	// The next write goes to the next page in all cases. A bad page stays
	// unused; log_init() sees it as a free page.
	s_nextFree++;

	if ( memcmp( FLASH_PTR( addr ), page->bytes, LOG_PAGE_SIZE ) != 0 )
	{
		s_writeErrors++;
		return -2;
	}

	if ( seq > s_maxSeq )
		s_maxSeq = seq;
	hist_add( seq, kind );
	return 0;
}

uint32_t log_erase_all( void )
{
	for ( uint32_t i = 0; i < LOG_PAGES; i++ )
		flash_erase_page( log_page_addr( i ) );
	s_histCount = 0;
	s_nextFree = 0;
	s_maxSeq = 0;
	return LOG_PAGES;
}
