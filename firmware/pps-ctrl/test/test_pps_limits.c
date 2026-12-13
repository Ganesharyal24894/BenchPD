// Host tests for src/pd/pps_limits: rounding, APDO choice, range checks,
// the PPS range helpers and the voltage floor.
// Build and run: "make test" in firmware/pps-ctrl/.

#include "pd/pps_limits.h"
#include "test.h"

static void test_round_select( void )
{
	CHECK( pd_round_step( 9000, 20 ) == 9000 );
	CHECK( pd_round_step( 9009, 20 ) == 9000 );
	CHECK( pd_round_step( 9010, 20 ) == 9020 ); // half step goes up
	CHECK( pd_round_step( 3290, 20 ) == 3300 );
	CHECK( pd_round_step( 1024, 50 ) == 1000 );
	CHECK( pd_round_step( 1025, 50 ) == 1050 );
	CHECK( pd_round_step( 975, 50 ) == 1000 );

	pd_sel_t s;
	pd_select_apdo( BENCH_PDO, 5, 9000, 1500, &s );
	CHECK( s.result == SEL_OK && s.pos == 5 );
	// 5.00 V 2.00 A: both APDOs cover it; the lower maximum voltage wins.
	pd_select_apdo( BENCH_PDO, 5, 5000, 2000, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	// 5.00 V 2.90 A: only APDO 4 (3.00 A).
	pd_select_apdo( BENCH_PDO, 5, 5000, 2900, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	// 9.00 V 2.90 A: APDO 5 has 2.75 A only.
	pd_select_apdo( BENCH_PDO, 5, 9000, 2900, &s );
	CHECK( s.result == SEL_I_HIGH && s.pos == 0 && s.limit == 2750 );
	// Edges of the ranges.
	pd_select_apdo( BENCH_PDO, 5, 3300, 1000, &s );
	if ( PPS_V_FLOOR_MV <= 3300u )
		CHECK( s.result == SEL_OK && s.pos == 4 );
	else
		CHECK( s.result == SEL_V_RANGE );
	if ( PPS_V_FLOOR_MV == 4000u )
	{
		pd_select_apdo( BENCH_PDO, 5, 4000, 1000, &s );
		CHECK( s.result == SEL_OK && s.pos == 4 );
		pd_select_apdo( BENCH_PDO, 5, 3980, 1000, &s );
		CHECK( s.result == SEL_V_RANGE );
	}
	pd_select_apdo( BENCH_PDO, 5, 11000, 2750, &s );
	CHECK( s.result == SEL_OK && s.pos == 5 );
	pd_select_apdo( BENCH_PDO, 5, 5900, 3000, &s );
	CHECK( s.result == SEL_OK && s.pos == 4 );
	pd_select_apdo( BENCH_PDO, 5, 5920, 3000, &s );
	CHECK( s.result == SEL_I_HIGH ); // only APDO 5 covers 5.92 V
	pd_select_apdo( BENCH_PDO, 5, 3280, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 11020, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 12000, 1000, &s );
	CHECK( s.result == SEL_V_RANGE );
	pd_select_apdo( BENCH_PDO, 5, 9000, 950, &s );
	CHECK( s.result == SEL_I_LOW );
	pd_select_apdo( BENCH_PDO, 5, 9010, 1000, &s );
	CHECK( s.result == SEL_BAD_STEP );
	pd_select_apdo( BENCH_PDO, 3, 9000, 1500, &s ); // fixed PDOs only
	CHECK( s.result == SEL_NO_PPS );
	CHECK( pd_pps_low_mv( 3300 ) == ( PPS_V_FLOOR_MV > 3300u ? PPS_V_FLOOR_MV : 3300u ) );
}

static void test_range( void )
{
	pps_range_t r;
	// Owner charger: APDO 4 3.3-5.9 V 3.00 A, APDO 5 3.3-11.0 V 2.75 A.
	pd_pps_range( BENCH_PDO, 5, &r );
	CHECK( r.any && r.maxMv == 11000 && r.maxMa == 3000 );
	CHECK( r.minMv == ( PPS_V_FLOOR_MV > 3300u ? PPS_V_FLOOR_MV : 3300u ) );
	if ( PPS_V_FLOOR_MV == 4000u )
		CHECK( r.minMv == 4000 ); // the floor moves the minimum
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, 5900 ) == 3000 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, 5920 ) == 2750 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, 11000 ) == 2750 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, 11020 ) == 0 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, r.minMv ) == 3000 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 5, (uint16_t)( r.minMv - 20u ) ) == 0 );

	// The range agrees with pd_select_apdo() at the ends.
	pd_sel_t s;
	pd_select_apdo( BENCH_PDO, 5, r.minMv, PPS_MIN_MA, &s );
	CHECK( s.result == SEL_OK );
	pd_select_apdo( BENCH_PDO, 5, r.maxMv, pd_pps_max_ma( BENCH_PDO, 5, r.maxMv ), &s );
	CHECK( s.result == SEL_OK );

	// No APDO: any = false, no current.
	pd_pps_range( BENCH_PDO, 3, &r );
	CHECK( !r.any && r.minMv == 0 && r.maxMv == 0 && r.maxMa == 0 );
	CHECK( pd_pps_max_ma( BENCH_PDO, 3, 5000 ) == 0 );

	// An APDO with min > max or 0 A does not count.
	const uint32_t bad[] = { BENCH_PDO[0], 0xc0422100u /* 3.3-3.3 V 0 A */,
		0xc084643cu /* min 10.0 V > max 6.6 V */ };
	pd_pps_range( bad, 3, &r );
	CHECK( !r.any );
	CHECK( pd_pps_max_ma( bad, 3, 3300 ) == 0 );

	// An APDO below the floor does not count (floor 4000 build only).
	const uint32_t low[] = { BENCH_PDO[0], 0xc048213cu /* 3.3-3.6 V 3.00 A */ };
	pd_pps_range( low, 2, &r );
	CHECK( r.any == ( PPS_V_FLOOR_MV <= 3600u ) );
	CHECK( pd_pps_max_ma( low, 2, 3600 ) == ( PPS_V_FLOOR_MV <= 3600u ? 3000 : 0 ) );
}

int main( void )
{
	test_round_select();
	test_range();
	return test_summary();
}
