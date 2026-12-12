// Host tests for src/pd/pps_limits: rounding, APDO choice, range checks
// and the voltage floor.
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

int main( void )
{
	test_round_select();
	return test_summary();
}
