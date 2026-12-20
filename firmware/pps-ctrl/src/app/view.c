// Text of the control panel lines. See view.h.

#include "app/ctl.h"
#include "app/view.h"
#include "pd/pd_msg.h"

// Line builder: never writes past VIEW_MAX characters.
typedef struct
{
	char *out;
	unsigned n;
} line_t;

static void put_c( line_t *l, char c )
{
	if ( l->n < VIEW_MAX )
		l->out[l->n++] = c;
	l->out[l->n] = 0;
}

static void put_s( line_t *l, const char *s )
{
	while ( *s )
		put_c( l, *s++ );
}

static void put_u( line_t *l, unsigned v )
{
	char d[10];
	unsigned n = 0;
	do
	{
		d[n++] = (char)( '0' + v % 10u );
		v /= 10u;
	} while ( v );
	while ( n )
		put_c( l, d[--n] );
}

// milli / 1000 with "places" decimals (1 or 2), cut off, then unit.
static void put_milli( line_t *l, unsigned milli, unsigned places, const char *unit )
{
	put_u( l, milli / 1000u );
	put_c( l, '.' );
	unsigned frac = milli % 1000u;
	if ( places == 1u )
		put_c( l, (char)( '0' + frac / 100u ) );
	else
	{
		put_c( l, (char)( '0' + frac / 100u ) );
		put_c( l, (char)( '0' + frac / 10u % 10u ) );
	}
	put_s( l, unit );
}

static line_t begin( char *out )
{
	line_t l = { out, 0 };
	out[0] = 0;
	return l;
}

void view_contract( const pe_t *pe, int lastUserResult, char st[VIEW_MAX + 1], char cv[VIEW_MAX + 1],
	char ci[VIEW_MAX + 1] )
{
	line_t l = begin( st );
	line_t v = begin( cv );
	line_t i = begin( ci );
	if ( pe->active.kind != CT_NONE )
	{
		put_milli( &v, pe->active.mv, 2, "V" );
		put_milli( &i, pe->active.ma, 2, "A" );
	}
	if ( lastUserResult == PE_REQ_REFUSED || lastUserResult == PE_REQ_REV20 )
		put_s( &l, "REFUSED" );
	else if ( pe->active.kind == CT_PPS )
		put_s( &l, pe->targetPending ? "PPS" : "PPS OK" );
	else if ( pe->active.kind == CT_FIXED )
	{
		// Fixed 5 V keeps the short word. Another fixed PDO shows its voltage.
		if ( pe->active.mv == 5000u )
			put_s( &l, "5V fixed" );
		else
		{
			put_u( &l, pe->active.mv / 1000u );
			if ( pe->active.mv % 1000u )
			{
				put_c( &l, '.' );
				put_c( &l, (char)( '0' + ( pe->active.mv % 1000u ) / 100u ) );
			}
			put_s( &l, "V fixed" );
		}
	}
	else
		put_s( &l, "waiting" );
}

void view_volts( uint16_t mv, char out[VIEW_MAX + 1] )
{
	line_t l = begin( out );
	put_milli( &l, mv, 2, "V" );
}

void view_amps( uint16_t ma, char out[VIEW_MAX + 1] )
{
	line_t l = begin( out );
	put_milli( &l, ma, 2, "A" );
}

void view_range( const pps_range_t *r, char l1[VIEW_MAX + 1], char l2[VIEW_MAX + 1] )
{
	line_t l = begin( l1 );
	line_t m = begin( l2 );
	if ( !r->any )
	{
		put_s( &l, "no PPS" );
		return;
	}
	put_milli( &l, ( r->minMv + 99u ) / 100u * 100u, 1, "-" );
	put_milli( &l, r->maxMv, 1, "V" );
	put_s( &m, "max " );
	put_milli( &m, r->maxMa, 2, "A" );
}

void view_range_line( const pps_range_t *r, char out[VIEW_MAX + 1] )
{
	char a[VIEW_MAX + 1], b[VIEW_MAX + 1];
	view_range( r, a, b );
	line_t l = begin( out );
	put_s( &l, a );
	if ( b[0] )
	{
		put_c( &l, ' ' );
		put_s( &l, b );
	}
}

void view_charger_line( const uint32_t *pdo, uint8_t n, char out[VIEW_MAX + 1] )
{
	pps_range_t r;
	pd_pps_range_raw( pdo, n, &r );
	line_t l = begin( out );
	if ( !r.any )
	{
		put_s( &l, "no PPS" );
		return;
	}
	put_s( &l, "PPS " );
	put_milli( &l, ( r.minMv + 99u ) / 100u * 100u, 1, "-" );
	put_milli( &l, r.maxMv, 1, "V " );
	put_milli( &l, r.maxMa, 2, "A" );
}

void view_pdo( uint32_t pdo, char out[VIEW_MAX + 1] )
{
	line_t l = begin( out );
	pd_pdo_info_t info;
	pd_pdo_decode( pdo, &info );
	switch ( info.kind )
	{
	case PDO_KIND_FIXED:
		put_s( &l, "F " );
		put_milli( &l, info.maxMv, 2, "V " );
		put_milli( &l, info.maxMa, 2, "A" );
		break;
	case PDO_KIND_PPS:
	case PDO_KIND_VARIABLE:
		put_c( &l, info.kind == PDO_KIND_PPS ? 'P' : 'V' );
		put_milli( &l, info.minMv, 1, "-" );
		put_milli( &l, info.maxMv, 1, "V " );
		put_milli( &l, info.maxMa, 2, "A" );
		break;
	case PDO_KIND_BATTERY:
		put_c( &l, 'B' );
		put_milli( &l, info.minMv, 1, "-" );
		put_milli( &l, info.maxMv, 1, "V" );
		break;
	default:
		put_s( &l, "APDO" );
		break;
	}
}

void view_preset( uint16_t mv, uint16_t ma, bool na, char out[VIEW_MAX + 1] )
{
	line_t l = begin( out );
	if ( mv == 0 )
	{
		put_s( &l, "--" );
		return;
	}
	put_milli( &l, mv, 2, "V " );
	put_milli( &l, ma, 2, na ? "A n/a" : "A" );
}

void view_now( uint16_t mv, uint16_t ma, char out[VIEW_MAX + 1] )
{
	line_t l = begin( out );
	put_s( &l, "now " );
	put_milli( &l, mv, 2, "V " );
	put_milli( &l, ma, 2, "A" );
}

uint8_t view_check( int result, const pd_pps_status_t *st, bool clSeen, char out[3][VIEW_MAX + 1] )
{
	static const char *const one[] = { "not checked", "checking...", "no PPS contract", 0, "no answer",
		"not supported" };
	line_t l = begin( out[0] );
	if ( result != CTL_RB_DATA )
	{
		put_s( &l, one[result <= CTL_RB_NOT_SUP ? result : 0] );
		return 1;
	}
	// "V: yes   I: no": the V value padded to 6 characters.
	bool v = st->vRaw != PPS_ST_V_NONE, i = st->iRaw != PPS_ST_I_NONE;
	put_s( &l, v ? "V: yes   I: " : "V: no    I: " );
	put_s( &l, i ? "yes" : "no" );
	line_t c = begin( out[1] );
	if ( clSeen )
	{
		put_s( &c, "CL: yes" );
		return 2;
	}
	put_s( &c, "CL: flag only" );
	line_t d = begin( out[2] );
	put_s( &d, "(not confirmed)" );
	return 3;
}
