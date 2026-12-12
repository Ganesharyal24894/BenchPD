// Host test helpers. See test.h.
// Fixtures: the PDOs of the owner's charger from the S7 bench test
// (notes/pd-detect/s7-results.md).

#include "test.h"

int test_pass;
int test_fail;

const uint32_t BENCH_PDO[5] = { 0x0801912cu, 0x0002d12cu, 0x0003c0fau, 0xc076213cu, 0xc0dc2137u };

int test_summary( void )
{
	printf( "host tests: %d passed, %d failed\n", test_pass, test_fail );
	return test_fail ? 1 : 0;
}
