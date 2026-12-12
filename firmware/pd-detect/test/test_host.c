// Host tests for the pd-detect firmware logic (no board).
//
// It tests: the CRC-32, the log store (scan, sequence numbers, loop cap,
// torn pages, write errors, full log, erase), the message checks and the
// capture status, and the dump text.
// Build and run: "make test" in firmware/pd-detect/.

#include <stdio.h>
#include <string.h>

#include "../crc32.h"
#include "../log_store.h"
#include "../pd_capture.h"
#include "../report.h"
#include "host_flash.h"

static int s_fail;
static int s_pass;

#define CHECK( cond )                                                            \
	do                                                                           \
	{                                                                            \
		if ( cond )                                                              \
			s_pass++;                                                            \
		else                                                                     \
		{                                                                        \
			s_fail++;                                                            \
			printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond );             \
		}                                                                        \
	} while ( 0 )

static uint32_t bitrev32( uint32_t v )
{
	uint32_t r = 0;
	for ( int i = 0; i < 32; i++ )
		if ( v & ( 1u << i ) )
			r |= 1u << ( 31 - i );
	return r;
}

// ---------------------------------------------------------------- CRC

static void test_crc( void )
{
	const uint8_t check[] = "123456789";
	CHECK( crc32( check, 9 ) == 0xCBF43926u ); // standard CRC-32 check value

	// Residual (PD R3.2 5.3.1.1.4 item 6): the register after the data and
	// the CRC bytes (little-endian) is the residual, bit-reversed because
	// the code shifts right.
	uint8_t buf[13];
	memcpy( buf, check, 9 );
	uint32_t c = crc32( check, 9 );
	buf[9] = c & 0xFF;
	buf[10] = ( c >> 8 ) & 0xFF;
	buf[11] = ( c >> 16 ) & 0xFF;
	buf[12] = c >> 24;
	uint32_t reg = crc32_update( CRC32_INIT, buf, 13 );
	CHECK( bitrev32( reg ) == 0xC704DD7Bu );
}

// ---------------------------------------------------------------- frames

#define HDR( type, ndo, id, rev ) \
	( (uint16_t)( ( type ) | ( 1u << 5 ) | ( ( rev ) << 6 ) | ( 1u << 8 ) | ( ( id ) << 9 ) | ( ( ndo ) << 12 ) ) )

#define PDO_FIXED( mv, ma )  ( ( ( ( mv ) / 50u ) << 10 ) | ( ( ma ) / 10u ) )
#define PDO_PPS( minmv, maxmv, ma ) \
	( ( 3u << 30 ) | ( ( ( maxmv ) / 100u ) << 17 ) | ( ( ( minmv ) / 100u ) << 8 ) | ( ( ma ) / 50u ) )

// Make a message: header, objects, CRC. crcMode 0 = little-endian (correct),
// 1 = byte-swapped, 2 = wrong CRC.
static void make_msg( pd_rx_t *m, uint16_t header, const uint32_t *obj, int n, int crcMode, uint32_t t )
{
	memset( m, 0, sizeof( *m ) );
	uint8_t *d = m->data;
	d[0] = header & 0xFF;
	d[1] = header >> 8;
	for ( int i = 0; i < n; i++ )
	{
		d[2 + 4 * i] = obj[i] & 0xFF;
		d[3 + 4 * i] = ( obj[i] >> 8 ) & 0xFF;
		d[4 + 4 * i] = ( obj[i] >> 16 ) & 0xFF;
		d[5 + 4 * i] = obj[i] >> 24;
	}
	int len = 2 + 4 * n;
	uint32_t c = crc32( d, len );
	if ( crcMode == 2 )
		c ^= 0x00010000u;
	if ( crcMode == 1 )
		c = ( c >> 24 ) | ( ( c >> 8 ) & 0xFF00u ) | ( ( c << 8 ) & 0xFF0000u ) | ( c << 24 );
	d[len] = c & 0xFF;
	d[len + 1] = ( c >> 8 ) & 0xFF;
	d[len + 2] = ( c >> 16 ) & 0xFF;
	d[len + 3] = c >> 24;
	m->count = len + 4;
	m->aux = PD_AUX_SOP;
	m->timeUs = t;
}

static const uint32_t s_pdos[4] = {
	PDO_FIXED( 5000, 3000 ) | ( 1u << 26 ) | ( 1u << 27 ),
	PDO_FIXED( 9000, 3000 ),
	PDO_FIXED( 15000, 3000 ),
	PDO_PPS( 3300, 11000, 3000 ),
};

static void test_capture( void )
{
	log_capture_t c;
	pd_rx_t m;

	// 1. Three retries of one Source_Capabilities, Rev 3.x.
	cap_reset( &c, true );
	for ( int i = 0; i < 3; i++ )
	{
		make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 100000 + 1500 * i );
		cap_add_message( &c, &m );
	}
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_CAPTURE_OK );
	CHECK( c.capsCopies == 3 );
	CHECK( c.sopPackets == 3 );
	CHECK( c.pdoCount == 4 );
	CHECK( c.pdo[3] == s_pdos[3] );
	CHECK( c.firstCapsUs == 100000 );
	CHECK( c.flags == 0 );
	CHECK( c.msgCount == 3 );
	CHECK( c.msg[1].check == MSG_CHECK_OK );
	CHECK( c.capsCheck == MSG_CHECK_OK );

	// 2. CRC bytes in reverse order.
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 1, 1000 );
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_CAPTURE_OK );
	CHECK( c.capsCheck == MSG_CHECK_OK_SWAPPED );

	// 3. Only CRC errors: BAD_ONLY, PDOs kept and marked.
	cap_reset( &c, true );
	for ( int i = 0; i < 3; i++ )
	{
		make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 2, 1000 + i );
		cap_add_message( &c, &m );
	}
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_BAD_ONLY );
	CHECK( c.crcErrors == 3 );
	CHECK( c.capsCopies == 0 );
	CHECK( c.pdoCount == 4 );
	CHECK( c.flags & CAP_FLAG_CAPS_CRC_BAD );
	CHECK( c.firstCapsUs == 0xFFFFFFFFu );

	// 4. CRC error first, then a good copy: the good copy replaces it.
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 2, 1000 );
	cap_add_message( &c, &m );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 2000 );
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_CAPTURE_OK );
	CHECK( !( c.flags & CAP_FLAG_CAPS_CRC_BAD ) );
	CHECK( c.firstCapsUs == 2000 );

	// 5. Length error (byte count does not match the header).
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 1000 );
	m.count -= 1;
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_BAD_ONLY );
	CHECK( c.lenErrors == 1 );
	CHECK( c.msg[0].check == MSG_CHECK_LEN_ERROR );

	// 6. Rev 2.0 header.
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 3, 0, 1 ), s_pdos, 3, 0, 1000 );
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_CAPTURE_OK );
	CHECK( c.flags & CAP_FLAG_REV2_HEADER );

	// 7. A later copy with other content: CAPS_DIFFER. The MessageID alone
	//    does not count as a difference.
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 1000 );
	cap_add_message( &c, &m );
	make_msg( &m, HDR( 1, 4, 1, 2 ), s_pdos, 4, 0, 150000 );
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( !( c.flags & CAP_FLAG_CAPS_DIFFER ) );
	{
		uint32_t other[4];
		memcpy( other, s_pdos, sizeof( other ) );
		other[1] = PDO_FIXED( 12000, 1500 );
		make_msg( &m, HDR( 1, 4, 2, 2 ), other, 4, 0, 300000 );
		cap_add_message( &c, &m );
		cap_finish( &c, true );
		CHECK( c.flags & CAP_FLAG_CAPS_DIFFER );
	}

	// 8. Status without Source_Capabilities.
	cap_reset( &c, true );
	cap_finish( &c, false );
	CHECK( c.status == CAP_STATUS_NO_RP );
	cap_reset( &c, true );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_NO_PD );
	cap_reset( &c, true );
	make_msg( &m, HDR( 3, 0, 0, 2 ), 0, 0, 0, 1000 ); // a valid control message
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_PD_NO_CAPS );
	CHECK( c.nonCapsValid && c.nonCapsHeader == HDR( 3, 0, 0, 2 ) );

	// 9. SOP' and aux 00 packets do not count as SOP.
	cap_reset( &c, true );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 1000 );
	m.aux = PD_AUX_SOP1;
	cap_add_message( &c, &m );
	m.aux = PD_AUX_NONE;
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.sopPrimePackets == 1 && c.otherPackets == 1 && c.sopPackets == 0 );
	CHECK( c.status == CAP_STATUS_NO_PD );

	// 10. CRC_CHECK=0 build.
	cap_reset( &c, false );
	make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 2, 1000 );
	cap_add_message( &c, &m );
	cap_finish( &c, true );
	CHECK( c.status == CAP_STATUS_CAPTURE_OK );
	CHECK( c.capsCheck == MSG_CHECK_NOT_CHECKED );
	CHECK( c.flags & CAP_FLAG_CRC_NOT_CHECKED );

	// 11. Only the first 8 SOP messages are kept.
	cap_reset( &c, true );
	for ( int i = 0; i < 12; i++ )
	{
		make_msg( &m, HDR( 1, 4, i & 7, 2 ), s_pdos, 4, 0, 1000 * i );
		cap_add_message( &c, &m );
	}
	CHECK( c.msgCount == 8 && c.sopPackets == 12 && c.capsCopies == 12 );
}

// ---------------------------------------------------------------- log store

static int append_boot( uint32_t seq )
{
	log_page_t p;
	memset( &p, 0, sizeof( p ) );
	p.boot.resetFlags = 1u << 27;
	strcpy( p.boot.fwVersion, "test" );
	strcpy( p.boot.buildDate, "2026-12-11T00:00:00Z" );
	return log_append( &p, LOG_KIND_BOOT, seq );
}

static int append_capture( uint32_t seq, uint16_t flags )
{
	log_page_t p;
	pd_rx_t m;
	memset( &p, 0, sizeof( p ) );
	cap_reset( &p.cap, true );
	p.cap.ccLine = CAP_CC1;
	p.cap.attachUs = 20000;
	p.cap.rpCount[RP_3A0] = 32;
	for ( int i = 0; i < 3; i++ )
	{
		make_msg( &m, HDR( 1, 4, 0, 2 ), s_pdos, 4, 0, 100000 + 1000 * i );
		cap_add_message( &p.cap, &m );
	}
	p.cap.endUs = 150000;
	cap_finish( &p.cap, true );
	p.cap.flags |= flags;
	return log_append( &p, LOG_KIND_CAPTURE, seq );
}

static void test_log_common( uint32_t erased )
{
	host_erased_word = erased;
	host_flash_fill( erased );

	log_init();
	CHECK( log_next_seq() == 1 );
	CHECK( log_used_pages() == 0 );
	CHECK( !log_loop_cap_active() );
	CHECK( !log_full() );

	// Record 1: boot and capture.
	CHECK( append_boot( 1 ) == 0 );
	CHECK( append_capture( 1, 0 ) == 0 );
	log_init();
	CHECK( log_next_seq() == 2 );
	CHECK( log_used_pages() == 2 );
	CHECK( log_entry( 0 ) && log_entry( 0 )->hdr.kind == LOG_KIND_BOOT );
	CHECK( log_entry( 1 ) && log_entry( 1 )->hdr.kind == LOG_KIND_CAPTURE );

	// Dump of one complete record.
	host_out_clear();
	report_dump();
	CHECK( strstr( host_out, "REC 1\r\n" ) != 0 );
	CHECK( strstr( host_out, "BOOT reset=0x08000000 POR fw=test" ) != 0 );
	CHECK( strstr( host_out, "CAPTURE status=CAPTURE_OK\r\n" ) != 0 );
	CHECK( strstr( host_out, "PDO 1 FIXED 5.00V 3.00A peak=0 UNCONSTRAINED USB_COMM raw=0x0c01912c" ) != 0 );
	CHECK( strstr( host_out, "PDO 4 PPS 3.30-11.00V 3.00A power_limited=0 raw=0xc0dc213c" ) != 0 );
	CHECK( strstr( host_out, "PPS_APDOS 1\r\n" ) != 0 );
	CHECK( strstr( host_out, "CC line=CC1 rp=3.0A" ) != 0 );
	CHECK( strstr( host_out, "MSG 3 t_us=102000 bytes=22 check=OK msg_id=0 type=1 objects=4" ) != 0 );
	{
		char end[64];
		snprintf( end, sizeof( end ), "END 1 2 %u\r\n", (unsigned)( LOG_PAGES - 2 ) );
		CHECK( strstr( host_out, end ) != 0 );
	}

	// Torn write in the next page: it reads as a free page.
	{
		uint8_t junk[40];
		memset( junk, 0x5A, sizeof( junk ) );
		memcpy( junk, "PDL1", 4 ); // magic matches, CRC does not
		host_flash_poke( log_page_addr( 2 ), junk, sizeof( junk ) );
		log_init();
		CHECK( log_used_pages() == 2 );
		CHECK( log_entry( 2 ) == 0 );
	}

	// Boot entry only: "NO CAPTURE ENTRY" in the dump.
	CHECK( append_boot( 2 ) == 0 ); // goes to page 2, over the torn page
	CHECK( log_entry( 2 ) != 0 );
	host_out_clear();
	report_dump();
	CHECK( strstr( host_out, "REC 2\r\n" ) != 0 );
	CHECK( strstr( host_out, "NO CAPTURE ENTRY (reset or unplug before capture end)" ) != 0 );

	// Erase.
	CHECK( log_erase_all() == LOG_PAGES );
	log_init();
	CHECK( log_next_seq() == 1 && log_used_pages() == 0 );
	host_out_clear();
	report_dump();
	{
		char end[64];
		snprintf( end, sizeof( end ), "END 0 0 %u\r\n", (unsigned)LOG_PAGES );
		CHECK( strcmp( host_out, end ) == 0 );
	}

	// Write error: count it, the next write goes to the next page.
	uint32_t errorsBefore = log_write_errors();
	host_fail_next_program = 1;
	CHECK( append_boot( 1 ) == -2 );
	CHECK( log_write_errors() == errorsBefore + 1 );
	CHECK( append_boot( 1 ) == 0 );
	log_init();
	CHECK( log_entry( 0 ) == 0 && log_entry( 1 ) != 0 );
	CHECK( log_next_seq() == 2 );
	log_erase_all();
}

static void test_log_full( void )
{
	// Fill the log with boot entries.
	log_erase_all();
	log_init();
	for ( uint32_t i = 0; i < LOG_PAGES; i++ )
		CHECK( append_boot( i + 1 ) == 0 );
	CHECK( log_full() );
	CHECK( log_free_pages() == 0 );
	CHECK( append_boot( LOG_PAGES + 1 ) == -1 );
	log_init();
	CHECK( log_full() );
	CHECK( log_entry( LOG_PAGES - 1 )->hdr.seq == LOG_PAGES );
	host_out_clear();
	report_dump();
	CHECK( strstr( host_out, "LOG FULL\r\nEND " ) != 0 );
	log_erase_all();
}

static void test_loop_cap( void )
{
	if ( LOG_PAGES < 12 )
		return;
	log_erase_all();
	log_init();
	// 7 boot-only records: no cap.
	for ( uint32_t s = 1; s <= 7; s++ )
		append_boot( s );
	log_init();
	CHECK( !log_loop_cap_active() );
	// The 8th boot-only record: cap active.
	append_boot( 8 );
	log_init();
	CHECK( log_loop_cap_active() );
	CHECK( log_next_seq() == 9 );
	// The capped boot writes only a capture entry, flag NO_BOOT_ENTRY.
	CHECK( append_capture( 9, CAP_FLAG_NO_BOOT_ENTRY ) == 0 );
	log_init();
	CHECK( !log_loop_cap_active() );
	host_out_clear();
	report_dump();
	CHECK( strstr( host_out, "REC 9\r\nNO BOOT ENTRY\r\n" ) != 0 );
	CHECK( strstr( host_out, "NO_BOOT_ENTRY" ) != 0 );
	CHECK( strstr( host_out, "END 9 9 " ) != 0 );
	// A record with boot and capture among 8 boot-only ones: no cap.
	log_erase_all();
	log_init();
	append_boot( 1 );
	append_capture( 1, 0 );
	for ( uint32_t s = 2; s <= 8; s++ )
		append_boot( s );
	log_init();
	CHECK( !log_loop_cap_active() );
	log_erase_all();
}

static void print_sample_dump( void )
{
	log_erase_all();
	log_init();
	append_boot( 1 );
	append_capture( 1, 0 );
	append_boot( 2 );
	host_out_clear();
	report_dump();
	printf( "---- sample dump (host) ----\n%s---- end of sample ----\n", host_out );
	log_erase_all();
}

int main( void )
{
	test_crc();
	test_capture();
	test_log_common( 0xFFFFFFFFu );
	test_log_common( 0xE339E339u ); // other erased value: the scan must not depend on it
	test_log_full();
	test_loop_cap();
	if ( LOG_PAGES > 4 )
		print_sample_dump();
	CHECK( host_truncated == 0 );
	printf( "host tests (LOG_PAGES=%u): %d passed, %d failed\n", (unsigned)LOG_PAGES, s_pass, s_fail );
	return s_fail ? 1 : 0;
}
