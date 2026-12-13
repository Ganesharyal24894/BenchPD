// Host tests for the sink policy engine with a PHY stub (attach, 5 V
// request, PPS set point, keep-alive, Accept, Reject, Wait, PS_RDY,
// Soft_Reset, Hard Reset, timeouts, Get_Sink_Cap, Not_Supported, collision
// avoidance, scan with Get_Source_Cap), the status text and the console line input. The tests drive
// the engine through console_exec() and check the reply text.
// Build and run: "make test" in firmware/pps-ctrl/.

#include <string.h>

#include "app/console.h"
#include "app/ctl.h"
#include "app/settings.h"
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
	// Reduced caps (fix A): one Get_Source_Cap; the PD 2.0 source sends
	// the same caps again, and the sink requests 5 V again.
	CHECK( stub_ntx == 2 && s_pe.state == PE_WAIT_SRC_CAP );
	give_caps( BENCH_PDO, 1, 0x1161u );
	step();
	accept_and_ready();
	CHECK( stub_ntx == 3 && s_pe.state == PE_READY );
	console_exec( "set 9 1.5" );
	CHECK( strstr( take_text(), "PD 2.0" ) != 0 );
	CHECK( stub_ntx == 3 );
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

// Ready at PPS 9.00 V 1.50 A (APDO 5).
static void ready_pps( void )
{
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS && s_pe.state == PE_READY );
	(void)take_text();
}

// All PPS Requests that the sink sent are inside the effective range of
// the limits now in s_pe (control panel D36, proof).
static bool rdos_inside( int from )
{
	for ( int i = from; i < stub_ntx; i++ )
	{
		const stub_tx_t *t = &stub_tx[i];
		if ( t->hardReset || t->nobj != 1 || PD_HDR_TYPE( t->header ) != PD_DATA_REQUEST )
			continue;
		uint32_t rdo = t->obj[0];
		uint8_t pos = RDO_POS( rdo );
		pd_pdo_info_t info;
		pd_pdo_decode( s_pe.pdo[pos - 1u], &info );
		if ( info.kind != PDO_KIND_PPS )
			continue;
		uint16_t mv = RDO_PPS_MV( rdo ), ma = RDO_PPS_MA( rdo );
		if ( ma > pd_pps_eff_max_ma( s_pe.pdo, s_pe.npdo, &s_pe.user, mv ) )
		{
			printf( "  PPS Request %u mV %u mA outside the limits\n", mv, ma );
			return false;
		}
	}
	return true;
}

static void limits( bool on, uint16_t minMv, uint16_t maxMv, uint16_t maxMa )
{
	pps_user_t u = { on, minMv, maxMv, maxMa };
	pe_set_user_limits( &s_pe, &u );
}

// User limits in the policy (control panel D34, D36, D38, D42).
static void test_policy_limits( void )
{
	pd_sel_t sel;
	// PE_REQ_SAME: the active PPS set point sends nothing; it also
	// cancels another pending target.
	ready_pps();
	int n = stub_ntx;
	CHECK( pe_request_pps( &s_pe, 9000, 1500, &sel ) == PE_REQ_SAME && !s_pe.targetPending );
	step();
	CHECK( stub_ntx == n );
	CHECK( pe_request_pps( &s_pe, 5000, 1500, &sel ) == PE_REQ_OK && s_pe.targetPending );
	CHECK( pe_request_pps( &s_pe, 9000, 1500, &sel ) == PE_REQ_SAME && !s_pe.targetPending );
	CHECK( s_pe.target.rdo == s_pe.active.rdo );
	step();
	CHECK( stub_ntx == n );
	CHECK( pe_request_pps( &s_pe, 9000, 1450, &sel ) == PE_REQ_OK ); // another current: OK

	// SEL_LIMIT: outside the limits (also when the charger has it).
	ready_pps();
	n = stub_ntx;
	limits( true, 4000, 12000, 2000 );
	CHECK( !s_pe.targetPending ); // 9.00 V 1.50 A is inside
	CHECK( pe_request_pps( &s_pe, 9000, 2050, &sel ) == PE_REQ_REFUSED && sel.result == SEL_LIMIT );
	CHECK( pe_request_pps( &s_pe, 12020, 1500, &sel ) == PE_REQ_REFUSED && sel.result == SEL_LIMIT );
	CHECK( pe_request_pps( &s_pe, 3980, 1500, &sel ) == PE_REQ_REFUSED && sel.result == SEL_LIMIT );
	CHECK( pe_request_pps( &s_pe, 11020, 1500, &sel ) == PE_REQ_REFUSED && sel.result == SEL_LIMIT );
	CHECK( pe_request_pps( &s_pe, 9000, 2000, &sel ) == PE_REQ_OK );
	limits( false, 4000, 12000, 2000 );
	CHECK( pe_request_pps( &s_pe, 11020, 1500, &sel ) == PE_REQ_REFUSED && sel.result == SEL_V_RANGE );
	limits( true, 4000, 12000, 2000 );
	CHECK( pe_request_pps( &s_pe, 4000, 2000, &sel ) == PE_REQ_OK );
	limits( false, 4000, 12000, 2000 ); // off: the charger range
	CHECK( pe_request_pps( &s_pe, 9000, 2500, &sel ) == PE_REQ_OK );
	step();
	CHECK( rdos_inside( n ) );

	// A lowered limit in PE_READY clamps the set point: max V, then max I.
	ready_pps();
	n = stub_ntx;
	limits( true, LIM_V_LO, 7000, 5000 );
	CHECK( s_pe.targetPending && s_pe.target.mv == 7000 && s_pe.target.ma == 1500 );
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	accept_and_ready();
	limits( true, LIM_V_LO, 7000, 1000 );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1000 ) );
	accept_and_ready();
	CHECK( s_pe.active.mv == 7000 && s_pe.active.ma == 1000 && rdos_inside( stub_ntx - 1 ) );
	// A raised limit does not move the set point.
	n = stub_ntx;
	limits( true, LIM_V_LO, 11000, 3000 );
	step();
	CHECK( stub_ntx == n && !s_pe.targetPending );
	// A min V above the set point moves it up.
	limits( true, 8000, 11000, 3000 );
	CHECK( s_pe.target.mv == 8000 && s_pe.target.ma == 1000 && s_pe.targetPending );
	// D3 cut at the new voltage: 5.50 V 3.00 A, min V 6.00 V -> 2.75 A.
	limits( false, 8000, 11000, 3000 );
	step();
	accept_and_ready();
	console_exec( "set 5.5 3" );
	step();
	accept_and_ready();
	CHECK( s_pe.active.mv == 5500 && s_pe.active.ma == 3000 );
	limits( true, 6000, 11000, 5000 );
	CHECK( s_pe.target.mv == 6000 && s_pe.target.ma == 2750 && s_pe.target.pos == 5 );

	// A limit change in PE_WAIT_ACCEPT: the clamp goes after the PS_RDY.
	ready_pps();
	n = stub_ntx;
	console_exec( "set 10 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	limits( true, LIM_V_LO, 7000, 5000 );
	accept_and_ready();
	CHECK( s_pe.active.mv == 10000 && s_pe.targetPending );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	accept_and_ready();
	CHECK( s_pe.active.mv == 7000 && !s_pe.targetPending );

	// Wait retry: the limits changed during the Wait.
	ready_pps();
	console_exec( "set 10 1.5" );
	step();
	limits( true, LIM_V_LO, 7000, 5000 );
	stub_rx_ctrl( PD_CTRL_WAIT );
	step();
	CHECK( s_pe.target.mv == 7000 );
	stub_now += T_SINK_REQUEST_MS;
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	accept_and_ready();

	// Reject of the clamp Request: fixed 5 V, no loop.
	ready_pps();
	n = stub_ntx;
	limits( true, LIM_V_LO, 7000, 5000 );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	CHECK( s_pe.target.kind == CT_FIXED && s_pe.targetPending );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_FIXED && !s_pe.targetPending );
	stub_now += 20000;
	step();
	CHECK( stub_ntx == n + 2 && rdos_inside( n ) );

	// Keep-alive time: the clamp goes, not the old set point.
	ready_pps();
	n = stub_ntx;
	stub_now = s_pe.readyMs + T_PPS_KEEPALIVE_MS;
	limits( true, LIM_V_LO, 8000, 5000 );
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 5, 8000, 1500 ) );
	accept_and_ready();
	CHECK( s_pe.c.keepAlive == 0 && rdos_inside( n ) );

	// New capabilities: the target goes into their effective range.
	ready_pps();
	n = stub_ntx;
	limits( true, LIM_V_LO, 9000, 5000 );
	give_caps( BENCH_PDO, 4, BENCH_CAPS_HDR ); // PPS up to 5.9 V only
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 4, 5900, 1500 ) );
	accept_and_ready();
	CHECK( s_pe.active.mv == 5900 && rdos_inside( n ) );

	// Empty effective range: fixed 5 V (D38).
	ready_pps();
	n = stub_ntx;
	limits( true, 12000, 21000, 5000 );
	CHECK( s_pe.target.kind == CT_FIXED && s_pe.targetPending );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	accept_and_ready();
	CHECK( pe_request_pps( &s_pe, 9000, 1500, &sel ) == PE_REQ_REFUSED && sel.result == SEL_LIMIT );
	CHECK( rdos_inside( n ) );
	(void)take_text();
}

// Shell: limit command, set replies, status and help lines (D34, D44).
static void test_shell_limit( void )
{
	ready_pps();
	console_exec( "limit" );
	const char *t = take_text();
	CHECK( strstr( t, "LIMIT off " ) != 0 && strstr( t, "(flash: saved)" ) != 0 );
	CHECK( strstr( t, "RANGE charger 3.30V-11.00V max 3.00A, now " ) != 0 );

	// Values: the switch stays off; then on.
	console_exec( "limit 4.00 12.00 2.00" );
	t = take_text();
	CHECK( strstr( t, "OK limit off 4.00V-12.00V max 2.00A. Range now " ) != 0 );
	CHECK( !s_pe.user.on && s_pe.user.maxMa == 2000 );
	console_exec( "limit on" );
	t = take_text();
	CHECK( strstr( t, "OK limit on 4.00V-12.00V max 2.00A. Range now 4.00V-11.00V max 2.00A." ) != 0 );
	CHECK( strstr( t, "set point cut" ) == 0 ); // 9.00 V 1.50 A is inside
	CHECK( strstr( t, "(flash" ) == 0 );
	console_exec( "limit" );
	t = take_text();
	CHECK( strstr( t, "LIMIT on 4.00V-12.00V max 2.00A (flash: pending)" ) != 0 );
	CHECK( strstr( t, "now 4.00V-11.00V max 2.00A" ) != 0 );

	// A cut: one more line.
	console_exec( "limit 4 7 1.2" );
	t = take_text();
	CHECK( strstr( t, "OK limit on 4.00V-7.00V max 1.20A. Range now 4.00V-7.00V max 1.20A." ) != 0 );
	CHECK( strstr( t, "OK set point cut to 7.00V 1.20A. Request pending." ) != 0 );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1200 ) );
	accept_and_ready();

	// Rounding toward the inside.
	console_exec( "limit 4.01 11.99 2.049" );
	t = take_text();
	CHECK( strstr( t, "OK limit on 4.02V-11.98V max 2.00A" ) != 0 );

	// Errors: nothing changes.
	pps_user_t keep = s_pe.user;
	console_exec( "limit 4 25 2" );
	CHECK( strstr( take_text(), "REFUSED 25.00V: the limits go from " ) != 0 );
	console_exec( "limit 4 12 0.5" );
	CHECK( strstr( take_text(), "REFUSED 0.50A: 1.00A is the lowest current limit. Nothing changed." ) != 0 );
	console_exec( "limit 4 12 6" );
	CHECK( strstr( take_text(), "REFUSED 6.00A: the limits go from 1.00A to 5.00A. Nothing changed." ) != 0 );
	console_exec( "limit 12 4 2" );
	CHECK( strstr( take_text(), "REFUSED min V 12.00V is above max V 4.00V. Nothing changed." ) != 0 );
	console_exec( "limit 1 4 2" );
	t = take_text();
	CHECK( strstr( t, "REFUSED 1.00V: the limits go from " ) != 0 );
	CHECK( strstr( t, PPS_V_FLOOR_MV == 4000u ? "from 4.00V to 21.00V" : "from 3.30V to 21.00V" ) != 0 );
	console_exec( "limit 4 12" );
	CHECK( strstr( take_text(), "ERROR use: limit, limit on, limit off or limit <minV> <maxV> <maxA>, for example limit 4.00 12.00 2.00" ) != 0 );
	CHECK( s_pe.user.on == keep.on && s_pe.user.minMv == keep.minMv && s_pe.user.maxMv == keep.maxMv &&
		s_pe.user.maxMa == keep.maxMa );

	// set outside the limits; set with the active set point (D34).
	console_exec( "limit 4 11 2" );
	(void)take_text();
	int n = stub_ntx;
	console_exec( "set 12 1.5" );
	CHECK( strstr( take_text(), "REFUSED 12.00V 1.50A: outside the user limits 4.00V-11.00V max 2.00A (see limit). No Request sent." ) != 0 );
	console_exec( "set 9 2.5" );
	CHECK( strstr( take_text(), "outside the user limits" ) != 0 );
	// Max V above the charger maximum: the effective range is the cut
	// (D44 example).
	console_exec( "limit 4 12 2" );
	(void)take_text();
	console_exec( "set 12 1.5" );
	CHECK( strstr( take_text(), "REFUSED 12.00V 1.50A: outside the user limits 4.00V-11.00V max 2.00A (see limit). No Request sent." ) != 0 );
	console_exec( "limit 4 11 2" );
	(void)take_text();
	console_exec( "set 7 1.2" );
	CHECK( strstr( take_text(), "OK already PPS APDO5 7.00V 1.20A. No Request sent." ) != 0 );
	step();
	CHECK( stub_ntx == n );

	// status and help lines.
	console_exec( "status" );
	CHECK( strstr( take_text(), "LIMIT on min_v=4.00 max_v=11.00 max_a=2.00 flash=pending" ) != 0 );
	console_exec( "help" );
	CHECK( strstr( take_text(), "  limit [on|off]  user limits; limit <minV> <maxV> <maxA> sets them" ) != 0 );

	// Limits off: the charger range again; the values stay.
	console_exec( "limit off" );
	CHECK( strstr( take_text(), "OK limit off 4.00V-11.00V max 2.00A. Range now " ) != 0 );
	CHECK( pe_request_pps( &s_pe, 9000, 2500, &( pd_sel_t ){ 0, 0, 0 } ) == PE_REQ_OK );

	// Empty range: cut to fixed 5 V; limit shows "now no PPS".
	ready_pps();
	console_exec( "limit 12 21 5" );
	console_exec( "limit on" );
	t = take_text();
	CHECK( strstr( t, "Range now no PPS." ) != 0 && strstr( t, "OK set point cut to fixed 5 V. Request pending." ) != 0 );
	console_exec( "limit" );
	CHECK( strstr( take_text(), "RANGE charger 3.30V-11.00V max 3.00A, now no PPS" ) != 0 );
	// No PPS charger.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	console_exec( "limit" );
	CHECK( strstr( take_text(), "RANGE charger no PPS" ) != 0 );
}

// Review findings 1-4: new caps never raise the set point; a discarded
// caps Request carries the clamped target; a non-compliant source; the
// clamp without a step walk.
static void test_review_caps_rules( void )
{
	// Fixed 5 V + APDO 9.0-11.0 V 3 A (only high), fixed 5 V + APDO
	// 3.3-5.9 V 3 A + APDO 9.0-11.0 V 3 A (gap), APDO 3.3-5.9 V 2 A only.
	static const uint32_t high[2] = { 0x0801912cu, 0xc0dc5a3cu };
	static const uint32_t gap[3] = { 0x0801912cu, 0xc076213cu, 0xc0dc5a3cu };
	static const uint32_t low2a[2] = { 0x0801912cu, 0xc0762128u };

	// 1. Limits off, PPS 7.00 V 1.50 A; caps with PPS only from 9 V: no
	// Request above 7 V; back to fixed 5 V with the old text.
	ready_pps();
	console_exec( "set 7 1.5" );
	step();
	accept_and_ready();
	CHECK( s_pe.active.mv == 7000 );
	(void)take_text();
	int n = stub_ntx;
	give_caps( high, 2, BENCH_CAPS_HDR );
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( strstr( take_text(), "does not fit the new capabilities. Back to 5 V." ) != 0 );
	accept_and_ready();
	// The same in a gap (7 V between 5.9 V and 9 V).
	ready_pps();
	console_exec( "set 7 1.5" );
	step();
	accept_and_ready();
	give_caps( gap, 3, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu );
	accept_and_ready();
	// Above the new maximum: down to it (5.90 V), the current stays.
	ready_pps();
	give_caps( BENCH_PDO, 4, BENCH_CAPS_HDR ); // PPS up to 5.9 V
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 4, 5900, 1500 ) );
	accept_and_ready();
	// The current above the new limit at the same voltage: cut, never up.
	ready_pps();
	console_exec( "set 5 3" );
	step();
	accept_and_ready();
	give_caps( low2a, 2, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 2, 5000, 2000 ) );
	accept_and_ready();
	// A fitting target stays as it is.
	ready_pps();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == 0x5103841Eu );
	accept_and_ready();
	(void)take_text();

	// 2. A discarded caps Request, then a limit change in the same pass:
	// the resend carries the clamped target.
	bring_up();
	console_exec( "set 10 1.5" );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	stub_txResult = PHY_TX_DISCARDED;
	step();
	CHECK( s_pe.capsReqDue && s_pe.capsReq.mv == 10000 );
	stub_txResult = PHY_TX_OK;
	limits( true, LIM_V_LO, 7000, 5000 );
	CHECK( s_pe.capsReq.mv == 7000 );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 5, 7000, 1500 ) );
	accept_and_ready();
	CHECK( rdos_inside( stub_ntx - 1 ) );
	(void)take_text();

	// 3. PDO 1 not fixed 5 V (non-compliant source): new caps never give a
	// PPS Request outside the user limits (no fixed 5 V to fall back to:
	// no Request).
	static const uint32_t odd[2] = { 0x0002d12cu, 0xc0dc2137u }; // fixed 9 V, APDO 3.3-11 V
	ready_pps();
	give_caps( odd, 2, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 2, 9000, 1500 ) ); // inside: allowed
	accept_and_ready();
	limits( true, 12000, 21000, 5000 ); // empty range; no fixed 5 V PDO
	n = stub_ntx;
	give_caps( odd, 2, BENCH_CAPS_HDR ); // a rescan answer
	step();
	CHECK( rdos_inside( n ) );
	for ( int i = n; i < stub_ntx; i++ )
		CHECK( stub_tx[i].hardReset || PD_HDR_TYPE( stub_tx[i].header ) != PD_DATA_REQUEST );
	CHECK( strstr( take_text(), "without a fixed 5 V PDO 1. No Request." ) != 0 );
	(void)take_text();

	// 4. Clamp across a gap with a raised min V (user action): up to the
	// next covered voltage, computed from the APDO edges.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	step();
	give_caps( gap, 3, BENCH_CAPS_HDR );
	step();
	accept_and_ready();
	console_exec( "set 5 1.5" );
	step();
	accept_and_ready();
	limits( true, 7000, 21000, 5000 ); // min V in the gap: 9.00 V is the next covered
	CHECK( s_pe.target.mv == 9000 && s_pe.target.ma == 1500 && s_pe.targetPending );
	limits( true, 4000, 5000, 5000 ); // max V down: 5.00 V stays
	CHECK( s_pe.target.mv == 5000 );
	(void)take_text();
}

// Round 2: new caps that reorder the PDOs while a clamp is pending: the
// Requests carry the new object position (never the old one).
static void test_review_reordered_caps( void )
{
	// Fixed 5 V, APDO 3.3-11.0 V 2.75 A at position 2 (was 5).
	static const uint32_t reorder[2] = { 0x0801912cu, 0xc0dc2137u };
	ready_pps(); // PPS 9.00 V 1.50 A on APDO 5
	limits( true, LIM_V_LO, 7000, 5000 ); // clamp pending: 7.00 V
	CHECK( s_pe.targetPending && s_pe.target.pos == 5 );
	int n = stub_ntx;
	give_caps( reorder, 2, BENCH_CAPS_HDR ); // before the clamp Request
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == pd_rdo_pps( 2, 7000, 1500 ) );
	accept_and_ready();
	CHECK( s_pe.active.pos == 2 && s_pe.target.pos == 2 && !s_pe.targetPending );
	stub_now += 1000;
	step();
	CHECK( stub_ntx == n + 1 ); // no Request with the old position
	for ( int i = n; i < stub_ntx; i++ )
		CHECK( stub_tx[i].hardReset || stub_tx[i].nobj != 1 || RDO_POS( stub_tx[i].obj[0] ) <= 2 );
	(void)take_text();
}

// pe_flash_ok() (control panel D42).
static void test_policy_flash_ok( void )
{
	// No source: false for 2 s with no caps, then true.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	stub_attached = false;
	step();
	CHECK( !pe_flash_ok( &s_pe, 1999 ) && pe_flash_ok( &s_pe, 2000 ) );
	stub_attached = true;
	stub_now = 3000;
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS && !pe_flash_ok( &s_pe, stub_now + 1999 ) );
	CHECK( pe_flash_ok( &s_pe, stub_now + 2000 ) );

	// Fixed 5 V Ready: false for 100 ms after PS_RDY, then true.
	bring_up();
	uint32_t t = s_pe.readyMs;
	CHECK( !pe_flash_ok( &s_pe, t + 99 ) && pe_flash_ok( &s_pe, t + 100 ) && pe_flash_ok( &s_pe, t + 60000 ) );
	// Busy states and due work: false.
	console_exec( "set 9 1.5" );
	CHECK( !pe_flash_ok( &s_pe, stub_now + 200 ) ); // targetPending
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT && !pe_flash_ok( &s_pe, stub_now + 200 ) );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	CHECK( s_pe.state == PE_WAIT_PS_RDY && !pe_flash_ok( &s_pe, stub_now + 200 ) );
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	step();
	t = s_pe.readyMs;
	// PPS: not within 500 ms before the keep-alive.
	CHECK( pe_flash_ok( &s_pe, t + 100 ) && pe_flash_ok( &s_pe, t + T_PPS_KEEPALIVE_MS - 500 ) );
	CHECK( !pe_flash_ok( &s_pe, t + T_PPS_KEEPALIVE_MS - 499 ) );
	CHECK( ctl_scan() == PE_REQ_OK && !pe_flash_ok( &s_pe, t + 200 ) ); // srcCapDue
	step();
	CHECK( s_pe.state == PE_WAIT_SRC_CAP && !pe_flash_ok( &s_pe, stub_now + 200 ) );
	(void)take_text();
}

// Number of Get_Source_Cap messages that the sink sent.
static int n_get_src_cap( void )
{
	int n = 0;
	for ( int i = 0; i < stub_ntx; i++ )
		n += !stub_tx[i].hardReset && stub_tx[i].nobj == 0 &&
			pd_is_ctrl( stub_tx[i].header, PD_CTRL_GET_SOURCE_CAP );
	return n;
}

// Steps for ms, one per ms.
static void steps( int ms )
{
	for ( int i = 0; i < ms; i++ )
	{
		step();
		stub_now++;
	}
}

// Boot with VBUS on: no caps, Soft_Reset after tTypeCSinkWaitCap, Accept,
// then caps (n PDOs, header hdr), Request, Accept, PS_RDY.
static void boot_soft_reset( const uint32_t *pdo, uint8_t n, uint16_t hdr )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	console_init();
	step();
	stub_now += T_SINK_WAIT_CAP_MS + 1;
	step();
	CHECK( s_pe.state == PE_WAIT_SR_ACCEPT );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	step();
	give_caps( pdo, n, hdr );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	accept_and_ready();
	CHECK( s_pe.state == PE_READY || s_pe.state == PE_WAIT_SRC_CAP );
}

// Fix A: reduced caps after the boot Soft_Reset (rev 2.0 or no PPS APDO):
// one Get_Source_Cap after the first PS_RDY of the boot, never more.
static void test_reduced_caps_once( void )
{
	// Rev 2.0, 3 fixed PDOs (bench header 0x3361): one Get_Source_Cap.
	boot_soft_reset( BENCH_PDO, 3, 0x3361u );
	CHECK( n_get_src_cap() == 1 );
	CHECK( strstr( take_text(), "PD: reduced caps, asking again" ) != 0 );
	// The full rev 3.0 caps come: the 5 V Request again, then PPS works.
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT && last_tx()->obj[0] == 0x1104B12Cu );
	accept_and_ready();
	CHECK( s_pe.npdo == 5 && s_pe.rev == PD_REV_30 && s_pe.active.kind == CT_FIXED );
	steps( 20000 );
	CHECK( n_get_src_cap() == 1 && s_pe.c.hardResetTx == 0 );
	console_exec( "set 9 1.5" );
	step();
	CHECK( last_tx()->obj[0] == 0x5103841Eu );

	// Rev 3.0 with no APDO (bench header 0x33a1): one Get_Source_Cap; a
	// second reduced answer gives no more.
	boot_soft_reset( BENCH_PDO, 3, 0x33a1u );
	CHECK( n_get_src_cap() == 1 );
	give_caps( BENCH_PDO, 3, 0x33a1u );
	step();
	accept_and_ready();
	steps( 20000 );
	CHECK( n_get_src_cap() == 1 && s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED );
	CHECK( s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 1 );

	// First caps with an APDO: no Get_Source_Cap.
	boot_soft_reset( BENCH_PDO, 5, BENCH_CAPS_HDR );
	steps( 20000 );
	CHECK( n_get_src_cap() == 0 );
	CHECK( strstr( take_text(), "reduced caps" ) == 0 );

	// A real PD 2.0 charger at attach: exactly one Get_Source_Cap, also
	// when it answers Reject, and none after a later Hard Reset.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	step();
	give_caps( BENCH_PDO, 3, 0x1161u );
	step();
	accept_and_ready();
	CHECK( n_get_src_cap() == 1 && s_pe.state == PE_WAIT_SRC_CAP );
	stub_rx_ctrl( PD_CTRL_REJECT );
	step();
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED );
	steps( 20000 );
	CHECK( n_get_src_cap() == 1 );
	stub_hardResets = 1;
	step();
	give_caps( BENCH_PDO, 3, 0x1161u );
	step();
	accept_and_ready();
	steps( 20000 );
	CHECK( n_get_src_cap() == 1 && s_pe.active.kind == CT_FIXED );
	(void)take_text();
}

// New Source_Capabilities in PE_READY: a discarded Request goes again in
// the next step (impl-notes.md, design decision 1). Else the source waits
// for it, its tSenderResponse runs out and it sends a Hard Reset.
static void test_policy_caps_in_ready_discarded( void )
{
	// Fixed 5 V contract.
	bring_up();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	stub_txResult = PHY_TX_DISCARDED;
	int n = stub_ntx;
	step();
	CHECK( stub_ntx == n + 1 && s_pe.capsReqDue ); // tried once, discarded
	stub_txResult = PHY_TX_OK;
	stub_now += 1;
	step();
	CHECK( stub_ntx == n + 2 && last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( s_pe.state == PE_WAIT_ACCEPT && !s_pe.capsReqDue );
	accept_and_ready();
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED );
	CHECK( s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 0 );

	// PPS contract: the PPS Request goes again.
	ready_pps();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	stub_txResult = PHY_TX_DISCARDED;
	n = stub_ntx;
	step();
	CHECK( stub_ntx == n + 1 && s_pe.capsReqDue );
	stub_txResult = PHY_TX_OK;
	stub_now += 1;
	step();
	CHECK( stub_ntx == n + 2 && last_tx()->obj[0] == 0x5103841Eu );
	CHECK( s_pe.state == PE_WAIT_ACCEPT && !s_pe.capsReqDue );
	accept_and_ready();
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_PPS && s_pe.active.mv == 9000 );
	CHECK( s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 0 );
	(void)take_text();
}

// Scan (Get_Source_Cap, PD32 9.2.4.12): request, answer, the set point
// goes out again.
static void test_scan_caps( void )
{
	// Ready at 5 V: caps, the same 5 V Request, PS_RDY.
	bring_up();
	CHECK( s_pe.srcCapResult == SCR_NONE );
	CHECK( ctl_scan() == PE_REQ_OK );
	CHECK( s_pe.srcCapResult == SCR_WAIT && s_pe.srcCapDue );
	int n = stub_ntx;
	step();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( s_pe.state == PE_WAIT_SRC_CAP && !s_pe.srcCapDue );
	CHECK( strcmp( pe_state_name( s_pe.state ), "WAIT_SOURCE_CAP" ) == 0 );
	stub_now += 10;
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT && last_tx()->obj[0] == 0x1104B12Cu );
	CHECK( s_pe.srcCapResult == SCR_CAPS && s_pe.c.capsRx == 2 );
	accept_and_ready();
	CHECK( s_pe.state == PE_READY && s_pe.active.kind == CT_FIXED && s_pe.c.psRdy == 2 );
	CHECK( s_pe.srcCapResult == SCR_CAPS );

	// Ready at PPS 9 V: caps, the PPS Request again.
	ready_pps();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT && last_tx()->obj[0] == 0x5103841Eu );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 9000 && s_pe.active.ma == 1500 );
	CHECK( s_pe.srcCapResult == SCR_CAPS && s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 0 );

	// Caps without the APDO: back to 5 V with the present fallback text.
	ready_pps();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	give_caps( BENCH_PDO, 3, BENCH_CAPS_HDR );
	step();
	CHECK( last_tx()->obj[0] == 0x1104B12Cu && s_pe.srcCapResult == SCR_CAPS );
	CHECK( strstr( take_text(), "Back to 5 V" ) != 0 );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_FIXED );

	// The Request after the scan caps is discarded: it goes again later.
	ready_pps();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	stub_txResult = PHY_TX_DISCARDED;
	n = stub_ntx;
	step();
	CHECK( stub_ntx == n + 1 && s_pe.state == PE_WAIT_CAPS && s_pe.capsReqDue );
	stub_txResult = PHY_TX_OK;
	step();
	CHECK( stub_ntx == n + 2 && last_tx()->obj[0] == 0x5103841Eu && s_pe.state == PE_WAIT_ACCEPT );
}

// Scan with no capabilities in the answer: timeout, Not_Supported, Reject.
static void test_scan_no_caps( void )
{
	// Timeout: back to Ready, no reset, keep-alive 5 s after the PS_RDY.
	ready_pps();
	uint32_t t0 = s_pe.readyMs;
	stub_now = t0 + 1000;
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	CHECK( s_pe.state == PE_WAIT_SRC_CAP );
	int n = stub_ntx;
	stub_now += T_SENDER_RESPONSE_MS;
	step();
	CHECK( s_pe.state == PE_WAIT_SRC_CAP && s_pe.srcCapResult == SCR_WAIT );
	stub_now += 1;
	step();
	CHECK( s_pe.state == PE_READY && s_pe.srcCapResult == SCR_TIMEOUT );
	CHECK( stub_ntx == n && s_pe.c.hardResetTx == 0 && s_pe.c.softResetTx == 0 );
	CHECK( s_pe.readyMs == t0 );
	stub_now = t0 + 4999;
	step();
	CHECK( stub_ntx == n );
	stub_now = t0 + 5000;
	step();
	CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == 0x5103841Eu && s_pe.c.keepAlive == 1 );
	accept_and_ready();

	// Not_Supported and Reject: back to Ready, keep-alive time not restarted.
	uint8_t ans[] = { PD_CTRL_NOT_SUPPORTED, PD_CTRL_REJECT };
	for ( unsigned i = 0; i < sizeof( ans ); i++ )
	{
		ready_pps();
		t0 = s_pe.readyMs;
		stub_now = t0 + 2000;
		CHECK( ctl_scan() == PE_REQ_OK );
		step();
		stub_rx_ctrl( ans[i] );
		stub_now += 5;
		step();
		CHECK( s_pe.state == PE_READY && s_pe.srcCapResult == SCR_NOT_SUP );
		CHECK( s_pe.readyMs == t0 && s_pe.c.reject == 0 && s_pe.c.protocolErr == 0 );
		CHECK( s_pe.active.kind == CT_PPS && !s_pe.targetPending );
		n = stub_ntx;
		stub_now = t0 + 4999;
		step();
		CHECK( stub_ntx == n );
		stub_now = t0 + 5000;
		step();
		CHECK( stub_ntx == n + 1 && last_tx()->obj[0] == 0x5103841Eu );
	}
}

// Scan requests: BUSY, NO_CAPS, Rp, discarded send, order, errors.
static void test_scan_rules( void )
{
	// BUSY in PE_WAIT_ACCEPT.
	bring_up();
	console_exec( "set 9 1.5" );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	CHECK( ctl_scan() == PE_REQ_BUSY && !s_pe.srcCapDue );

	// NO_CAPS before the capabilities.
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0 );
	step();
	CHECK( ctl_scan() == PE_REQ_NO_CAPS && !s_pe.srcCapDue && s_pe.srcCapResult == SCR_NONE );

	// SinkTxNG: no send until SinkTxOK.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	stub_txOk = false;
	int n = stub_ntx;
	step();
	stub_now += 1;
	step();
	stub_now += 100;
	step();
	CHECK( stub_ntx == n && s_pe.state == PE_READY && s_pe.srcCapDue );
	stub_txOk = true;
	stub_now += 1;
	step();
	CHECK( stub_ntx == n + 1 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( s_pe.state == PE_WAIT_SRC_CAP );

	// Discarded send: the scan stays due and goes in a later step.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	stub_txResult = PHY_TX_DISCARDED;
	n = stub_ntx;
	step();
	CHECK( stub_ntx == n + 1 && s_pe.state == PE_READY && s_pe.srcCapDue );
	stub_txResult = PHY_TX_OK;
	step();
	CHECK( stub_ntx == n + 2 && pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( s_pe.state == PE_WAIT_SRC_CAP && !s_pe.srcCapDue );

	// No GoodCRC: Soft_Reset, as for a reply (the stub fails it too, so a
	// Hard Reset follows). The caps after it end the scan.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	stub_txResult = PHY_TX_FAIL;
	n = stub_ntx;
	step();
	stub_txResult = PHY_TX_OK;
	CHECK( stub_ntx == n + 3 && pd_is_ctrl( stub_tx[n].header, PD_CTRL_GET_SOURCE_CAP ) );
	CHECK( pd_is_ctrl( stub_tx[n + 1].header, PD_CTRL_SOFT_RESET ) && stub_tx[n + 2].hardReset );
	CHECK( s_pe.c.txFail == 2 && s_pe.c.softResetTx == 1 && !s_pe.srcCapDue );
	CHECK( s_pe.state == PE_WAIT_CAPS && s_pe.srcCapResult == SCR_WAIT );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.srcCapResult == SCR_CAPS && s_pe.state == PE_WAIT_ACCEPT );

	// Order: a due user Request goes before the scan.
	ready_pps();
	console_exec( "set 5 1.5" );
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	CHECK( last_tx()->obj[0] == pd_rdo_pps( 4, 5000, 1500 ) && s_pe.state == PE_WAIT_ACCEPT );
	CHECK( s_pe.srcCapDue );
	accept_and_ready();
	CHECK( s_pe.active.kind == CT_PPS && s_pe.active.mv == 5000 );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) && s_pe.state == PE_WAIT_SRC_CAP );

	// Order: a due keep-alive goes before the scan.
	ready_pps();
	stub_now = s_pe.readyMs + 5000;
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	CHECK( last_tx()->obj[0] == 0x5103841Eu && s_pe.c.keepAlive == 1 && s_pe.srcCapDue );
	accept_and_ready();
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_GET_SOURCE_CAP ) && s_pe.state == PE_WAIT_SRC_CAP );

	// Unexpected message in the wait state: Soft_Reset (protocol error).
	uint8_t bad[] = { PD_CTRL_ACCEPT, PD_CTRL_WAIT, PD_CTRL_PS_RDY, PD_CTRL_GET_SINK_CAP };
	for ( unsigned i = 0; i < sizeof( bad ); i++ )
	{
		bring_up();
		CHECK( ctl_scan() == PE_REQ_OK );
		step();
		stub_rx_ctrl( bad[i] );
		step();
		CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_SOFT_RESET ) );
		CHECK( s_pe.state == PE_WAIT_SR_ACCEPT && s_pe.c.protocolErr == 1 );
	}
	// An extended message in the wait state: Soft_Reset.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	uint32_t ext = 0;
	stub_rx( (uint16_t)( 0x8000u | ( 1u << 12 ) | ( 4u << 9 ) | 0x01a0u | 0x01u ), 1, &ext );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_SOFT_RESET ) && s_pe.c.protocolErr == 1 );

	// Hard Reset from the source in the wait state: the caps after it end
	// the scan.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	stub_hardResets = 1;
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS && !s_pe.srcCapDue && s_pe.srcCapResult == SCR_WAIT );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.srcCapResult == SCR_CAPS && last_tx()->obj[0] == 0x1104B12Cu );

	// Soft_Reset from the source in the wait state: Accept, then the caps.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	stub_rx_ctrl( PD_CTRL_SOFT_RESET );
	step();
	CHECK( pd_is_ctrl( last_tx()->header, PD_CTRL_ACCEPT ) && s_pe.state == PE_WAIT_CAPS );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.srcCapResult == SCR_CAPS && s_pe.state == PE_WAIT_ACCEPT );

	// The status text shows the wait state by name.
	bring_up();
	CHECK( ctl_scan() == PE_REQ_OK );
	step();
	(void)take_text();
	console_exec( "status" );
	CHECK( strstr( take_text(), "state=WAIT_SOURCE_CAP" ) != 0 );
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
	test_scan_caps();
	test_scan_no_caps();
	test_scan_rules();
	test_policy_caps_in_ready_discarded();
	test_reduced_caps_once();
	test_policy_limits();
	test_policy_flash_ok();
	test_shell_limit();
	test_review_caps_rules();
	test_review_reordered_caps();
	return test_summary();
}
