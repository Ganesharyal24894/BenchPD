// Host test only: replacement for pd_phy.c.

#include <string.h>

#include "stub_phy.h"

uint32_t stub_now;
bool stub_attached;
bool stub_txOk;
int stub_txOkCalls;
int stub_txResult;
stub_tx_t stub_tx[STUB_MAX_TX];
int stub_ntx;
uint8_t stub_hardResets;
pd_prl_t stub_prl;

static pd_msg_t s_q[16];
static int s_qn;
static uint8_t s_srcId;

void stub_reset( void )
{
	stub_now = 1000;
	stub_attached = true;
	stub_txOk = true;
	stub_txOkCalls = 0;
	stub_txResult = PHY_TX_OK;
	stub_ntx = 0;
	stub_hardResets = 0;
	prl_reset( &stub_prl );
	s_qn = 0;
	s_srcId = 0;
}

void stub_rx( uint16_t header, uint8_t nobj, const uint32_t *obj )
{
	pd_msg_t *m = &s_q[s_qn++];
	m->header = header;
	m->nobj = nobj;
	for ( uint8_t i = 0; i < nobj; i++ )
		m->obj[i] = obj[i];
}

void stub_rx_ctrl( uint8_t type )
{
	// Source header: Port Power Role 1 (bit 8), Data Role DFP 1 (bit 5),
	// Revision 3.x (bits 7:6 = 10b), PD32 Table 6.2.
	s_srcId = (uint8_t)( ( s_srcId + 1u ) & 7u );
	uint16_t h = (uint16_t)( ( s_srcId << 9 ) | ( 1u << 8 ) | ( 2u << 6 ) | ( 1u << 5 ) | type );
	stub_rx( h, 0, 0 );
}

uint32_t phy_now_ms( void )
{
	return stub_now;
}

void phy_init( void )
{
}

bool phy_poll_attach( uint32_t nowMs )
{
	(void)nowMs;
	return stub_attached;
}

bool phy_rx_pop( pd_msg_t *m )
{
	if ( s_qn == 0 )
		return false;
	*m = s_q[0];
	memmove( &s_q[0], &s_q[1], sizeof( s_q[0] ) * (size_t)( s_qn - 1 ) );
	s_qn--;
	return true;
}

void phy_rx_flush( void )
{
	s_qn = 0;
}

uint8_t phy_take_hard_resets( void )
{
	uint8_t n = stub_hardResets;
	stub_hardResets = 0;
	if ( n )
		prl_reset( &stub_prl );
	return n;
}

int phy_tx( uint8_t type, uint8_t nobj, const uint32_t *obj, uint8_t rev )
{
	if ( nobj == 0 && type == PD_CTRL_SOFT_RESET )
		prl_reset( &stub_prl );
	stub_tx_t *t = &stub_tx[stub_ntx < STUB_MAX_TX ? stub_ntx : STUB_MAX_TX - 1];
	if ( stub_ntx < STUB_MAX_TX )
		stub_ntx++;
	t->header = pd_header( type, nobj, stub_prl.txId, rev );
	t->nobj = nobj;
	t->hardReset = false;
	for ( uint8_t i = 0; i < nobj; i++ )
		t->obj[i] = obj[i];
	prl_tx_done( &stub_prl );
	return stub_txResult;
}

void phy_tx_hard_reset( void )
{
	stub_tx_t *t = &stub_tx[stub_ntx < STUB_MAX_TX ? stub_ntx : STUB_MAX_TX - 1];
	if ( stub_ntx < STUB_MAX_TX )
		stub_ntx++;
	memset( t, 0, sizeof( *t ) );
	t->hardReset = true;
	prl_reset( &stub_prl );
	s_qn = 0;
}

bool phy_sink_tx_ok( void )
{
	stub_txOkCalls++;
	return stub_txOk;
}

void phy_get_stats( phy_stats_t *s )
{
	memset( s, 0, sizeof( *s ) );
	s->ccLine = 2;
	s->rpClass = RP_3A0;
}
