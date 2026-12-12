// PPS set-point limits. See pps_limits.h.

#include <stdbool.h>

#include "pd/pd_msg.h"
#include "pd/pps_limits.h"

uint32_t pd_round_step( uint32_t v, uint32_t step )
{
	return ( ( v + step / 2u ) / step ) * step;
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
