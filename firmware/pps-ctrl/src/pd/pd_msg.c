// USB PD message building and decoding. See pd_msg.h.

#include "pd/pd_msg.h"

uint16_t pd_header( uint8_t type, uint8_t ndo, uint8_t msgId, uint8_t rev )
{
	// PD32 Table 6.2. Bit 15 Extended = 0, bit 8 Port Power Role = 0 (Sink),
	// bit 5 Port Data Role = 0 (UFP).
	return (uint16_t)( ( ( ndo & 7u ) << 12 ) | ( ( msgId & 7u ) << 9 ) | ( ( rev & 3u ) << 6 ) |
		( type & 0x1Fu ) );
}

uint16_t pd_goodcrc_header( uint16_t rxHeader )
{
	// PD32 section 6.1.3: 01b for a message with 01b. For 10b
	// the sender May use 01b or 10b; this sink uses 10b (Revision 3.0).
	// 00b is read as Revision 2.0 (PD32 Table 6.2). 11b is reserved; this
	// sink answers it as 3.0.
	uint8_t rev = PD_HDR_REV( rxHeader ) >= PD_REV_30 ? PD_REV_30 : PD_REV_20;
	return pd_header( PD_CTRL_GOODCRC, 0, PD_HDR_MSGID( rxHeader ), rev );
}

uint8_t pd_sink_rev( uint16_t capsHeader )
{
	// PD32 section 6.1.3.1 item 2. This sink supports Revision 3.0 at most.
	return PD_HDR_REV( capsHeader ) >= PD_REV_30 ? PD_REV_30 : PD_REV_20;
}

bool pd_is_ctrl( uint16_t h, uint8_t type )
{
	return PD_HDR_EXT( h ) == 0 && PD_HDR_NDO( h ) == 0 && PD_HDR_TYPE( h ) == type;
}

void pd_pdo_decode( uint32_t w, pd_pdo_info_t *out )
{
	out->minMv = 0;
	out->maxMv = 0;
	out->maxMa = 0;
	switch ( w >> 30 ) // PD32 Table 6.6: PDO Type in bits 31:30
	{
	case 0: // Fixed (Tables 6.8, 6.10): voltage 19:10 in 50 mV, current 9:0 in 10 mA
		out->kind = PDO_KIND_FIXED;
		out->minMv = out->maxMv = (uint16_t)( ( ( w >> 10 ) & 0x3FFu ) * 50u );
		out->maxMa = (uint16_t)( ( w & 0x3FFu ) * 10u );
		break;
	case 1: // Battery (Table 6.11): max V 29:20, min V 19:10 in 50 mV; power 9:0
		out->kind = PDO_KIND_BATTERY;
		out->maxMv = (uint16_t)( ( ( w >> 20 ) & 0x3FFu ) * 50u );
		out->minMv = (uint16_t)( ( ( w >> 10 ) & 0x3FFu ) * 50u );
		break;
	case 2: // Variable (Table 6.12): max V 29:20, min V 19:10 in 50 mV; current 9:0 in 10 mA
		out->kind = PDO_KIND_VARIABLE;
		out->maxMv = (uint16_t)( ( ( w >> 20 ) & 0x3FFu ) * 50u );
		out->minMv = (uint16_t)( ( ( w >> 10 ) & 0x3FFu ) * 50u );
		out->maxMa = (uint16_t)( ( w & 0x3FFu ) * 10u );
		break;
	default: // Augmented (Table 6.7): APDO Type in bits 29:28
		if ( ( ( w >> 28 ) & 3u ) == 0u )
		{
			// SPR PPS (Table 6.13): max V 24:17 and min V 15:8 in 100 mV,
			// max current 6:0 in 50 mA.
			out->kind = PDO_KIND_PPS;
			out->maxMv = (uint16_t)( ( ( w >> 17 ) & 0xFFu ) * 100u );
			out->minMv = (uint16_t)( ( ( w >> 8 ) & 0xFFu ) * 100u );
			out->maxMa = (uint16_t)( ( w & 0x7Fu ) * 50u );
		}
		else
		{
			out->kind = PDO_KIND_APDO;
		}
		break;
	}
}

uint32_t pd_rdo_fixed( uint8_t pos, uint16_t ma )
{
	// PD32 Table 6.19.
	uint32_t i10 = ( ma / 10u ) & 0x3FFu;
	return ( (uint32_t)( pos & 0xFu ) << 28 ) | RDO_NO_USB_SUSPEND | ( i10 << 10 ) | i10;
}

uint32_t pd_rdo_pps( uint8_t pos, uint16_t mv, uint16_t ma )
{
	// PD32 Table 6.21.
	uint32_t v20 = ( mv / 20u ) & 0xFFFu;
	uint32_t i50 = ( ma / 50u ) & 0x7Fu;
	return ( (uint32_t)( pos & 0xFu ) << 28 ) | RDO_NO_USB_SUSPEND | ( v20 << 9 ) | i50;
}

uint32_t pd_sink_pdo_5v( void )
{
	// PD32 Table 6.9: bits 31:30 = 00b (Fixed), bits 19:10 = 100 (5 V in
	// 50 mV units), bits 9:0 = 300 (3.00 A in 10 mA units).
	return ( 100u << 10 ) | 300u;
}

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

void prl_reset( pd_prl_t *p )
{
	p->txId = 0;
	p->rxId = -1;
}

bool prl_rx_check( pd_prl_t *p, uint16_t hdr )
{
	if ( pd_is_ctrl( hdr, PD_CTRL_SOFT_RESET ) )
	{
		// PD32 9.1.2.3.2: reset the MessageIDCounter and clear the stored
		// MessageID. Then 9.1.2.3.4/9.1.2.3.5: no value is stored, so store
		// this one and pass the message up.
		p->txId = 0;
		p->rxId = (int8_t)PD_HDR_MSGID( hdr );
		return true;
	}
	int8_t id = (int8_t)PD_HDR_MSGID( hdr );
	if ( p->rxId == id )
		return false; // retry of a message already received (PD32 7.32.3)
	p->rxId = id;
	return true;
}

void prl_tx_done( pd_prl_t *p )
{
	p->txId = (uint8_t)( ( p->txId + 1u ) & PD_MSGID_MASK );
}
