// PPS set-point limits. See pps_limits.h.

#include <stdbool.h>

#include "pd/pd_msg.h"
#include "pd/pps_limits.h"

uint32_t pd_round_step( uint32_t v, uint32_t step )
{
	return ( ( v + step / 2u ) / step ) * step;
}

// A PPS APDO that a set point can use: min <= max and a current above 0
// (as in pd_select_apdo()), and the floor not above the maximum.
static bool usable_apdo( uint32_t pdo, pd_pdo_info_t *info )
{
	pd_pdo_decode( pdo, info );
	return info->kind == PDO_KIND_PPS && info->minMv <= info->maxMv && info->maxMa != 0 &&
		pd_pps_low_mv( info->minMv ) <= info->maxMv;
}

void pd_pps_range( const uint32_t *pdo, uint8_t n, pps_range_t *r )
{
	r->any = false;
	r->minMv = 0;
	r->maxMv = 0;
	r->maxMa = 0;
	for ( uint8_t i = 0; i < n && i < PD_MAX_OBJ; i++ )
	{
		pd_pdo_info_t info;
		if ( !usable_apdo( pdo[i], &info ) )
			continue;
		// The lowest set point is on the 20 mV step (pd_select_apdo).
		uint32_t low = pd_pps_low_mv( info.minMv );
		low = ( low + PPS_STEP_MV - 1u ) / PPS_STEP_MV * PPS_STEP_MV;
		if ( !r->any || low < r->minMv )
			r->minMv = (uint16_t)low;
		if ( info.maxMv > r->maxMv )
			r->maxMv = info.maxMv;
		if ( info.maxMa > r->maxMa )
			r->maxMa = info.maxMa;
		r->any = true;
	}
}

void pd_pps_range_raw( const uint32_t *pdo, uint8_t n, pps_range_t *r )
{
	r->any = false;
	r->minMv = 0;
	r->maxMv = 0;
	r->maxMa = 0;
	for ( uint8_t i = 0; i < n && i < PD_MAX_OBJ; i++ )
	{
		pd_pdo_info_t info;
		pd_pdo_decode( pdo[i], &info );
		if ( info.kind != PDO_KIND_PPS || info.minMv > info.maxMv || info.maxMa == 0 )
			continue;
		if ( !r->any || info.minMv < r->minMv )
			r->minMv = info.minMv;
		if ( info.maxMv > r->maxMv )
			r->maxMv = info.maxMv;
		if ( info.maxMa > r->maxMa )
			r->maxMa = info.maxMa;
		r->any = true;
	}
}

void pd_pps_eff_range( const uint32_t *pdo, uint8_t n, const pps_user_t *u, pps_range_t *r )
{
	pd_pps_range( pdo, n, r );
	if ( !u || !u->on || !r->any )
		return;
	uint32_t lo = ( u->minMv + PPS_STEP_MV - 1u ) / PPS_STEP_MV * PPS_STEP_MV;
	if ( lo > r->minMv )
		r->minMv = (uint16_t)lo;
	if ( u->maxMv < r->maxMv )
		r->maxMv = u->maxMv;
	if ( u->maxMa < r->maxMa )
		r->maxMa = u->maxMa;
	if ( r->minMv > r->maxMv )
		r->any = false;
}

uint16_t pd_pps_eff_max_ma( const uint32_t *pdo, uint8_t n, const pps_user_t *u, uint16_t mv )
{
	pps_range_t r;
	pd_pps_eff_range( pdo, n, u, &r );
	if ( !r.any || mv < r.minMv || mv > r.maxMv )
		return 0;
	uint16_t ma = pd_pps_max_ma( pdo, n, mv );
	if ( u && u->on && u->maxMa < ma )
		ma = u->maxMa;
	return ma;
}

uint16_t pd_pps_max_ma( const uint32_t *pdo, uint8_t n, uint16_t mv )
{
	uint16_t best = 0;
	for ( uint8_t i = 0; i < n && i < PD_MAX_OBJ; i++ )
	{
		pd_pdo_info_t info;
		if ( !usable_apdo( pdo[i], &info ) )
			continue;
		if ( mv < pd_pps_low_mv( info.minMv ) || mv > info.maxMv )
			continue;
		if ( info.maxMa > best )
			best = info.maxMa;
	}
	return best;
}

void pd_select_apdo( const uint32_t *pdo, uint8_t n, uint16_t mv, uint16_t ma, pd_sel_t *sel )
{
	sel->result = SEL_NO_PPS;
	sel->pos = 0;
	sel->limit = 0;

	if ( mv % PPS_STEP_MV != 0 || ma % PPS_STEP_MA != 0 )
	{
		sel->result = SEL_BAD_STEP;
		return;
	}

	bool anyPps = false;
	bool anyVolt = false;
	uint16_t bestMax = 0xFFFFu;
	for ( uint8_t i = 0; i < n && i < PD_MAX_OBJ; i++ )
	{
		pd_pdo_info_t info;
		pd_pdo_decode( pdo[i], &info );
		// A PPS APDO with min > max or with 0 A is not usable.
		if ( info.kind != PDO_KIND_PPS || info.minMv > info.maxMv || info.maxMa == 0 )
			continue;
		anyPps = true;
		if ( mv < pd_pps_low_mv( info.minMv ) || mv > info.maxMv )
			continue;
		anyVolt = true;
		if ( info.maxMa > sel->limit )
			sel->limit = info.maxMa;
		if ( ma > info.maxMa )
			continue;
		if ( info.maxMv < bestMax )
		{
			bestMax = info.maxMv;
			sel->pos = (uint8_t)( i + 1u );
		}
	}

	if ( !anyPps )
		sel->result = SEL_NO_PPS;
	else if ( ma < PPS_MIN_MA )
		sel->result = SEL_I_LOW;
	else if ( !anyVolt )
		sel->result = SEL_V_RANGE;
	else if ( sel->pos == 0 )
		sel->result = SEL_I_HIGH;
	else
		sel->result = SEL_OK;
	if ( sel->result != SEL_OK )
		sel->pos = 0;
}
