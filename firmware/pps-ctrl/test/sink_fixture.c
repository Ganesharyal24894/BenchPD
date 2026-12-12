// Host test fixture for the sink policy engine. See sink_fixture.h.

#include "app/console.h"
#include "app/ctl.h"
#include "lib/out.h"
#include "sink_fixture.h"
#include "test.h"

// Output ring as a string (drains the ring).
static char s_text[8192];
const char *take_text( void )
{
	int n = out_take( s_text, (int)sizeof( s_text ) - 1 );
	s_text[n] = 0;
	return s_text;
}

pe_t s_pe;

void step( void )
{
	pe_step( &s_pe, stub_now );
}

const stub_tx_t *last_tx( void )
{
	return stub_ntx ? &stub_tx[stub_ntx - 1] : 0;
}

void give_caps( const uint32_t *pdo, uint8_t n, uint16_t hdr )
{
	stub_rx( (uint16_t)( ( hdr & 0x8FFFu ) | ( (uint16_t)n << 12 ) ), n, pdo );
}

// Attach, Source_Capabilities, 5 V request, Accept, PS_RDY.
void bring_up( void )
{
	stub_reset();
	out_init();
	pe_init( &s_pe );
	ctl_init( &s_pe, 0x08000000u );
	console_init();
	step();
	CHECK( s_pe.state == PE_WAIT_CAPS );
	give_caps( BENCH_PDO, 5, BENCH_CAPS_HDR );
	step();
	CHECK( s_pe.state == PE_WAIT_ACCEPT );
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	stub_now += 5;
	step();
	CHECK( s_pe.state == PE_WAIT_PS_RDY );
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	stub_now += 100;
	step();
	CHECK( s_pe.state == PE_READY );
}

// Make the source answer the last Request with Accept and PS_RDY.
void accept_and_ready( void )
{
	stub_rx_ctrl( PD_CTRL_ACCEPT );
	stub_now += 5;
	step();
	stub_rx_ctrl( PD_CTRL_PS_RDY );
	stub_now += 100;
	step();
}
