// Control API. See ctl.h.

#include "app/ctl.h"
#include "app/settings.h"

static pe_t *s_pe;
static uint32_t s_resetFlags;

void ctl_init( pe_t *pe, uint32_t resetFlags )
{
	s_pe = pe;
	s_resetFlags = resetFlags;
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

void ctl_set_limits( const pps_user_t *u )
{
	pe_set_user_limits( s_pe, u );
	settings_save( u );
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

const pe_t *ctl_pe( void )
{
	return s_pe;
}

uint32_t ctl_reset_flags( void )
{
	return s_resetFlags;
}
