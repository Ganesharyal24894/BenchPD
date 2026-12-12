// Host tests for the sink policy engine with a PHY stub (attach, 5 V
// request, PPS set point, keep-alive, Accept, Reject, Wait, PS_RDY,
// Soft_Reset, Hard Reset, timeouts, Get_Sink_Cap, Not_Supported, collision
// avoidance), the status text and the console line input. The tests drive
// the engine through console_exec() and check the reply text.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "app/console.h"
#include "app/ctl.h"
#include "lib/out.h"
#include "pd/pd_msg.h"
#include "pd/pd_policy.h"
#include "sink_fixture.h"
#include "test.h"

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
	ctl_init( &s_pe, 0 );
	console_init();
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

int main( void )
{
	test_policy_attach();
	test_policy_pps();
	test_policy_refuse();
	test_policy_reject_wait();
	test_policy_timeouts();
	test_policy_messages();
	test_policy_collision();
	test_status_text();
	return test_summary();
}
