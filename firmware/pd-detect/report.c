// Text output of the records. See report.h.

#include <stdbool.h>
#include <stddef.h>

#include "log_store.h"
#include "pd_capture.h"
#include "report.h"
#include "usb_cdc.h"

// Reset flags in RCC_RSTSCKR (F7, RM section 3.4.8). A USB PD reset sets the
// software reset flag (RM p.13).
static const struct
{
	uint32_t mask;
	const char *name;
} s_resetNames[] = {
	{ 1u << 31, "LPWR" },
	{ 1u << 30, "WWDG" },
	{ 1u << 29, "IWDG" },
	{ 1u << 28, "SOFT" },
	{ 1u << 27, "POR" },
	{ 1u << 26, "PIN" },
};

void report_reset_flags( uint32_t flags )
{
	for ( size_t i = 0; i < sizeof( s_resetNames ) / sizeof( s_resetNames[0] ); i++ )
	{
		if ( flags & s_resetNames[i].mask )
		{
			cdc_puts( " " );
			cdc_puts( s_resetNames[i].name );
		}
	}
}

const char *report_status_name( uint8_t status )
{
	switch ( status )
	{
	case CAP_STATUS_CAPTURE_OK: return "CAPTURE_OK";
	case CAP_STATUS_NO_RP: return "NO_RP";
	case CAP_STATUS_NO_PD: return "NO_PD";
	case CAP_STATUS_PD_NO_CAPS: return "PD_NO_CAPS";
	case CAP_STATUS_BAD_ONLY: return "BAD_ONLY";
	case CAP_STATUS_NONE: return "NONE";
	default: return "UNKNOWN";
	}
}

static const char *check_name( uint8_t check )
{
	switch ( check )
	{
	case MSG_CHECK_NOT_CHECKED: return "NOT_CHECKED";
	case MSG_CHECK_OK: return "OK";
	case MSG_CHECK_LEN_ERROR: return "LEN_ERROR";
	case MSG_CHECK_CRC_ERROR: return "CRC_ERROR";
	case MSG_CHECK_OK_SWAPPED: return "OK_SWAPPED";
	default: return "UNKNOWN";
	}
}

static const char *rp_name( uint8_t cls )
{
	static const char *const names[] = { "none", "default", "1.5A", "3.0A" };
	return cls < 4 ? names[cls] : "unknown";
}

static const char *cc_name( uint8_t line )
{
	static const char *const names[] = { "none", "CC1", "CC2", "both(CC1 used)" };
	return line < 4 ? names[line] : "unknown";
}

static const char *rev_name( uint8_t rev )
{
	static const char *const names[] = { "1.0(read as 2.0)", "2.0", "3.x", "reserved" };
	return names[rev & 3u];
}

// Print a value in milli-units as "<int>.<2 digits><unit>".
static void put_milli( uint32_t milli, const char *unit )
{
	cdc_printf( "%u.%02u%s", (unsigned)( milli / 1000u ), (unsigned)( ( milli % 1000u ) / 10u ), unit );
}

static void print_flags( uint16_t flags )
{
	static const struct
	{
		uint16_t mask;
		const char *name;
	} names[] = {
		{ CAP_FLAG_REV2_HEADER, "REV2_HEADER" },
		{ CAP_FLAG_CAPS_DIFFER, "CAPS_DIFFER" },
		{ CAP_FLAG_HARD_RESET_SEEN, "HARD_RESET_SEEN" },
		{ CAP_FLAG_CRC_NOT_CHECKED, "CRC_NOT_CHECKED" },
		{ CAP_FLAG_NO_BOOT_ENTRY, "NO_BOOT_ENTRY" },
		{ CAP_FLAG_CAPS_CRC_BAD, "CAPS_CRC_BAD" },
	};
	cdc_printf( "FLAGS 0x%04x", flags );
	for ( size_t i = 0; i < sizeof( names ) / sizeof( names[0] ); i++ )
	{
		if ( flags & names[i].mask )
		{
			cdc_puts( " " );
			cdc_puts( names[i].name );
		}
	}
	cdc_puts( "\r\n" );
}

// Decode one source PDO (PD R3.2 Tables 6.6-6.16). Return 1 for a PPS APDO.
static int print_pdo( unsigned index, uint32_t w )
{
	int isPps = 0;
	cdc_printf( "PDO %u ", index );
	switch ( w >> 30 )
	{
	case 0: // Fixed
		cdc_puts( "FIXED " );
		put_milli( ( ( w >> 10 ) & 0x3FFu ) * 50u, "V " );
		put_milli( ( w & 0x3FFu ) * 10u, "A" );
		cdc_printf( " peak=%u", (unsigned)( ( w >> 20 ) & 3u ) );
		if ( w & ( 1u << 29 ) ) cdc_puts( " DRP" );
		if ( w & ( 1u << 28 ) ) cdc_puts( " USB_SUSPEND" );
		if ( w & ( 1u << 27 ) ) cdc_puts( " UNCONSTRAINED" );
		if ( w & ( 1u << 26 ) ) cdc_puts( " USB_COMM" );
		if ( w & ( 1u << 25 ) ) cdc_puts( " DRD" );
		if ( w & ( 1u << 24 ) ) cdc_puts( " UNCHUNKED" );
		if ( w & ( 1u << 23 ) ) cdc_puts( " EPR" );
		break;
	case 1: // Battery
		cdc_puts( "BATTERY " );
		put_milli( ( ( w >> 10 ) & 0x3FFu ) * 50u, "-" );
		put_milli( ( ( w >> 20 ) & 0x3FFu ) * 50u, "V " );
		put_milli( ( w & 0x3FFu ) * 250u, "W" );
		break;
	case 2: // Variable
		cdc_puts( "VARIABLE " );
		put_milli( ( ( w >> 10 ) & 0x3FFu ) * 50u, "-" );
		put_milli( ( ( w >> 20 ) & 0x3FFu ) * 50u, "V " );
		put_milli( ( w & 0x3FFu ) * 10u, "A" );
		break;
	default: // Augmented
		switch ( ( w >> 28 ) & 3u )
		{
		case 0: // SPR PPS
			isPps = 1;
			cdc_puts( "PPS " );
			put_milli( ( ( w >> 8 ) & 0xFFu ) * 100u, "-" );
			put_milli( ( ( w >> 17 ) & 0xFFu ) * 100u, "V " );
			put_milli( ( w & 0x7Fu ) * 50u, "A" );
			cdc_printf( " power_limited=%u", (unsigned)( ( w >> 27 ) & 1u ) );
			break;
		case 1: // EPR AVS
			cdc_puts( "EPR_AVS " );
			put_milli( ( ( w >> 8 ) & 0xFFu ) * 100u, "-" );
			put_milli( ( ( w >> 17 ) & 0x1FFu ) * 100u, "V " );
			cdc_printf( "%uW peak=%u", (unsigned)( w & 0xFFu ), (unsigned)( ( w >> 26 ) & 3u ) );
			break;
		case 2: // SPR AVS
			cdc_puts( "SPR_AVS 9-15V:" );
			put_milli( ( ( w >> 10 ) & 0x3FFu ) * 10u, "A 15-20V:" );
			put_milli( ( w & 0x3FFu ) * 10u, "A" );
			cdc_printf( " peak=%u", (unsigned)( ( w >> 26 ) & 3u ) );
			break;
		default:
			cdc_puts( "unknown" );
			break;
		}
		break;
	}
	cdc_printf( " raw=0x%08lx\r\n", (unsigned long)w );
	return isPps;
}

static void print_header_fields( uint16_t h )
{
	cdc_printf( "header=0x%04x rev=%s msg_id=%u objects=%u", h, rev_name( PD_HDR_REV( h ) ),
		(unsigned)PD_HDR_MSGID( h ), (unsigned)PD_HDR_NDO( h ) );
	cdc_printf( " power_role=%s data_role=%s type=%u ext=%u", PD_HDR_PROLE( h ) ? "source" : "sink",
		PD_HDR_DROLE( h ) ? "DFP" : "UFP", (unsigned)PD_HDR_TYPE( h ), (unsigned)PD_HDR_EXT( h ) );
}

void report_capture( const log_capture_t *c )
{
	cdc_printf( "CAPTURE status=%s\r\n", report_status_name( c->status ) );
	print_flags( c->flags );

	// The Rp class with the most samples (D9), then all counts.
	uint8_t best = 0;
	for ( uint8_t i = 1; i < 4; i++ )
		if ( c->rpCount[i] > c->rpCount[best] )
			best = i;
	cdc_printf( "CC line=%s rp=%s", cc_name( c->ccLine ), rp_name( best ) );
	cdc_printf( " samples none=%u default=%u 1.5A=%u 3.0A=%u\r\n", c->rpCount[0], c->rpCount[1],
		c->rpCount[2], c->rpCount[3] );

	cdc_puts( "TIME attach_us=" );
	if ( c->attachUs == 0xFFFFFFFFu )
		cdc_puts( "none" );
	else
		cdc_printf( "%lu", (unsigned long)c->attachUs );
	cdc_puts( " first_caps_us=" );
	if ( c->firstCapsUs == 0xFFFFFFFFu )
		cdc_puts( "none" );
	else
		cdc_printf( "%lu", (unsigned long)c->firstCapsUs );
	cdc_printf( " end_us=%lu\r\n", (unsigned long)c->endUs );

	cdc_printf( "COUNT sop=%u caps=%u len_err=%u crc_err=%u hard_reset=%u cable_reset=%u\r\n",
		c->sopPackets, c->capsCopies, c->lenErrors, c->crcErrors, c->hardResets, c->cableResets );
	cdc_printf( "COUNT sop_prime=%u buf_err=%u overrun=%u other=%u\r\n", c->sopPrimePackets, c->bufErrors,
		c->overruns, c->otherPackets );

	if ( c->pdoCount == 0 )
	{
		cdc_puts( "CAPS none\r\n" );
	}
	else
	{
		cdc_puts( "CAPS " );
		print_header_fields( c->capsHeader );
		cdc_puts( "\r\n" );
		cdc_printf( "CAPS crc=%s crc_bytes=%02x %02x %02x %02x%s\r\n", check_name( c->capsCheck ),
			c->capsCrcRaw[0], c->capsCrcRaw[1], c->capsCrcRaw[2], c->capsCrcRaw[3],
			( c->flags & CAP_FLAG_CAPS_CRC_BAD ) ? " (NOT VALID: CRC error)" : "" );
		unsigned pps = 0;
		for ( unsigned i = 0; i < c->pdoCount && i < CAP_MAX_PDOS; i++ )
			pps += print_pdo( i + 1, c->pdo[i] );
		cdc_printf( "PPS_APDOS %u\r\n", pps );
		// D12.
		if ( PD_HDR_REV( c->capsHeader ) < 2 )
			cdc_puts( "NOTE PPS not possible with a Rev 2.0 header\r\n" );
		else if ( pps == 0 )
			cdc_puts( "NOTE No PPS APDO in the first Source_Capabilities. "
					  "A PD R3.3 source can defer PPS APDOs.\r\n" );
	}

	for ( unsigned i = 0; i < c->msgCount && i < CAP_MSG_RECORDS; i++ )
	{
		const cap_msg_t *m = &c->msg[i];
		cdc_printf( "MSG %u t_us=%lu bytes=%u check=%s ", i + 1, (unsigned long)m->timeUs, m->byteCount,
			check_name( m->check ) );
		cdc_printf( "msg_id=%u type=%u objects=%u header=0x%04x\r\n", (unsigned)PD_HDR_MSGID( m->header ),
			(unsigned)PD_HDR_TYPE( m->header ), (unsigned)PD_HDR_NDO( m->header ), m->header );
	}

	if ( c->nonCapsValid )
	{
		cdc_puts( "NONCAPS " );
		print_header_fields( c->nonCapsHeader );
		cdc_puts( "\r\n" );
	}
}

static void report_boot( const log_boot_t *b )
{
	char ver[sizeof( b->fwVersion ) + 1];
	char date[sizeof( b->buildDate ) + 1];
	for ( size_t i = 0; i < sizeof( b->fwVersion ); i++ )
		ver[i] = b->fwVersion[i];
	ver[sizeof( b->fwVersion )] = 0;
	for ( size_t i = 0; i < sizeof( b->buildDate ); i++ )
		date[i] = b->buildDate[i];
	date[sizeof( b->buildDate )] = 0;
	cdc_printf( "BOOT reset=0x%08lx", (unsigned long)b->resetFlags );
	report_reset_flags( b->resetFlags );
	cdc_printf( " fw=%s build=%s\r\n", ver, date );
}

static void report_record( const log_page_t *boot, const log_page_t *cap, uint32_t bootPage, uint32_t capPage )
{
	uint32_t seq = boot ? boot->hdr.seq : cap->hdr.seq;
	cdc_printf( "REC %lu\r\n", (unsigned long)seq );
	if ( boot )
	{
		cdc_printf( "PAGE boot=%lu\r\n", (unsigned long)bootPage );
		report_boot( &boot->boot );
	}
	else
	{
		cdc_puts( "NO BOOT ENTRY\r\n" );
	}
	if ( cap )
	{
		cdc_printf( "PAGE capture=%lu\r\n", (unsigned long)capPage );
		report_capture( &cap->cap );
	}
	else
	{
		cdc_puts( "NO CAPTURE ENTRY (reset or unplug before capture end)\r\n" );
	}
}

void report_dump( void )
{
	uint32_t records = 0;
	uint32_t entries = 0;
	const log_page_t *pendingBoot = 0;
	uint32_t pendingPage = 0;

	// Entries are in append order. A capture entry follows the boot entry with
	// the same sequence number.
	for ( uint32_t i = 0; i < LOG_PAGES; i++ )
	{
		const log_page_t *e = log_entry( i );
		if ( !e )
			continue;
		entries++;
		if ( e->hdr.kind == LOG_KIND_BOOT )
		{
			if ( pendingBoot )
			{
				report_record( pendingBoot, 0, pendingPage, 0 );
				records++;
			}
			pendingBoot = e;
			pendingPage = i;
		}
		else
		{
			if ( pendingBoot && pendingBoot->hdr.seq == e->hdr.seq )
			{
				report_record( pendingBoot, e, pendingPage, i );
			}
			else
			{
				if ( pendingBoot )
				{
					report_record( pendingBoot, 0, pendingPage, 0 );
					records++;
				}
				report_record( 0, e, 0, i );
			}
			records++;
			pendingBoot = 0;
		}
	}
	if ( pendingBoot )
	{
		report_record( pendingBoot, 0, pendingPage, 0 );
		records++;
	}

	if ( log_full() )
		cdc_puts( "LOG FULL\r\n" );
	cdc_printf( "END %lu %lu %lu\r\n", (unsigned long)records, (unsigned long)entries,
		(unsigned long)log_free_pages() );
}
