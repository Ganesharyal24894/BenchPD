// Host test helpers: the CHECK macro, the pass and fail counts and the
// bench fixture. Each test binary links test.c.

#ifndef TEST_H
#define TEST_H

#include <stdint.h>
#include <stdio.h>

extern int test_pass;
extern int test_fail;

#define CHECK( cond )                                                            \
	do                                                                           \
	{                                                                            \
		if ( cond )                                                              \
			test_pass++;                                                         \
		else                                                                     \
		{                                                                        \
			test_fail++;                                                         \
			printf( "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond );             \
		}                                                                        \
	} while ( 0 )

// S7 bench capture: header 0x51a1, 5 PDOs.
extern const uint32_t BENCH_PDO[5];
#define BENCH_CAPS_HDR 0x51a1u

// Print "host tests: N passed, M failed". Return the exit code.
int test_summary( void );

#endif
