// Control API. See ctl.h.

#include "app/ctl.h"
#include "app/settings.h"

static pe_t *s_pe;
static uint32_t s_resetFlags;
static bool s_rbNoPps; // the last check was refused: no PPS contract
static uint8_t s_rbUser; // user checks (ctl_readback_user())

void ctl_init( pe_t *pe, uint32_t resetFlags )
{
	s_pe = pe;
	s_resetFlags = resetFlags;
	s_rbNoPps = false;
}

int ctl_set_pps( uint32_t mvIn, uint32_t maIn, ctl_set_t *r )
{
	// Round to the PPS steps (PD32 Table 6.21: 20 mV, 50 mA), then check.
	uint32_t mv = pd_round_step( mvIn, PPS_STEP_MV );
	uint32_t ma = pd_round_step( maIn, PPS_STEP_MA );
	r->mv = (uint16_t)mv;
	r->ma = (uint16_t)ma;
	r->result = pe_request_pps( s_pe, r->mv, r->ma, &r->sel );
	return r->result;
}

int ctl_set_5v( void )
{
	return pe_request_5v( s_pe );
}

int ctl_set_row( uint8_t index, ctl_set_t *r )
{
	r->mv = 0;
	r->ma = 0;
	r->sel.result = SEL_NO_PPS;
	r->sel.pos = 0;
	r->sel.limit = 0;
	r->result = pe_request_row( s_pe, index, &r->mv, &r->ma, &r->sel );
	return r->result;
}

void ctl_set_limits( const pps_user_t *u )
{
	pe_set_user_limits( s_pe, u );
	settings_t st = *settings_now();
	st.lim = *u;
	settings_save( &st );
}

void ctl_load_limits( const pps_user_t *u )
{
	pe_set_user_limits( s_pe, u );
}

const pps_user_t *ctl_user_limits( void )
{
	return &s_pe->user;
}

int ctl_scan( void )
{
	return pe_request_src_caps( s_pe );
}

const preset_t *ctl_preset( uint8_t k )
{
	return &settings_now()->pre[k];
}

int ctl_preset_use( uint8_t k, ctl_set_t *r )
{
	const preset_t *p = ctl_preset( k );
	if ( p->mv == 0 )
	{
		r->mv = 0;
		r->ma = 0;
		r->sel.result = SEL_OK;
		r->result = CTL_PRESET_EMPTY;
		return r->result;
	}
	return ctl_set_pps( p->mv, p->ma, r );
}

bool ctl_preset_save( uint8_t k )
{
	settings_t st = *settings_now();
	bool pps = ctl_save_value( &st.pre[k].mv, &st.pre[k].ma );
	settings_save( &st );
	return pps;
}

bool ctl_save_value( uint16_t *mv, uint16_t *ma )
{
	bool pps = s_pe->target.kind == CT_PPS;
	*mv = pps ? s_pe->target.mv : 5000u;
	*ma = pps ? s_pe->target.ma : 1000u;
	return pps;
}

bool ctl_preset_na( uint8_t k )
{
	const preset_t *p = ctl_preset( k );
	if ( p->mv == 0 )
		return false;
	pd_sel_t sel;
	return pe_check_pps( s_pe, p->mv, p->ma, &sel ) != PE_REQ_OK;
}

int ctl_readback_check( void )
{
	int r = pe_request_pps_status( s_pe );
	if ( r == PE_REQ_OK || r == PE_REQ_NOT_PPS )
		s_rbNoPps = r == PE_REQ_NOT_PPS;
	return r;
}

int ctl_readback_result( void )
{
	if ( s_rbNoPps )
		return CTL_RB_NO_PPS;
	switch ( s_pe->ppsStResult )
	{
	case PST_WAIT: return CTL_RB_CHECKING;
	case PST_DATA: return CTL_RB_DATA;
	case PST_TIMEOUT: return CTL_RB_TIMEOUT;
	case PST_NOT_SUP: return CTL_RB_NOT_SUP;
	default: return CTL_RB_NOT_CHECKED;
	}
}

bool ctl_readback_show( void )
{
	return settings_now()->rbShow;
}

void ctl_set_readback_show( bool on )
{
	settings_t st = *settings_now();
	st.rbShow = on;
	settings_save( &st );
}

void ctl_readback_user( void )
{
	s_rbUser++;
}

uint8_t ctl_readback_user_count( void )
{
	return s_rbUser;
}

bool ctl_readback_meas( uint32_t now, uint32_t *mv, bool *vOk, uint16_t *ma, bool *iOk, bool *cl )
{
	const pe_t *pe = s_pe;
	*vOk = false;
	*iOk = false;
	// The last data of this boot (ppsStHave), not the last result: the
	// digits stay while the next check is open.
	if ( !pe->ppsStHave || pe->active.kind != CT_PPS || pe->ppsStRdo != pe->active.rdo ||
		(uint32_t)( now - pe->ppsStMs ) > CTL_RB_FRESH_MS )
		return false;
	bool v = pe->ppsSt.vRaw != PPS_ST_V_NONE;
	bool i = pe->ppsSt.iRaw != PPS_ST_I_NONE;
	if ( !v && !i )
		return false;
	if ( v )
		*mv = (uint32_t)pe->ppsSt.vRaw * 20u; // up to 1310.68 V: no uint16_t
	if ( i )
		*ma = (uint16_t)( pe->ppsSt.iRaw * 50u );
	*vOk = v;
	*iOk = i;
	*cl = PPS_ST_OMF( pe->ppsSt.flags ) != 0;
	return true;
}

bool ctl_readback_fresh( uint32_t now, uint32_t *mv, uint16_t *ma, bool *cl )
{
	bool vOk, iOk;
	uint32_t mvT;
	uint16_t maT;
	bool clT;
	if ( !ctl_readback_meas( now, &mvT, &vOk, &maT, &iOk, &clT ) || !vOk || !iOk )
		return false;
	*mv = mvT;
	*ma = maT;
	*cl = clT;
	return true;
}

const pe_t *ctl_pe( void )
{
	return s_pe;
}

uint32_t ctl_reset_flags( void )
{
	return s_resetFlags;
}
