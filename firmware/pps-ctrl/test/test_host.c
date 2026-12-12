// Host tests for the pps-ctrl firmware logic (no board).
//
// It tests: CRC-32, message headers (Revision 3.0, MessageID), PDO decode,
// RDO building (bit fields of PD32 Tables 6.19 and 6.21), APDO choice and
// range checks, rounding, the command parser, and the sink policy engine
// with a PHY stub (attach, 5 V request, PPS set point, keep-alive, Accept,
// Reject, Wait, PS_RDY, Soft_Reset, Hard Reset, timeouts, Get_Sink_Cap,
// Not_Supported, collision avoidance).
// Fixtures: the PDOs of the owner's charger from the S7 bench test
// (notes/pd-detect/s7-results.md).
// Build and run: "make test" in firmware/pps-ctrl/.

#include <stdio.h>
#include <string.h>

#include "../cmd.h"
#include "../console.h"
#include "../crc32.h"
#include "../out.h"
#include "../pd_msg.h"
#include "../pd_policy.h"
#include "stub_phy.h"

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

// S7 bench capture: header 0x51a1, 5 PDOs.
static const uint32_t BENCH_PDO[5] = { 0x0801912cu, 0x0002d12cu, 0x0003c0fau, 0xc076213cu, 0xc0dc2137u };
#define BENCH_CAPS_HDR 0x51a1u

// Output ring as a string (drains the ring).
static char s_text[8192];
static const char *take_text( void )
{
	int n = out_take( s_text, (int)sizeof( s_text ) - 1 );
	s_text[n] = 0;
	return s_text;
}

// ---------------------------------------------------------------- CRC

static uint32_t crc_bits( const uint8_t *d, size_t len )
{
	// Bit loop of firmware/pd-detect/crc32.c (bench-proven).
	uint32_t reg = 0xFFFFFFFFu;
	for ( size_t i = 0; i < len; i++ )
	{
		reg ^= d[i];
		for ( int b = 0; b < 8; b++ )
			reg = ( reg >> 1 ) ^ ( 0xEDB88320u & ( 0u - ( reg & 1u ) ) );
	}
	return ~reg;
}

static void test_crc( void )
{
	const uint8_t check[] = "123456789";
	CHECK( crc32( check, 9 ) == 0xCBF43926u ); // standard CRC-32 check value

	uint8_t buf[40];
	for ( int i = 0; i < 40; i++ )
		buf[i] = (uint8_t)( i * 37 + 11 );
	for ( size_t n = 0; n <= 36; n++ )
		CHECK( crc32( buf, n ) == crc_bits( buf, n ) );

	// A real message: the bench Source_Capabilities with its CRC bytes
	// "3c c9 7b 67" (s7-results.md).
	uint8_t msg[26];
	msg[0] = BENCH_CAPS_HDR & 0xFF;
	msg[1] = BENCH_CAPS_HDR >> 8;
	for ( int i = 0; i < 5; i++ )
		for ( int b = 0; b < 4; b++ )
			msg[2 + 4 * i + b] = (uint8_t)( BENCH_PDO[i] >> ( 8 * b ) );
	msg[22] = 0x3c;
	msg[23] = 0xc9;
	msg[24] = 0x7b;
	msg[25] = 0x67;
	CHECK( crc32_check( msg, 26 ) );
	msg[5] ^= 1;
	CHECK( !crc32_check( msg, 26 ) );
}

// ---------------------------------------------------------------- headers

static void test_header( void )
{
	// Request, MessageID 0, Revision 3.0: NDO 1 (bit 12), rev 10b (bit 7),
	// type 2. Sink (bit 8 = 0), UFP (bit 5 = 0), not extended.
	CHECK( pd_header( PD_DATA_REQUEST, 1, 0, PD_REV_30 ) == 0x1082u );
	CHECK( pd_header( PD_DATA_REQUEST, 1, 3, PD_REV_30 ) == 0x1682u );
	CHECK( pd_header( PD_DATA_REQUEST, 1, 7, PD_REV_30 ) == 0x1E82u );
	uint16_t h = pd_header( PD_DATA_REQUEST, 1, 5, PD_REV_30 );
	CHECK( PD_HDR_TYPE( h ) == 2 && PD_HDR_NDO( h ) == 1 && PD_HDR_MSGID( h ) == 5 );
	CHECK( PD_HDR_REV( h ) == PD_REV_30 && PD_HDR_PROLE( h ) == 0 && PD_HDR_DROLE( h ) == 0 );
	CHECK( PD_HDR_EXT( h ) == 0 );

	// GoodCRC to the bench Source_Capabilities (MessageID 0, rev 3.x).
	CHECK( pd_goodcrc_header( BENCH_CAPS_HDR ) == 0x0081u );
	// GoodCRC to MessageID 6, rev 3.x: 0x0C81.
	CHECK( pd_goodcrc_header( 0x51a1u | ( 6u << 9 ) ) == 0x0C81u );
	// GoodCRC to a Revision 2.0 message: rev 01b.
	CHECK( pd_goodcrc_header( 0x1161u ) == 0x0041u );
	// Revision 1.0 (00b) is read as 2.0.
	CHECK( pd_goodcrc_header( 0x1121u ) == 0x0041u );

	CHECK( pd_sink_rev( BENCH_CAPS_HDR ) == PD_REV_30 );
	CHECK( pd_sink_rev( 0x1161u ) == PD_REV_20 );
	CHECK( pd_sink_rev( 0x11E1u ) == PD_REV_30 ); // reserved 11b -> 3.0

	CHECK( pd_is_ctrl( 0x0083u, PD_CTRL_ACCEPT ) );
	CHECK( !pd_is_ctrl( 0x1083u, PD_CTRL_ACCEPT ) ); // NDO 1: data message
	CHECK( !pd_is_ctrl( 0x8083u, PD_CTRL_ACCEPT ) ); // extended
}

static void test_prl( void )
{
	pd_prl_t p;
	prl_reset( &p );
	CHECK( p.txId == 0 && p.rxId == -1 );
	for ( int i = 0; i < 7; i++ )
		prl_tx_done( &p );
	CHECK( p.txId == 7 );
	prl_tx_done( &p );
	CHECK( p.txId == 0 ); // nMessageIDCount 7

	// Duplicate detection (PD32 7.32.3).
	CHECK( prl_rx_check( &p, 0x51a1u ) );  // ID 0, first: new
	CHECK( !prl_rx_check( &p, 0x51a1u ) ); // same ID: retry
	CHECK( prl_rx_check( &p, 0x01a3u | ( 1u << 9 ) ) ); // ID 1: new

	// Soft_Reset (ID 0) resets the counter and is always new.
	p.txId = 4;
	CHECK( prl_rx_check( &p, 0x01adu ) );
	CHECK( p.txId == 0 && p.rxId == 0 );
	// Next source message after Soft_Reset has ID 1 (the source counter
	// went to 0 for the Soft_Reset, then 1).
	CHECK( prl_rx_check( &p, 0x51a1u | ( 1u << 9 ) ) );
}

// ---------------------------------------------------------------- PDO / RDO

static void test_pdo( void )
{
	pd_pdo_info_t i;
	pd_pdo_decode( BENCH_PDO[0], &i );
	CHECK( i.kind == PDO_KIND_FIXED && i.maxMv == 5000 && i.maxMa == 3000 );
	pd_pdo_decode( BENCH_PDO[1], &i );
	CHECK( i.kind == PDO_KIND_FIXED && i.maxMv == 9000 && i.maxMa == 3000 );
	pd_pdo_decode( BENCH_PDO[2], &i );
	CHECK( i.kind == PDO_KIND_FIXED && i.maxMv == 12000 && i.maxMa == 2500 );
	pd_pdo_decode( BENCH_PDO[3], &i );
	CHECK( i.kind == PDO_KIND_PPS && i.minMv == 3300 && i.maxMv == 5900 && i.maxMa == 3000 );
	pd_pdo_decode( BENCH_PDO[4], &i );
	CHECK( i.kind == PDO_KIND_PPS && i.minMv == 3300 && i.maxMv == 11000 && i.maxMa == 2750 );
	pd_pdo_decode( 0xD0000000u, &i ); // APDO type 01b (EPR AVS), bits 29:28
	CHECK( i.kind == PDO_KIND_APDO );
}

static void test_rdo( void )
{
	// Fixed RDO, PDO 1, 3.00 A (PD32 Table 6.19): pos 1 << 28, No USB
	// Suspend bit 24, 300 in bits 19:10 and 9:0.
	uint32_t r = pd_rdo_fixed( 1, 3000 );
	CHECK( r == 0x1104B12Cu );
	CHECK( ( ( r >> 10 ) & 0x3FFu ) == 300u && ( r & 0x3FFu ) == 300u );
	CHECK( ( r & ( 1u << 25 ) ) == 0 ); // USB Communications Capable = 0
	CHECK( ( r & ( 1u << 26 ) ) == 0 ); // Capability Mismatch = 0

	// PPS RDO, APDO 5, 9.00 V, 1.50 A (PD32 Table 6.21).
	r = pd_rdo_pps( 5, 9000, 1500 );
	CHECK( r == 0x5103841Eu );
	CHECK( ( r >> 28 ) == 5u );                 // bits 31:28 Object Position
	CHECK( ( ( r >> 9 ) & 0xFFFu ) == 450u );   // bits 20:9, 20 mV units
	CHECK( ( r & 0x7Fu ) == 30u );              // bits 6:0, 50 mA units
	CHECK( ( ( r >> 7 ) & 3u ) == 0u );         // bits 8:7 reserved
	CHECK( ( r & ( 1u << 21 ) ) == 0 );         // bit 21 reserved
	CHECK( ( r & ( 1u << 24 ) ) != 0 );         // No USB Suspend
	CHECK( ( r & ( 0xFu << 22 ) & ~( 1u << 24 ) ) == 0 ); // bits 22, 23, 25 = 0
	CHECK( RDO_POS( r ) == 5 && RDO_PPS_MV( r ) == 9000 && RDO_PPS_MA( r ) == 1500 );

	// Top of the field ranges: 21.00 V (1050), 5.00 A (100).
	r = pd_rdo_pps( 7, 21000, 5000 );
	CHECK( ( ( r >> 9 ) & 0xFFFu ) == 1050u && ( r & 0x7Fu ) == 100u && ( r >> 28 ) == 7u );

	r = pd_rdo_pps( 4, 5000, 2000 );
	CHECK( r == 0x4101F428u );

	// Sink_Capabilities PDO (PD32 Table 6.9): fixed, 5 V, 3 A.
	uint32_t s = pd_sink_pdo_5v();
	CHECK( ( s >> 30 ) == 0 && ( ( s >> 10 ) & 0x3FFu ) == 100u && ( s & 0x3FFu ) == 300u );
	CHECK( ( s & 0x3FF00000u ) == 0 ); // all flags 0
}

static void test_round_select( void )
{
	CHECK( pd_round_step( 9000, 20 ) == 9000 );
	CHECK( pd_round_step( 9009, 20 ) == 9000 );
	CHECK( pd_round_step( 9010, 20 ) == 9020 ); // half step goes up
	CHECK( pd_round_step( 3290, 20 ) == 3300 );
	CHECK( pd_round_step( 1024, 50 ) == 1000 );
	CHECK( pd_round_step( 1025, 50 ) == 1050 );
	CHECK( pd_round_step( 975, 50 ) == 1000 );

	pd_sel_t s;
	pd_select_apdo( BENCH_PDO, 5, 9000, 1500, &s );
	CHECK( s.result == SEL_OK && s.pos == 5 );
	// 5.00 V 2.00 A: both APDOs cover it; the lower maximum voltage wins.
	pd_select_apdo( BENCH_PDO, 5, 5000, 2000, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	// 5.00 V 2.90 A: only APDO 4 (3.00 A).
	pd_select_apdo( BENCH_PDO, 5, 5000, 2900, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	// 9.00 V 2.90 A: APDO 5 has 2.75 A only.
	pd_select_apdo( BENCH_PDO, 5, 9000, 2900, &s );
	CHECK( s.result == SEL_I_HIGH && s.pos == 0 && s.limit == 2750 );
	// Edges of the ranges.
	pd_select_apdo( BENCH_PDO, 5, 3300, 1000, &s );
	if ( PPS_V_FLOOR_MV <= 3300u )
		CHECK( s.result == SEL_OK && s.pos == 4 );
	else
		CHECK( s.result == SEL_V_RANGE );
	if ( PPS_V_FLOOR_MV == 4000u )
	{
		pd_select_apdo( BENCH_PDO, 5, 4000, 1000, &s );
		CHECK( s.result == SEL_OK && s.pos == 4 );
		pd_select_apdo( BENCH_PDO, 5, 3980, 1000, &s );
		CHECK( s.result == SEL_V_RANGE );
	}
	pd_select_apdo( BENCH_PDO, 5, 11000, 2750, &s );
	CHECK( s.result == SEL_OK && s.pos == 5 );
	pd_select_apdo( BENCH_PDO, 5, 5900, 3000, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	pd_select_apdo( BENCH_PDO, 5, 5920, 3000, &s );
	CHECK( s.result == SEL_I_HIGH ); // only APDO 5 covers 5.92 V
	pd_select_apdo( BENCH_PDO, 5, 3280, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 11020, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 12000, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 9000, 950, &s );
	CHECK( s.result == SEL_I_LOW );
	pd_select_apdo( BENCH_PDO, 5, 9010, 1000, &s );
	CHECK( s.result == SEL_BAD_STEP );
	pd_select_apdo( BENCH_PDO, 3, 9000, 1500, &s ); // fixed PDOs only
	CHECK( s.result == SEL_NO_PPS );
	CHECK( pd_pps_low_mv( 3300 ) == ( PPS_V_FLOOR_MV > 3300u ? PPS_V_FLOOR_MV : 3300u ) );
}

// ---------------------------------------------------------------- parser

static void test_cmd( void )
{
	uint32_t v;
	CHECK( cmd_parse_milli( "9.00", 4, &v ) == 0 && v == 9000 );
	CHECK( cmd_parse_milli( "9", 1, &v ) == 0 && v == 9000 );
	CHECK( cmd_parse_milli( "9.5", 3, &v ) == 0 && v == 9500 );
	CHECK( cmd_parse_milli( "9.005", 5, &v ) == 0 && v == 9005 );
	CHECK( cmd_parse_milli( ".5", 2, &v ) == 0 && v == 500 );
	CHECK( cmd_parse_milli( "9.0001", 6, &v ) != 0 );
	CHECK( cmd_parse_milli( "9..0", 4, &v ) != 0 );
	CHECK( cmd_parse_milli( "-1", 2, &v ) != 0 );
	CHECK( cmd_parse_milli( "1e3", 3, &v ) != 0 );
	CHECK( cmd_parse_milli( ".", 1, &v ) != 0 );
	CHECK( cmd_parse_milli( "", 0, &v ) != 0 );
	CHECK( cmd_parse_milli( "99999999999", 11, &v ) != 0 );

	cmd_t c;
	cmd_parse( "set 9.00 1.50", &c );
	CHECK( c.kind == CMD_SET && c.mv == 9000 && c.ma == 1500 );
	cmd_parse( "  SET   5   2  ", &c );
	CHECK( c.kind == CMD_SET && c.mv == 5000 && c.ma == 2000 );
	cmd_parse( "set 9", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set 9 1 2", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set a 1", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "set 31 1", &c );
	CHECK( c.kind == CMD_ERROR ); // above CMD_MAX_MV
	cmd_parse( "set 9 11", &c );
	CHECK( c.kind == CMD_ERROR ); // above CMD_MAX_MA
	cmd_parse( "5v", &c );
	CHECK( c.kind == CMD_5V );
	cmd_parse( "5V", &c );
	CHECK( c.kind == CMD_5V );
	cmd_parse( "5v now", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "status", &c );
	CHECK( c.kind == CMD_STATUS );
	cmd_parse( "Caps", &c );
	CHECK( c.kind == CMD_CAPS );
	cmd_parse( "help", &c );
	CHECK( c.kind == CMD_HELP );
	cmd_parse( "", &c );
	CHECK( c.kind == CMD_NONE );
	cmd_parse( "   ", &c );
	CHECK( c.kind == CMD_NONE );
	cmd_parse( "reboot", &c );
	CHECK( c.kind == CMD_ERROR );
	cmd_parse( "settings", &c );
	CHECK( c.kind == CMD_ERROR );
}

// ---------------------------------------------------------------- policy

static pe_t s_pe;

static void step( void )
{
	pe_step( &s_pe, stub_now );
}

static const stub_tx_t *last_tx( void )
{
	return stub_ntx ? &stub_tx[stub_ntx - 1] : 0;
}

static void give_caps( const uint32_t *pdo, uint8_t n, uint16_t hdr )
{
	stub_rx( (uint16_t)( ( hdr & 0x8FFFu ) | ( (uint16_t)n << 12 ) ), n, pdo );
}

// Attach, Source_Capabilities, 5 V request, Accept, PS_RDY.
static void bring_up( void )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	console_init( &s_pe, 0x08000000u );
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	stub_now += 5;
	step();
	CHECK( s_pe.state == PE_WAIT_PS_RDY );
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	stub_now += 100;
	step();
	CHECK( s_pe.state == PE_READY );
}

// Make the source answer the last Request with Accept and PS_RDY.
static void accept_and_ready( void )
{
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	stub_now += 5;
	step();
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	stub_now += 100;
	step();
}

static void test_policy_attach( void )
{
	bring_up();
	// The first Request is the fixed 5 V PDO 1, Revision 3.0, MessageID 0.
	CHECK( stub_ntx == 1 );
	CHECK( stub_tx[0].header == 0x1082u );
	CHECK( stub_tx[0].nobj == 1 && stub_tx[0].obj[0] == 0x1104B12Cu );
	CHECK( s_pe.active.kind == CT_FIXED && s_pe.active.mv == 5000 && s_pe.active.ma == 3000 );
	CHECK( s_pe.c.accept == 1 && s_pe.c.psRdy == 1 );

	// No keep-alive in a fixed contract.
	stub_now += 20000;
	step();
	CHECK( stub_ntx == 1 );

	// A retry of the same caps message is dropped by the PHY (not here),
	// but a second caps message (new ID) gets a new Request.
	(void)take_text();
}

static void test_policy_pps( void )
{
	bring_up();
	console_exec( "set 9.00 1.50" );
	CHECK( strstr( take_text(), "OK request PPS APDO5 9.00V 1.50A" ) != 0 );
	CHECK( stub_ntx == 1 ); // the Request goes out in pe_step, not in the command
	step();
	CHECK( stub_ntx == 2 );
	CHECK( last_tx()->obj[0] == 0x5103841Eu );
	CHECK( last_tx()->header == 0x1282u ); // MessageID 1
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 9000 && s_pe.active.ma == 1500 );
	CHECK( !s_pe.targetPending );

	// Keep-alive: not before 5 s, then the same RDO.
	uint32_t t0 = s_pe.readyMs;
	stub_now = t0 + 4999;
	step();
	CHECK( stub_ntx == 2 );
	stub_now = t0 + 5000;
	step();
	CHECK( stub_ntx == 3 && last_tx()->obj[0] == 0x5103841Eu );
	CHECK( s_pe.c.keepAlive == 1 );
	accept_and_ready();
	// 5 minutes of keep-alives with no reset.
	for ( int i = 0; i < 60; i++ )
	{
		stub_now = s_pe.readyMs + 5000;
		step();
		accept_and_ready();
	}
	CHECK( s_pe.c.keepAlive == 61 );
	CHECK( s_pe.c.hardResetTx == 0 && s_pe.state == PE_READY );
	CHECK( s_pe.active.kind == CT_PPS );

	// Back to 5 V.
	console_exec( "5v" );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_FIXED );
	int n = stub_ntx;
	stub_now += 6000;
	step();
	CHECK( stub_ntx == n ); // no keep-alive at 5 V
	console_exec( "5v" );
	CHECK( strstr( take_text(), "already fixed 5 V" ) != 0 );
}

static void test_policy_refuse( void )
{
	bring_up();
	int n = stub_ntx;
	const char *bad[] = { "set 12 1", "set 3.2 1", "set 9 0.9", "set 9 2.9", "set 11.02 1", "set 9" };
	for ( unsigned i = 0; i < sizeof( bad ) / sizeof( bad[0] ); i++ )
	{
		console_exec( bad[i] );
		step();
		stub_now += 10;
		step();
	}
	CHECK( stub_ntx == n ); // no Request for any refused command
	const char *t = take_text();
	CHECK( strstr( t, "REFUSED 12.00V 1.00A: no PPS APDO covers this voltage" ) != 0 );
	CHECK( strstr( t, "REFUSED 9.00V 2.90A: current above the APDO maximum of 2.75A" ) != 0 );
	CHECK( strstr( t, "REFUSED 9.00V 0.90A: 1.00A is the lowest current limit" ) != 0 );
	CHECK( strstr( t, "ERROR use: set" ) != 0 );
	CHECK( s_pe.active.kind == CT_FIXED );

	// Rounding before the check: 3.29 V -> 3.30 V is allowed, 0.975 A ->
	// 1.00 A is allowed (only with the default floor).
	if ( PPS_V_FLOOR_MV <= 3300u )
	{
		console_exec( "set 3.29 0.975" );
		CHECK( strstr( take_text(), "OK request PPS APDO4 3.30V 1.00A" ) != 0 );
		step();
		CHECK( last_tx()->obj[0] == pd_rdo_pps( 4, 3300, 1000 ) );
	}

	// Busy: a set during negotiation is refused.
	bring_up();
	console_exec( "set 9 1.5" );
	step(); // Request out, WAIT_ACCEPT
	n = stub_ntx;
	console_exec( "set 5 1.5" );
	CHECK( strstr( take_text(), "negotiation in progress" ) != 0 );
	CHECK( stub_ntx == n );

	// No caps yet.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	console_init( &s_pe, 0 );
	step();
	console_exec( "set 9 1.5" );
	CHECK( strstr( take_text(), "no Source_Capabilities yet" ) != 0 );
	CHECK( stub_ntx == 0 );

	// PD 2.0 source: no PPS.
	stub_reset();
	pe_init( &s_pe );
	step();
	give_caps( BENCH_PDO, 1, 0x1161u ); // rev 01b
	step();
	CHECK( stub_ntx == 1 && PD_HDR_REV( last_tx()->header ) == PD_REV_20 );
	accept_and_ready();
	console_exec( "set 9 1.5" );
	CHECK( strstr( take_text(), "PD 2.0" ) != 0 );
	CHECK( stub_ntx == 1 );
}

static void test_policy_reject_wait( void )
{
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED && !s_pe.targetPending );
	CHECK( s_pe.c.reject == 1 );
	int n = stub_ntx;
	stub_now += 10000;
	step();
	CHECK( stub_ntx == n ); // no new Request after Reject

	// Wait: request again after tSinkRequest, not before.
	console_exec( "set 9 1.5" );
	step();
	n = stub_ntx;
	stub_rx_ctrl( PD_CTRL_WAIT );
	step();
	CHECK( s_pe.state == PE_READY && s_pe.c.wait == 1 );
	stub_now += T_SINK_REQUEST_MS - 1;
	step();
	CHECK( stub_ntx == n );
	stub_now += 1;
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == 0x5103841Eu );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS );

	// Reject of a keep-alive: go to 5 V (the same Request must not repeat).
	stub_now = s_pe.readyMs + 5000;
	step();
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
}

static void test_policy_timeouts( void )
{
	// No Accept: Hard Reset after tSenderResponse.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	stub_now += T_SENDER_RESPONSE_MS + 1;
	step();
	CHECK( last_tx()->hardReset && s_pe.c.hardResetTx == 1 );
	CHECK( s_pe.state == PE_WAIT_CAPS && s_pe.active.kind == CT_NONE && s_pe.target.kind == CT_FIXED );

	// No PS_RDY: Hard Reset after tPSTransition.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	stub_now += T_PS_TRANSITION_MS;
	step();
	CHECK( !last_tx()->hardReset );
	stub_now += 1;
	step();
	CHECK( last_tx()->hardReset );

	// No GoodCRC for the Request: Soft_Reset, then (no GoodCRC) Hard Reset.
	bring_up();
	stub_txResult = PHY_TX_FAIL;
	console_exec( "set 9 1.5" );
	step();
	CHECK( last_tx()->hardReset );
	CHECK( stub_tx[stub_ntx - 2].header == pd_header( PD_CTRL_SOFT_RESET, 0, 0, PD_REV_30 ) );
	CHECK( s_pe.c.txFail == 2 && s_pe.c.softResetTx == 1 );

	// After the MCU restart with VBUS on: no caps -> Soft_Reset after
	// tTypeCSinkWaitCap, Accept, caps -> 5 V.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	step();
	stub_now += T_SINK_WAIT_CAP_MS;
	step();
	CHECK( stub_ntx == 0 );
	stub_now += 1;
	step();
	CHECK( stub_ntx == 1 && stub_tx[0].header == pd_header( PD_CTRL_SOFT_RESET, 0, 0, PD_REV_30 ) );
	CHECK( s_pe.state == PE_WAIT_SR_ACCEPT );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );

	// Non-PD source: Soft_Reset fails -> Hard Reset; then at most
	// nHardResetCount + 1 Hard Resets in total, then silence.
	stub_reset();
	pe_init( &s_pe );
	stub_txResult = PHY_TX_FAIL;
	step();
	for ( int i = 0; i < 20; i++ )
	{
		stub_now += T_SINK_WAIT_CAP_MS + 1;
		step();
	}
	CHECK( s_pe.c.softResetTx == 1 );
	CHECK( s_pe.c.hardResetTx == N_HARD_RESET_COUNT + 1u );
	CHECK( s_pe.gaveUp );
}

static void test_policy_messages( void )
{
	bring_up();
	// Get_Sink_Cap -> Sink_Capabilities with one fixed 5 V PDO.
	stub_rx_ctrl( PD_CTRL_GET_SINK_CAP );
	step();
	CHECK( PD_HDR_TYPE( last_tx()->header ) == PD_DATA_SINK_CAP && last_tx()->nobj == 1 );
	CHECK( last_tx()->obj[0] == pd_sink_pdo_5v() );

	// Unsupported requests -> Not_Supported (Revision 3.0).
	uint8_t types[] = { PD_CTRL_GET_SOURCE_CAP, PD_CTRL_DR_SWAP, PD_CTRL_PR_SWAP, PD_CTRL_VCONN_SWAP, 0x12u,
		0x18u, 0x00u };
	for ( unsigned i = 0; i < sizeof( types ); i++ )
	{
		int n = stub_ntx;
		stub_rx_ctrl( types[i] );
		step();
		CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_NOT_SUPPORTED ) );
	}
	// Structured VDM (Discover Identity) -> Not_Supported.
	uint32_t vdm = 0xFF008001u;
	stub_rx( (uint16_t)( ( 1u << 12 ) | ( 3u << 9 ) | 0x01a0u | PD_DATA_VENDOR_DEFINED ), 1, &vdm );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_NOT_SUPPORTED ) );
	// Extended message -> Not_Supported.
	uint32_t ext = 0;
	stub_rx( (uint16_t)( 0x8000u | ( 1u << 12 ) | ( 4u << 9 ) | 0x01a0u | 0x01u ), 1, &ext );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_NOT_SUPPORTED ) );
	// Alert and Ping: no reply.
	int n = stub_ntx;
	uint32_t ado = 0x02000000u;
	stub_rx( (uint16_t)( ( 1u << 12 ) | ( 5u << 9 ) | 0x01a0u | PD_DATA_ALERT ), 1, &ado );
	stub_rx_ctrl( PD_CTRL_PING );
	step();
	CHECK( stub_ntx == n );
	// Unexpected Accept in Ready -> Soft_Reset (PD32 Table 7.1).
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_SOFT_RESET ) );
	CHECK( s_pe.state == PE_WAIT_SR_ACCEPT );

	// Soft_Reset from the source: Accept with MessageID 0, then caps,
	// Request with MessageID 1. The PPS set point stays.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	accept_and_ready();
	stub_prl.txId = 5;
	prl_reset( &stub_prl ); // the PHY does this when it receives Soft_Reset
	stub_rx_ctrl( PD_CTRL_SOFT_RESET );
	step();
	CHECK( last_tx()->header == pd_header( PD_CTRL_ACCEPT, 0, 0, PD_REV_30 ) );
	CHECK( s_pe.state == PE_WAIT_CAPS && s_pe.c.softResetRx == 1 );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->header == 0x1282u && last_tx()->obj[0] == 0x5103841Eu );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS );

	// New caps without the APDO: back to 5 V.
	give_caps( BENCH_PDO, 3, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( strstr( take_text(), "Back to 5 V" ) != 0 );

	// Hard Reset from the source: start again at 5 V.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	accept_and_ready();
	stub_hardResets = 1;
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS && s_pe.active.kind == CT_NONE && s_pe.target.kind == CT_FIXED );
	CHECK( s_pe.c.hardResetRx == 1 );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->header == 0x1082u && last_tx()->obj[0] == 0x1104B12Cu );

	// Unexpected message during the power transition -> Hard Reset.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	CHECK( last_tx()->hardReset );

	// The Request for the capabilities is discarded by an incoming
	// message: it goes again in the next step.
	stub_reset();
	pe_init( &s_pe );
	step();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	stub_txResult = PHY_TX_DISCARDED;
	step();
	CHECK( stub_ntx == 1 && s_pe.state == PE_WAIT_CAPS && s_pe.capsReqDue );
	stub_txResult = PHY_TX_OK;
	step();
	CHECK( stub_ntx == 2 && last_tx()->obj[0] == 0x1104B12Cu && s_pe.state == PE_WAIT_ACCEPT );
	CHECK( !s_pe.capsReqDue );

	// Caps without a fixed 5 V PDO 1: no Request.
	stub_reset();
	pe_init( &s_pe );
	step();
	give_caps( &BENCH_PDO[1], 1, BENCH_CAPS_HDR ); // 9 V first
	step();
	CHECK( stub_ntx == 0 && s_pe.state == PE_WAIT_CAPS );
}

static void test_policy_collision( void )
{
	bring_up();
	console_exec( "set 9 1.5" );
	stub_txOk = false; // Rp = SinkTxNG
	int n = stub_ntx;
	step();
	CHECK( stub_ntx == n && s_pe.c.sinkTxNg == 1 );
	// Rp is checked at most once per ms while it is SinkTxNG.
	int calls = stub_txOkCalls;
	step();
	step();
	CHECK( stub_txOkCalls == calls );
	stub_now += 1;
	step();
	CHECK( stub_txOkCalls == calls + 1 );
	stub_now += 30;
	step();
	CHECK( stub_ntx == n );
	stub_txOk = true;
	stub_now += 1;
	step();
	CHECK( stub_ntx == n + 1 );
	accept_and_ready();

	// Keep-alive with SinkTxNG: waits, then goes out at T_PPS_FORCE_MS.
	stub_txOk = false;
	n = stub_ntx;
	stub_now = s_pe.readyMs + 5000;
	step();
	CHECK( stub_ntx == n );
	stub_now = s_pe.readyMs + T_PPS_FORCE_MS - 1;
	step();
	CHECK( stub_ntx == n );
	stub_now = s_pe.readyMs + T_PPS_FORCE_MS;
	step();
	CHECK( stub_ntx == n + 1 && s_pe.c.sinkTxForced == 1 );

	// Responses do not wait for SinkTxOK.
	accept_and_ready();
	n = stub_ntx;
	stub_rx_ctrl( PD_CTRL_GET_SINK_CAP );
	step();
	CHECK( stub_ntx == n + 1 );
	stub_txOk = true;
}

static void test_status_text( void )
{
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	accept_and_ready();
	(void)take_text();
	console_exec( "status" );
	const char *t = take_text();
	CHECK( strstr( t, "RESET 0x08000000 POR" ) != 0 );
	CHECK( strstr( t, "PDO 4 PPS 3.30-5.90V 3.00A" ) != 0 );
	CHECK( strstr( t, "PDO 5 PPS 3.30-11.00V 2.75A" ) != 0 );
	CHECK( strstr( t, "PDO 1 FIXED 5.00V 3.00A" ) != 0 );
	CHECK( strstr( t, "CONTRACT PPS PDO5 9.00V 1.50A" ) != 0 );
	CHECK( strstr( t, "SETPOINT PPS PDO5 9.00V 1.50A" ) != 0 );
	CHECK( strstr( t, "accept=2" ) != 0 && strstr( t, "keepalive=0" ) != 0 );
	CHECK( strstr( t, "hard_reset_rx=0 hard_reset_tx=0" ) != 0 );
	console_exec( "caps" );
	CHECK( strstr( take_text(), "CAPS rev=3.0 pdos=5" ) != 0 );

	// Line input: bytes, backspace, CR, too long line.
	const char *in = "capx\bs\r";
	for ( const char *p = in; *p; p++ )
		console_rx_byte( (uint8_t)*p );
	console_poll();
	CHECK( strstr( take_text(), "> caps" ) != 0 );
	for ( int i = 0; i < 80; i++ )
		console_rx_byte( 'a' );
	console_rx_byte( '\n' );
	console_poll();
	CHECK( strstr( take_text(), "line too long" ) != 0 );
}

static void test_out_ring( void )
{
	out_init();
	char big[300];
	memset( big, 'x', sizeof( big ) - 1 );
	big[sizeof( big ) - 1] = 0;
	for ( int i = 0; i < 10; i++ )
		out_puts( big );
	CHECK( out_dropped() > 0 ); // ring full: text dropped, no wait
	CHECK( out_take( s_text, (int)sizeof( s_text ) ) == (int)OUT_RING_SIZE - 1 );
	out_init();
}

int main( void )
{
	test_crc();
	test_header();
	test_prl();
	test_pdo();
	test_rdo();
	test_round_select();
	test_cmd();
	test_policy_attach();
	test_policy_pps();
	test_policy_refuse();
	test_policy_reject_wait();
	test_policy_timeouts();
	test_policy_messages();
	test_policy_collision();
	test_status_text();
	test_out_ring();
	printf( "host tests: %d passed, %d failed\n", s_pass, s_fail );
	return s_fail ? 1 : 0;
}
