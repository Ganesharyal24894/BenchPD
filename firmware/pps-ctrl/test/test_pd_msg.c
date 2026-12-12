// Host tests for src/pd/pd_msg: message headers (Revision 3.0,
// MessageID), PDO decode, RDO building (bit fields of PD32 Tables 6.19 and
// 6.21), APDO choice, range checks and rounding.
// Build and run: "make test" in firmware/pps-ctrl/.

#include "../pd_msg.h"
#include "test.h"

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

int main( void )
{
	test_header();
	test_prl();
	test_pdo();
	test_rdo();
	test_round_select();
	return test_summary();
}
