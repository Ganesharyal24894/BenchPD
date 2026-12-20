// USB PD sink policy engine with PPS. See pd_policy.h.
//
// References: PD32 section 9.2.4 (sink states), 9.2.5.2 (sink soft reset
// and protocol error), Table 7.1 (response to an incoming message),
// Table 7.2 (response to a VDM), section 7.2 (collision avoidance).

#include "pd/pd_policy.h"
#include "lib/out.h"
#include "pd/pd_phy.h"

static bool row_contract( const pe_t *pe, uint8_t index, pd_contract_t *c );

static void enter( pe_t *pe, uint8_t state, uint32_t now )
{
	pe->state = state;
	pe->stateMs = now;
	if ( state == PE_READY )
		pe->readyMs = now; // SinkPPSPeriodicTimer restarts (PD32 7.31.16.1)
}

// Back to PE_READY after a Get_Source_Cap with no new capabilities. readyMs
// does not restart: the keep-alive time counts from the last PS_RDY, so it
// stays inside tPPSRequest.
static void ready_again( pe_t *pe, uint32_t now )
{
	pe->state = PE_READY;
	pe->stateMs = now;
}

static void print_contract( const pd_contract_t *c )
{
	if ( c->kind == CT_NONE )
	{
		out_puts( "none" );
		return;
	}
	out_printf( "%s PDO%u ", c->kind == CT_PPS ? "PPS" : "FIXED", (unsigned)c->pos );
	out_milli( c->mv, "V " );
	out_milli( c->ma, "A" );
}

// Fixed 5 V contract for PDO 1. PD32 section 6.4.1.1 item 1: the vSafe5V
// Fixed PDO is always the first PDO. Boot, a failed keep-alive and a PPS
// set point that no longer fits use this contract. A scan row can request
// another fixed PDO.
static bool contract_fixed5( const pe_t *pe, pd_contract_t *c )
{
	if ( pe->npdo == 0 )
		return false;
	pd_pdo_info_t info;
	pd_pdo_decode( pe->pdo[0], &info );
	if ( info.kind != PDO_KIND_FIXED || info.maxMv != 5000u )
		return false;
	c->kind = CT_FIXED;
	c->pos = 1;
	c->mv = 5000u;
	c->ma = info.maxMa; // ask for the full PDO current, as EVT PDO_Request
	c->rdo = pd_rdo_fixed( 1, info.maxMa );
	return true;
}

static void contract_pps( pd_contract_t *c, uint8_t pos, uint16_t mv, uint16_t ma )
{
	c->kind = CT_PPS;
	c->pos = pos;
	c->mv = mv;
	c->ma = ma;
	c->rdo = pd_rdo_pps( pos, mv, ma );
}

// The target is c; a Request is due when it differs from the contract.
static void set_target( pe_t *pe, const pd_contract_t *c )
{
	pe->target = *c;
	pe->targetPending = !( pe->active.kind == c->kind && pe->active.rdo == c->rdo );
}

// Target fixed 5 V (PDO 1). No change when PDO 1 is not fixed 5 V.
static void target_fixed5( pe_t *pe )
{
	pd_contract_t c;
	pe->pinPos = 0;
	if ( contract_fixed5( pe, &c ) )
		set_target( pe, &c );
}

// The covered part of the effective range r (D36) for APDO i: the
// voltages where it can carry PPS_MIN_MA, cut by r. false: none.
static bool apdo_span( const pe_t *pe, uint8_t i, const pps_range_t *r, int32_t *lo, int32_t *hi )
{
	pd_pdo_info_t info;
	pd_pdo_decode( pe->pdo[i], &info );
	if ( info.kind != PDO_KIND_PPS || info.minMv > info.maxMv || info.maxMa < PPS_MIN_MA )
		return false;
	int32_t l = pd_pps_low_mv( info.minMv );
	l = ( l + (int32_t)PPS_STEP_MV - 1 ) / (int32_t)PPS_STEP_MV * (int32_t)PPS_STEP_MV;
	int32_t h = info.maxMv;
	if ( l < r->minMv )
		l = r->minMv;
	if ( h > r->maxMv )
		h = r->maxMv;
	*lo = l;
	*hi = h;
	return l <= h;
}

// The covered voltage of the effective range nearest to mv in the
// direction dir (-1: at or below mv, +1: at or above mv), from the APDO
// edges (no step walk). false: none in that direction.
static bool nearest_covered( const pe_t *pe, const pps_range_t *r, int32_t mv, int dir, int32_t *out )
{
	if ( pe->user.on && pe->user.maxMa < PPS_MIN_MA )
		return false;
	bool found = false;
	int32_t best = 0;
	for ( uint8_t i = 0; i < pe->npdo && i < PD_MAX_OBJ; i++ )
	{
		int32_t lo, hi;
		if ( !apdo_span( pe, i, r, &lo, &hi ) )
			continue;
		int32_t c;
		if ( dir < 0 )
		{
			if ( lo > mv )
				continue;
			c = hi < mv ? hi : mv;
			if ( !found || c > best )
				best = c;
		}
		else
		{
			if ( hi < mv )
				continue;
			c = lo > mv ? lo : mv;
			if ( !found || c < best )
				best = c;
		}
		found = true;
	}
	*out = best;
	return found;
}

// A PPS target at mv (ma cut to the limit there, at least PPS_MIN_MA) if
// the APDO choice accepts it. true: target set.
static bool target_pps_at( pe_t *pe, int32_t mv, uint16_t ma )
{
	uint16_t lim = pd_pps_eff_max_ma( pe->pdo, pe->npdo, &pe->user, (uint16_t)mv );
	lim = (uint16_t)( lim / PPS_STEP_MA * PPS_STEP_MA );
	if ( ma > lim )
		ma = lim;
	if ( ma < PPS_MIN_MA )
		return false;
	if ( mv == pe->target.mv && ma == pe->target.ma && pe->target.kind == CT_PPS )
		return true; // inside: no change
	pe->pinPos = 0;
	pd_sel_t sel;
	pd_select_apdo( pe->pdo, pe->npdo, (uint16_t)mv, ma, &sel );
	if ( sel.result != SEL_OK || pe->rev < PD_REV_30 )
		return false;
	pd_contract_t c;
	contract_pps( &c, sel.pos, (uint16_t)mv, ma );
	set_target( pe, &c );
	return true;
}

// True when a PPS contract is inside the effective range.
static bool pps_inside( const pe_t *pe, const pd_contract_t *c )
{
	if ( c->kind != CT_PPS )
		return true;
	return c->ma >= PPS_MIN_MA && c->ma <= pd_pps_eff_max_ma( pe->pdo, pe->npdo, &pe->user, c->mv );
}

// A fixed profile other than 5 V PDO 1 whose voltage is outside the user
// limits. Fixed 5 V stays (D37).
static bool fixed_v_out( const pe_t *pe )
{
	if ( !pe->user.on || pe->target.kind != CT_FIXED || pe->target.mv == 0u )
		return false;
	if ( pe->target.pos == 1u && pe->target.mv == 5000u )
		return false;
	return pe->target.mv < pe->user.minMv || pe->target.mv > pe->user.maxMv;
}

// Keep a PPS target inside the effective range after a user change of the
// limits (control panel D36): mv into the range, out of a gap toward the
// inside, then ma down to the limit at mv (D3). A raised min V moves the
// set point up: the user asked for it. A fixed profile outside the new
// voltage limits takes the same cut. No fit: fixed 5 V (D38).
static void limit_target( pe_t *pe )
{
	if ( pe->npdo == 0 )
		return;
	if ( pe->target.kind != CT_PPS && !fixed_v_out( pe ) )
		return;
	pps_range_t r;
	pd_pps_eff_range( pe->pdo, pe->npdo, &pe->user, &r );
	if ( r.any )
	{
		int32_t mv = pe->target.mv;
		int dir = -1; // in a gap inside the range: down first
		if ( mv < r.minMv )
		{
			mv = r.minMv;
			dir = 1;
		}
		else if ( mv > r.maxMv )
			mv = r.maxMv;
		int32_t m;
		if ( nearest_covered( pe, &r, mv, dir, &m ) || nearest_covered( pe, &r, mv, -dir, &m ) )
			if ( target_pps_at( pe, m, pe->target.ma ) )
				return;
	}
	target_fixed5( pe );
}

// New capabilities (also a scan answer) never raise the voltage or the
// current above the present target (review rule): a target that fits
// stays; a voltage above the new maximum moves down to the highest
// covered voltage below it; a current above the limit at its voltage is
// cut. Else (below the new minimum, in a gap, nothing left): fixed 5 V.
// Return false when the PPS target had to go.
static bool caps_target( pe_t *pe )
{
	if ( pe->target.kind != CT_PPS )
		return true;
	pps_range_t r;
	pd_pps_eff_range( pe->pdo, pe->npdo, &pe->user, &r );
	if ( r.any )
	{
		int32_t mv = pe->target.mv;
		int32_t m;
		if ( mv <= r.maxMv && mv >= r.minMv && nearest_covered( pe, &r, mv, -1, &m ) && m == mv )
		{
			if ( target_pps_at( pe, mv, pe->target.ma ) )
				return true; // fits (the current may be cut)
		}
		else if ( mv > r.maxMv && nearest_covered( pe, &r, r.maxMv, -1, &m ) )
		{
			if ( target_pps_at( pe, m, pe->target.ma ) )
				return true; // down to the new maximum
		}
	}
	target_fixed5( pe );
	return false;
}

// Go to the start state after a Hard Reset (PD32 9.2.4.9, 9.2.4.1). The
// output goes back to 5 V: the target is the fixed PDO 1 again.
static void to_default( pe_t *pe, uint32_t now )
{
	phy_rx_flush();
	pe->npdo = 0;
	pe->active.kind = CT_NONE;
	pe->pending.kind = CT_NONE;
	pe->target.kind = CT_FIXED;
	pe->target.pos = 1;
	pe->target.mv = 0;
	pe->target.ma = 0;
	pe->target.rdo = 0;
	pe->targetPending = false;
	pe->pinPos = 0;
	pe->ngActive = false;
	pe->capsReqDue = false;
	pe->srcCapDue = false; // the capabilities come again after the reset
	pe->ppsStDue = false;
	pe->ppsStResult = PST_NONE;
	// softResetTried stays: after a Hard Reset with no VBUS cycle (no PD
	// source), the next SinkWaitCap timeout goes to the Hard Reset count.
	pe->notBeforeMs = now;
	enter( pe, PE_WAIT_CAPS, now );
}

static void hard_reset_tx( pe_t *pe, const char *why )
{
	// PD32 9.2.4.8: send Hard Reset Signaling, increment HardResetCounter.
	phy_tx_hard_reset();
	pe->hardResetCount++;
	pe->c.hardResetTx++;
	uint32_t now = phy_now_ms();
	to_default( pe, now );
	out_printf( "PD: Hard Reset sent (%s). VBUS goes to 0 V, then 5 V.\r\n", why );
}

static void soft_reset_tx( pe_t *pe, const char *why )
{
	// PD32 9.2.5.2: Soft_Reset, then wait for Accept with the
	// SenderResponseTimer. A failed send gives a Hard Reset.
	uint8_t rev = pe->npdo ? pe->rev : PD_REV_30;
	int r = phy_tx( PD_CTRL_SOFT_RESET, 0, 0, rev );
	pe->c.softResetTx++;
	if ( r == PHY_TX_FAIL )
	{
		pe->c.txFail++;
		hard_reset_tx( pe, "no GoodCRC for Soft_Reset" );
		return;
	}
	uint32_t now = phy_now_ms();
	if ( r == PHY_TX_DISCARDED )
		enter( pe, PE_WAIT_CAPS, now ); // the incoming message goes first
	else
		enter( pe, PE_WAIT_SR_ACCEPT, now );
	out_printf( "PD: Soft_Reset sent (%s)\r\n", why );
}

static void protocol_error( pe_t *pe, uint16_t hdr )
{
	uint8_t state = pe->state;
	pe->c.protocolErr++;
	soft_reset_tx( pe, "unexpected message" );
	out_printf( "PD: unexpected message header 0x%04x in state %s\r\n", (unsigned)hdr,
		pe_state_name( state ) );
}

// Send a reply (part of an AMS that the source started). No Rp check
// (PD32 7.2: only the start of a sink AMS needs SinkTxOK).
static void send_reply( pe_t *pe, uint8_t type, uint8_t nobj, const uint32_t *obj )
{
	int r = phy_tx( type, nobj, obj, pe->rev );
	if ( r == PHY_TX_FAIL )
	{
		// PD32 9.2.5.2: a transmit error gives a Soft Reset.
		pe->c.txFail++;
		soft_reset_tx( pe, "no GoodCRC for a reply" );
	}
}

// Not_Supported in Revision 3.0 (PD32 Table 7.1). In Revision 2.0 the
// answer is Reject (PD 2.0 V1.3 section 6.3.4 and Table 6-36).
static void send_not_supported( pe_t *pe )
{
	pe->c.notSupported++;
	send_reply( pe, pe->rev >= PD_REV_30 ? PD_CTRL_NOT_SUPPORTED : PD_CTRL_REJECT, 0, 0 );
}

static void send_request( pe_t *pe, const pd_contract_t *c, uint8_t reason )
{
	uint32_t rdo = c->rdo;
	int r = phy_tx( PD_DATA_REQUEST, 1, &rdo, pe->rev );
	uint32_t now = phy_now_ms();
	if ( r == PHY_TX_DISCARDED )
	{
		// The incoming message goes first. A user Request or a keep-alive
		// stays due in PE_READY. A Request for Source_Capabilities is kept
		// here and goes again in the next step (if no new capabilities
		// come first).
		if ( reason == REQ_CAPS )
		{
			pe->capsReq = *c;
			pe->capsReqDue = true;
		}
		return;
	}
	pe->capsReqDue = false;
	if ( r == PHY_TX_FAIL )
	{
		pe->c.txFail++;
		soft_reset_tx( pe, "no GoodCRC for Request" );
		return;
	}
	pe->pending = *c;
	pe->reqReason = reason;
	pe->c.requests++;
	if ( reason == REQ_KEEPALIVE )
		pe->c.keepAlive++;
	enter( pe, PE_WAIT_ACCEPT, now );
	if ( reason != REQ_KEEPALIVE )
	{
		out_puts( "PD: Request " );
		print_contract( c );
		out_printf( " rdo=0x%08x\r\n", (unsigned)c->rdo );
	}
}

// PE_SNK_Evaluate_Capability (PD32 9.2.4.4).
static void on_caps( pe_t *pe, const pd_msg_t *m, uint32_t now )
{
	pe->c.capsRx++;
	pe->capsHeader = m->header;
	pe->rev = pd_sink_rev( m->header );
	pe->npdo = m->nobj;
	for ( uint8_t i = 0; i < m->nobj && i < PD_MAX_OBJ; i++ )
		pe->pdo[i] = m->obj[i];
	pe->softResetTried = false;
	pe->gaveUp = false;
	pe->capsReqDue = false;
	// New capabilities answer an open scan, also after a reset on the way.
	pe->srcCapDue = false;
	if ( pe->srcCapResult == SCR_WAIT )
		pe->srcCapResult = SCR_CAPS;

	// The target into the effective range of the new capabilities, never
	// up (caps_target()); then keep a PPS target only if the APDO choice
	// and the user limits accept it (D36).
	bool wasPps = pe->target.kind == CT_PPS;
	bool fallback = !caps_target( pe ) && wasPps;
	pd_contract_t want;
	bool kept = false;
	// A scan row keeps its object position when that PDO still matches.
	if ( pe->pinPos >= 1u && row_contract( pe, (uint8_t)( pe->pinPos - 1u ), &want ) &&
		want.kind == pe->target.kind && want.mv == pe->target.mv &&
		( want.kind != CT_PPS || ( want.ma == pe->target.ma && pe->rev >= PD_REV_30 && pps_inside( pe, &pe->target ) ) ) )
	{
		pe->target = want;
		kept = true;
	}
	else if ( pe->pinPos )
		pe->pinPos = 0;
	if ( !kept && pe->target.kind == CT_PPS )
	{
		pd_sel_t sel;
		pd_select_apdo( pe->pdo, pe->npdo, pe->target.mv, pe->target.ma, &sel );
		if ( pe->rev >= PD_REV_30 && sel.result == SEL_OK && pps_inside( pe, &pe->target ) )
		{
			contract_pps( &want, sel.pos, pe->target.mv, pe->target.ma );
			pe->target = want; // the object position of the new caps
		}
		else
			fallback = true;
	}
	if ( !kept && ( pe->target.kind != CT_PPS || fallback ) )
	{
		if ( !contract_fixed5( pe, &want ) )
		{
			// No valid Request is possible. Stay in WAIT_CAPS.
			enter( pe, PE_WAIT_CAPS, now );
			out_puts( "PD: Source_Capabilities without a fixed 5 V PDO 1. No Request.\r\n" );
			return;
		}
		pe->target = want;
		pe->pinPos = 0;
	}

	// The Request goes out first (time critical), the text after it.
	send_request( pe, &want, REQ_CAPS );
	out_printf( "PD: Source_Capabilities rev=%s pdos=%u\r\n", pe->rev >= PD_REV_30 ? "3.0" : "2.0",
		(unsigned)pe->npdo );
	if ( fallback )
		out_puts( "PD: the PPS set point does not fit the new capabilities. Back to 5 V.\r\n" );
}

static void on_reject_or_wait( pe_t *pe, bool isWait, uint32_t now )
{
	if ( isWait )
		pe->c.wait++;
	else
		pe->c.reject++;

	// PD32 9.2.4.5: no explicit contract -> PE_SNK_Wait_for_Capabilities;
	// explicit contract -> PE_SNK_Ready with the old contract.
	if ( pe->active.kind == CT_NONE )
	{
		enter( pe, PE_WAIT_CAPS, now );
	}
	else
	{
		enter( pe, PE_READY, now );
		if ( isWait )
		{
			// PD32 7.31.4.1: wait at least tSinkRequest, then request again.
			pe->target = pe->pending;
			pe->targetPending = true;
			pe->notBeforeMs = now + T_SINK_REQUEST_MS;
			limit_target( pe ); // the limits can change during the Wait
		}
		else if ( pe->reqReason == REQ_KEEPALIVE )
		{
			// PD32 7.4.2: the same Request must not go again. Go to 5 V.
			pd_contract_t c;
			if ( contract_fixed5( pe, &c ) )
			{
				pe->target = c;
				pe->targetPending = true;
			}
		}
		else
		{
			pe->target = pe->active;
			pe->targetPending = false;
			// An active contract outside the limits (the Request that moved
			// it inside got Reject): fixed 5 V, no Request loop (D36).
			if ( !pps_inside( pe, &pe->active ) )
				target_fixed5( pe );
		}
	}
	if ( isWait )
	{
		out_puts( "PD: Wait. The Request goes again after " );
		out_printf( "%u ms.\r\n", (unsigned)T_SINK_REQUEST_MS );
	}
	else
	{
		out_puts( "PD: Reject. Contract stays: " );
		print_contract( &pe->active );
		out_puts( "\r\n" );
	}
}

// After an MCU restart with VBUS on, the source keeps its contract. The
// answer to the boot Soft_Reset can then be reduced caps: Revision 2.0 or
// no PPS APDO (bench: header 0x3361 and 0x33a1), while a Get_Source_Cap
// gets the full caps. So after the first PS_RDY of a boot, ask once for
// the caps when they are reduced. Once per boot (pe_init() only): it
// never loops, also with a real PD 2.0 source. No reset; VBUS stays.
// Its result also goes to srcCapResult (the panel Scan): accepted.
static void check_reduced_caps( pe_t *pe )
{
	if ( pe->firstPsRdyDone )
		return;
	pe->firstPsRdyDone = true;
	pps_range_t r;
	pd_pps_range( pe->pdo, pe->npdo, &r );
	if ( pe->rev >= PD_REV_30 && r.any )
		return;
	pe->srcCapDue = true;
	out_puts( "PD: reduced caps, asking again\r\n" );
}

static void handle_msg( pe_t *pe, const pd_msg_t *m, uint32_t now )
{
	uint16_t h = m->header;
	bool ext = PD_HDR_EXT( h ) != 0;
	bool ctrl = !ext && m->nobj == 0;
	uint8_t type = PD_HDR_TYPE( h );

	// Soft_Reset from the source, in any state (PD32 9.2.5.2,
	// PE_SNK_Soft_Reset). The PHY has reset the counters (9.1.2.3.2).
	if ( ctrl && type == PD_CTRL_SOFT_RESET )
	{
		pe->c.softResetRx++;
		int r = phy_tx( PD_CTRL_ACCEPT, 0, 0, pe->npdo ? pe->rev : PD_REV_30 );
		if ( r == PHY_TX_FAIL )
		{
			pe->c.txFail++;
			hard_reset_tx( pe, "no GoodCRC for Accept to Soft_Reset" );
			return;
		}
		enter( pe, PE_WAIT_CAPS, phy_now_ms() );
		pe->softResetTried = false;
		out_puts( "PD: Soft_Reset received, Accept sent\r\n" );
		return;
	}

	switch ( pe->state )
	{
	case PE_WAIT_ACCEPT:
		if ( ctrl && type == PD_CTRL_ACCEPT )
		{
			pe->c.accept++;
			enter( pe, PE_WAIT_PS_RDY, now );
		}
		else if ( ctrl && ( type == PD_CTRL_REJECT || type == PD_CTRL_WAIT ) )
			on_reject_or_wait( pe, type == PD_CTRL_WAIT, now );
		else
			protocol_error( pe, h ); // PD32 Table 7.1: during AMS -> Soft_Reset
		return;

	case PE_WAIT_PS_RDY:
		if ( ctrl && type == PD_CTRL_PS_RDY )
		{
			pe->c.psRdy++;
			pe->active = pe->pending;
			if ( pe->target.kind == pe->active.kind && pe->target.rdo == pe->active.rdo )
				pe->targetPending = false;
			enter( pe, PE_READY, now );
			if ( pe->reqReason != REQ_KEEPALIVE )
			{
				out_puts( "PD: PS_RDY. Contract: " );
				print_contract( &pe->active );
				out_puts( "\r\n" );
			}
			check_reduced_caps( pe );
		}
		else
		{
			// PD32 Table 7.1: during power transition -> Hard Reset.
			pe->c.protocolErr++;
			hard_reset_tx( pe, "unexpected message during power transition" );
		}
		return;

	case PE_WAIT_SR_ACCEPT:
		if ( ctrl && type == PD_CTRL_ACCEPT )
		{
			enter( pe, PE_WAIT_CAPS, now );
			out_puts( "PD: Accept for Soft_Reset\r\n" );
		}
		else
		{
			pe->c.protocolErr++;
			hard_reset_tx( pe, "unexpected message during Soft Reset" );
		}
		return;

	case PE_WAIT_SRC_CAP:
		// PE_SNK_Get_Source_Cap (PD32 9.2.4.12).
		if ( !ctrl && !ext && type == PD_DATA_SOURCE_CAP )
		{
			// PE_SNK_Evaluate_Capability. In PE_WAIT_CAPS, a discarded
			// Request goes again in the next step.
			enter( pe, PE_WAIT_CAPS, now );
			on_caps( pe, m, now );
		}
		else if ( ctrl && ( type == PD_CTRL_NOT_SUPPORTED || type == PD_CTRL_REJECT ) )
		{
			pe->srcCapResult = SCR_NOT_SUP;
			ready_again( pe, now );
		}
		else
			protocol_error( pe, h ); // as in PE_WAIT_ACCEPT
		return;

	case PE_WAIT_PPS_ST:
		// PE_SNK_Get_PPS_Status (PD32 9.2.11.3.1, control panel D54).
		if ( ext && type == PD_EXT_PPS_STATUS )
		{
			pe->c.ppsStRx++;
			pd_pps_status_t st;
			if ( pd_pps_status_decode( h, m->nobj, m->obj, &st ) )
			{
				pe->ppsSt = st;
				pe->ppsStMs = now;
				pe->ppsStRdo = pe->active.rdo;
				pe->ppsStResult = PST_DATA;
				pe->ppsStHave = true;
				if ( PPS_ST_OMF( st.flags ) )
					pe->ppsStClSeen = true;
			}
			else
			{
				pe->ppsStResult = PST_NOT_SUP; // a chunk that this sink cannot use
				pe->c.protocolErr++;
			}
			ready_again( pe, now );
		}
		else if ( ctrl && ( type == PD_CTRL_NOT_SUPPORTED || type == PD_CTRL_REJECT ) )
		{
			pe->c.ppsStNotSup++;
			pe->ppsStResult = PST_NOT_SUP;
			ready_again( pe, now );
		}
		else
			protocol_error( pe, h ); // as in PE_WAIT_SRC_CAP
		return;

	default: // PE_WAIT_CAPS, PE_READY, PE_DISCONNECTED
		break;
	}

	if ( ext )
	{
		// A PPS_Status after the timeout is an unexpected message
		// (PD32 Table 7.1): Soft_Reset.
		if ( pe->state == PE_READY && type == PD_EXT_PPS_STATUS )
		{
			pe->c.ppsStLate++;
			protocol_error( pe, h );
			return;
		}
		// No other extended message is supported (PD32 Table 7.1).
		if ( pe->state == PE_READY )
			send_not_supported( pe );
		return;
	}

	if ( !ctrl )
	{
		switch ( type )
		{
		case PD_DATA_SOURCE_CAP:
			// PE_SNK_Evaluate_Capability (PD32 9.2.4.4). In PE_WAIT_CAPS, a
			// discarded Request goes again in the next step; in PE_READY
			// nothing would send it again.
			if ( pe->state == PE_READY )
				enter( pe, PE_WAIT_CAPS, now );
			on_caps( pe, m, now );
			return;
		case PD_DATA_ALERT: // Responder: Recommended (PD32 Table 7.4). Only GoodCRC.
		case PD_DATA_BIST:  // not handled; see impl-notes.md
			return;
		case PD_DATA_VENDOR_DEFINED:
			// PD32 Table 7.2: unsupported VDM -> Not_Supported. In PD 2.0 a
			// port ignores VDMs that it does not support (PD 2.0 V1.3
			// section 6.4.4.1 and Table 6-41 note 3).
			if ( pe->state == PE_READY && pe->rev >= PD_REV_30 )
				send_not_supported( pe );
			return;
		default:
			if ( pe->state == PE_READY )
				send_not_supported( pe );
			return;
		}
	}

	switch ( type )
	{
	case PD_CTRL_GET_SINK_CAP:
	{
		// PE_SNK_Give_Sink_Cap (PD32 9.2.4.10).
		uint32_t pdo = pd_sink_pdo_5v();
		pe->c.sinkCapTx++;
		send_reply( pe, PD_DATA_SINK_CAP, 1, &pdo );
		return;
	}
	case PD_CTRL_PING: // deprecated; ignore
		return;
	case PD_CTRL_GOTOMIN:
	case PD_CTRL_ACCEPT:
	case PD_CTRL_REJECT:
	case PD_CTRL_WAIT:
	case PD_CTRL_PS_RDY:
		// Recognized, but not expected here (PD32 Table 7.1: Soft_Reset in
		// PE_SNK_Ready). Before a contract, ignore it.
		if ( pe->state == PE_READY )
			protocol_error( pe, h );
		return;
	default:
		// Get_Source_Cap, swaps, Get_Status, Get_Revision and all others:
		// unsupported or unrecognized (PD32 Table 7.1).
		if ( pe->state == PE_READY )
			send_not_supported( pe );
		return;
	}
}

// Get_Source_Cap (PD32 9.2.4.12). A discarded send stays due.
static void send_get_src_cap( pe_t *pe )
{
	int r = phy_tx( PD_CTRL_GET_SOURCE_CAP, 0, 0, pe->rev );
	if ( r == PHY_TX_DISCARDED )
		return; // the incoming message goes first
	pe->srcCapDue = false;
	if ( r == PHY_TX_FAIL )
	{
		// PD32 9.2.5.2: a transmit error gives a Soft Reset. The scan ends
		// with the capabilities that come after it.
		pe->c.txFail++;
		soft_reset_tx( pe, "no GoodCRC for Get_Source_Cap" );
		return;
	}
	enter( pe, PE_WAIT_SRC_CAP, phy_now_ms() );
}

// Get_PPS_Status (PD32 9.2.11.3.1, control panel D54). A discarded send
// stays due.
static void send_get_pps_status( pe_t *pe )
{
	int r = phy_tx( PD_CTRL_GET_PPS_STATUS, 0, 0, pe->rev );
	if ( r == PHY_TX_DISCARDED )
		return; // the incoming message goes first
	pe->ppsStDue = false;
	pe->c.ppsStTx++;
	if ( r == PHY_TX_FAIL )
	{
		pe->c.txFail++;
		soft_reset_tx( pe, "no GoodCRC for Get_PPS_Status" ); // PD32 9.2.5.2
		return;
	}
	enter( pe, PE_WAIT_PPS_ST, phy_now_ms() );
}

// DPM actions in PE_SNK_Ready: user request, retry after Wait, keep-alive,
// Get_Source_Cap (scan), then Get_PPS_Status, in this order.
static void ready_actions( pe_t *pe, uint32_t now )
{
	if ( (int32_t)( now - pe->notBeforeMs ) < 0 )
		return;

	const pd_contract_t *c = 0;
	uint8_t reason = REQ_USER;
	if ( pe->targetPending )
	{
		c = &pe->target;
	}
	else if ( pe->active.kind == CT_PPS && (uint32_t)( now - pe->readyMs ) >= T_PPS_KEEPALIVE_MS )
	{
		c = &pe->active;
		reason = REQ_KEEPALIVE;
	}
	if ( !c && !pe->srcCapDue && !pe->ppsStDue )
		return;
	if ( !c && !pe->srcCapDue && pe->active.kind != CT_PPS )
	{
		// The contract is no longer PPS: drop the check (D54).
		pe->ppsStDue = false;
		pe->ppsStResult = PST_NONE;
		return;
	}

	// Collision avoidance (PD32 7.2): start a sink AMS only at SinkTxOK.
	// Revision 2.0 has no collision avoidance.
	// While Rp is SinkTxNG, check it at most once per ms: each check moves
	// the receive comparator level for about 2 us (impl-notes.md).
	if ( pe->rev >= PD_REV_30 && pe->ngActive && now == pe->ngCheckMs )
		return;
	pe->ngCheckMs = now;
	if ( pe->rev >= PD_REV_30 && !phy_sink_tx_ok() )
	{
		if ( !pe->ngActive )
		{
			pe->ngActive = true;
			pe->c.sinkTxNg++;
		}
		bool force = c && reason == REQ_KEEPALIVE && (uint32_t)( now - pe->readyMs ) >= T_PPS_FORCE_MS;
		if ( !force )
			return;
		pe->c.sinkTxForced++;
	}
	pe->ngActive = false;
	if ( c )
		send_request( pe, c, reason );
	else if ( pe->srcCapDue )
		send_get_src_cap( pe );
	else
		send_get_pps_status( pe );
}

void pe_init( pe_t *pe )
{
	uint8_t *p = (uint8_t *)pe;
	for ( unsigned i = 0; i < sizeof( *pe ); i++ )
		p[i] = 0;
	pe->state = PE_DISCONNECTED;
	pe->rev = PD_REV_30;
	pe->target.kind = CT_FIXED;
	pe->target.pos = 1;
	// User limits off with the defaults (control panel D41) until
	// pe_set_user_limits().
	pe->user.on = false;
	pe->user.minMv = LIM_V_LO;
	pe->user.maxMv = LIM_V_HI;
	pe->user.maxMa = LIM_I_HI;
}

void pe_step( pe_t *pe, uint32_t now )
{
	uint8_t hr = phy_take_hard_resets();
	if ( hr )
	{
		pe->c.hardResetRx += hr;
		to_default( pe, now );
		out_puts( "PD: Hard Reset received. Start again at 5 V.\r\n" );
	}

	if ( pe->state == PE_DISCONNECTED )
	{
		if ( !phy_poll_attach( now ) )
			return;
		enter( pe, PE_WAIT_CAPS, now );
		out_puts( "PD: attach\r\n" );
	}

	// A discarded Request for capabilities goes again only after the
	// messages that came in first are processed (next step).
	bool capsRetry = pe->capsReqDue;

	pd_msg_t m;
	while ( phy_rx_pop( &m ) )
	{
		handle_msg( pe, &m, now );
		now = phy_now_ms(); // a send can take some milliseconds
	}

	switch ( pe->state )
	{
	case PE_WAIT_CAPS:
		if ( capsRetry && pe->capsReqDue )
		{
			send_request( pe, &pe->capsReq, REQ_CAPS );
			break;
		}
		if ( pe->gaveUp || (uint32_t)( now - pe->stateMs ) <= T_SINK_WAIT_CAP_MS )
			break;
		// PD32 9.2.4.8: May send Hard Reset after SinkWaitCapTimer. This
		// firmware tries a Soft_Reset first: after an MCU restart with VBUS
		// on, the source keeps its contract and sends no capabilities.
		if ( !pe->softResetTried )
		{
			pe->softResetTried = true;
			soft_reset_tx( pe, "no Source_Capabilities" );
		}
		else if ( pe->hardResetCount <= N_HARD_RESET_COUNT )
		{
			hard_reset_tx( pe, "no Source_Capabilities" );
		}
		else
		{
			pe->gaveUp = true; // PD32 9.2.4.8 note: source not responsive
			out_puts( "PD: no Source_Capabilities. The source is not responsive.\r\n" );
		}
		break;
	case PE_WAIT_ACCEPT:
	case PE_WAIT_SR_ACCEPT:
		if ( (uint32_t)( now - pe->stateMs ) > T_SENDER_RESPONSE_MS )
			hard_reset_tx( pe, "no response in tSenderResponse" ); // PD32 9.2.4.5, 9.2.5.2
		break;
	case PE_WAIT_SRC_CAP:
		// PD32 9.2.4.12: SenderResponseTimer timeout -> PE_SNK_Ready.
		if ( (uint32_t)( now - pe->stateMs ) > T_SENDER_RESPONSE_MS )
		{
			pe->srcCapResult = SCR_TIMEOUT;
			ready_again( pe, now );
		}
		break;
	case PE_WAIT_PPS_ST:
		// PD32 9.2.11.3.1: SenderResponseTimer timeout -> PE_SNK_Ready.
		if ( (uint32_t)( now - pe->stateMs ) > T_SENDER_RESPONSE_MS )
		{
			pe->c.ppsStTimeout++;
			pe->ppsStResult = PST_TIMEOUT;
			pe->ppsStToMs = now;
			ready_again( pe, now );
		}
		break;
	case PE_WAIT_PS_RDY:
		if ( (uint32_t)( now - pe->stateMs ) > T_PS_TRANSITION_MS )
			hard_reset_tx( pe, "no PS_RDY in tPSTransition" ); // PD32 9.2.4.6
		break;
	case PE_READY:
		ready_actions( pe, now );
		break;
	default:
		break;
	}

	// A check that a reset ended (Soft_Reset in or out, no GoodCRC) has no
	// result.
	if ( pe->ppsStResult == PST_WAIT && !pe->ppsStDue && pe->state != PE_WAIT_PPS_ST )
		pe->ppsStResult = PST_NONE;
}

static int can_request( const pe_t *pe )
{
	if ( pe->npdo == 0 )
		return PE_REQ_NO_CAPS;
	if ( pe->state != PE_READY )
		return PE_REQ_BUSY;
	return PE_REQ_OK;
}

int pe_check_pps( const pe_t *pe, uint16_t mv, uint16_t ma, pd_sel_t *sel )
{
	sel->result = SEL_NO_PPS;
	sel->pos = 0;
	sel->limit = 0;
	if ( pe->npdo == 0 )
		return PE_REQ_NO_CAPS;
	if ( pe->rev < PD_REV_30 )
		return PE_REQ_REV20; // PD32 Table 6.7: APDOs need Revision 3.x
	// With the user limits on: outside the effective range (the charger
	// range cut by the limits) gives SEL_LIMIT (control panel D36).
	if ( pe->user.on && ma > pd_pps_eff_max_ma( pe->pdo, pe->npdo, &pe->user, mv ) )
	{
		sel->result = SEL_LIMIT;
		return PE_REQ_REFUSED;
	}
	pd_select_apdo( pe->pdo, pe->npdo, mv, ma, sel );
	return sel->result == SEL_OK ? PE_REQ_OK : PE_REQ_REFUSED;
}

int pe_request_pps( pe_t *pe, uint16_t mv, uint16_t ma, pd_sel_t *sel )
{
	sel->result = SEL_NO_PPS;
	sel->pos = 0;
	sel->limit = 0;
	int r = can_request( pe );
	if ( r != PE_REQ_OK )
		return r;
	r = pe_check_pps( pe, mv, ma, sel );
	if ( r != PE_REQ_OK )
		return r;
	pd_contract_t c;
	contract_pps( &c, sel->pos, mv, ma );
	pe->pinPos = 0;
	if ( pe->active.kind == CT_PPS && pe->active.rdo == c.rdo )
	{
		// The active contract: no Request (control panel D34).
		pe->target = pe->active;
		pe->targetPending = false;
		return PE_REQ_SAME;
	}
	pe->target = c;
	pe->targetPending = true;
	return PE_REQ_OK;
}

void pe_set_user_limits( pe_t *pe, const pps_user_t *u )
{
	pe->user = *u;
	limit_target( pe );
	// A discarded Request for new capabilities goes again from capsReq:
	// it must carry the clamped target, not the old one.
	if ( pe->capsReqDue )
		pe->capsReq = pe->target;
}

bool pe_flash_ok( const pe_t *pe, uint32_t now )
{
	if ( pe->c.capsRx == 0 )
		return ( pe->state == PE_WAIT_CAPS || pe->state == PE_DISCONNECTED ) &&
			(uint32_t)( now - pe->stateMs ) >= 2000u;
	if ( pe->state != PE_READY || pe->targetPending || pe->srcCapDue || pe->capsReqDue || pe->ppsStDue )
		return false;
	// A late PPS_Status can still come after a timeout: no erase stall
	// for 100 ms, so its GoodCRC goes out (review of step 4d).
	if ( pe->ppsStResult == PST_TIMEOUT && (uint32_t)( now - pe->ppsStToMs ) < 100u )
		return false;
	if ( (int32_t)( now - pe->notBeforeMs ) < 0 )
		return false;
	uint32_t since = now - pe->readyMs;
	if ( since < 100u )
		return false;
	if ( pe->active.kind == CT_PPS && since + 500u > T_PPS_KEEPALIVE_MS )
		return false;
	return true;
}

// The contract a scan row asks for. false: not a fixed PDO or a PPS APDO.
// One copy: on_caps and pe_request_row both use it.
static bool __attribute__( ( noinline ) ) row_contract( const pe_t *pe, uint8_t index, pd_contract_t *c )
{
	if ( index >= pe->npdo || index >= PD_MAX_OBJ )
		return false;
	pd_pdo_info_t info;
	pd_pdo_decode( pe->pdo[index], &info );
	uint8_t pos = (uint8_t)( index + 1u );
	if ( info.kind == PDO_KIND_FIXED && info.maxMv != 0u && info.maxMa != 0u )
	{
		c->kind = CT_FIXED;
		c->pos = pos;
		c->mv = info.maxMv;
		c->ma = info.maxMa;
		c->rdo = pd_rdo_fixed( pos, info.maxMa );
		return true;
	}
	if ( info.kind != PDO_KIND_PPS || info.minMv > info.maxMv || info.maxMa < PPS_MIN_MA )
		return false;
	uint16_t mv = pd_pps_low_mv( info.minMv );
	mv = (uint16_t)( ( ( mv + PPS_STEP_MV - 1u ) / PPS_STEP_MV ) * PPS_STEP_MV );
	if ( mv > info.maxMv )
		return false;
	c->kind = CT_PPS;
	c->pos = pos;
	c->mv = mv;
	c->ma = info.maxMa;
	c->rdo = pd_rdo_pps( pos, mv, info.maxMa );
	return true;
}

int pe_request_row( pe_t *pe, uint8_t index, uint16_t *mv, uint16_t *ma, pd_sel_t *sel )
{
	*mv = 0;
	*ma = 0;
	sel->result = SEL_V_RANGE;
	sel->pos = 0;
	sel->limit = 0;
	int r = can_request( pe );
	if ( r != PE_REQ_OK )
		return r;
	pd_contract_t c;
	if ( !row_contract( pe, index, &c ) )
		return PE_REQ_REFUSED;
	*mv = c.mv;
	*ma = c.ma;
	if ( c.kind == CT_PPS && pe->rev < PD_REV_30 )
		return PE_REQ_REV20;
	if ( pe->user.on && ( c.mv < pe->user.minMv || c.mv > pe->user.maxMv || c.ma > pe->user.maxMa ) )
	{
		sel->result = SEL_LIMIT;
		return PE_REQ_REFUSED;
	}
	sel->result = SEL_OK;
	sel->pos = c.pos;
	if ( pe->active.kind == c.kind && pe->active.rdo == c.rdo )
	{
		pe->target = pe->active;
		pe->targetPending = false;
		return PE_REQ_SAME;
	}
	pe->target = c;
	pe->pinPos = c.pos;
	pe->targetPending = true;
	return PE_REQ_OK;
}

int pe_request_5v( pe_t *pe )
{
	int r = can_request( pe );
	if ( r != PE_REQ_OK )
		return r;
	pd_contract_t c;
	if ( !contract_fixed5( pe, &c ) )
		return PE_REQ_BAD_PDO;
	pe->pinPos = 0;
	if ( pe->active.kind == CT_FIXED && pe->active.rdo == c.rdo )
	{
		pe->target = c;
		pe->targetPending = false;
		return PE_REQ_SAME;
	}
	pe->target = c;
	pe->targetPending = true;
	return PE_REQ_OK;
}

int pe_request_src_caps( pe_t *pe )
{
	int r = can_request( pe );
	if ( r != PE_REQ_OK )
		return r;
	pe->srcCapDue = true;
	pe->srcCapResult = SCR_WAIT;
	return PE_REQ_OK;
}

int pe_request_pps_status( pe_t *pe )
{
	int r = can_request( pe );
	if ( r != PE_REQ_OK )
		return r;
	if ( pe->targetPending || pe->srcCapDue || pe->capsReqDue || pe->ppsStDue )
		return PE_REQ_BUSY;
	if ( pe->rev < PD_REV_30 )
		return PE_REQ_REV20;
	if ( pe->active.kind != CT_PPS )
		return PE_REQ_NOT_PPS;
	pe->ppsStDue = true;
	pe->ppsStResult = PST_WAIT;
	return PE_REQ_OK;
}

const char *pe_state_name( uint8_t state )
{
	switch ( state )
	{
	case PE_DISCONNECTED: return "DISCONNECTED";
	case PE_WAIT_CAPS: return "WAIT_CAPS";
	case PE_WAIT_ACCEPT: return "WAIT_ACCEPT";
	case PE_WAIT_PS_RDY: return "WAIT_PS_RDY";
	case PE_READY: return "READY";
	case PE_WAIT_SR_ACCEPT: return "WAIT_SOFT_RESET_ACCEPT";
	case PE_WAIT_SRC_CAP: return "WAIT_SOURCE_CAP";
	case PE_WAIT_PPS_ST: return "WAIT_PPS_STATUS";
	default: return "UNKNOWN";
	}
}
