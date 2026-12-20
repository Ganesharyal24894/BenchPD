// INA228 driver. See ina228.h.
//
// Scales from SLYS021A. CURRENT_LSB is the ±163.84 mV full scale on a
// 15 mΩ shunt, divided by 2^19 (equation 3): 125/6 µA per current count.
// Equation 2 then gives SHUNT_CAL = 4096. Power, energy and charge use
// that same CURRENT_LSB (equations 5, 6 and 7).

#include "board/i2c_bb.h"
#include "board/ina228.h"

#define ADDR_LO 0x40u
#define ADDR_HI 0x4Fu
#define REG_SHUNT_CAL 0x02u
#define REG_VSHUNT    0x04u
#define REG_VBUS      0x05u
#define REG_DIETEMP   0x06u
#define REG_CURRENT   0x07u
#define REG_POWER     0x08u
#define REG_ENERGY    0x09u
#define REG_CHARGE    0x0Au
#define REG_DIAG      0x0Bu
#define REG_MFG       0x3Eu
#define REG_DEV       0x3Fu
#define SHUNT_CAL     4096u // equation 2 at this CURRENT_LSB and 15 mΩ

#define PH_PROBE  0
#define PH_MFG    1
#define PH_DEV    2
#define PH_CAL    3
#define PH_DIAG   4
#define PH_VBUS   5
#define PH_SHUNT  6
#define PH_TEMP   7
#define PH_CURR   8
#define PH_POWER  9
#define PH_ENERGY 10
#define PH_CHARGE 11
#define PH_MISSING 12

#define GOT_DIAG   ( 1u << 0 )
#define GOT_VBUS   ( 1u << 1 )
#define GOT_SHUNT  ( 1u << 2 )
#define GOT_TEMP   ( 1u << 3 )
#define GOT_CURR   ( 1u << 4 )
#define GOT_POWER  ( 1u << 5 )
#define GOT_ENERGY ( 1u << 6 )
#define GOT_CHARGE ( 1u << 7 )
#define GOT_ALL    0xFFu

static uint8_t s_addr = ADDR_LO;
static uint8_t s_phase = PH_PROBE;
static uint8_t s_got;
static uint8_t s_fails;
static ina228_sample_t s_build;
static ina228_sample_t s_pub;
static uint32_t s_seq;

static uint32_t be24( const uint8_t *b )
{
	return ( (uint32_t)b[0] << 16 ) | ( (uint32_t)b[1] << 8 ) | b[2];
}

static uint64_t be40( const uint8_t *b )
{
	return ( (uint64_t)b[0] << 32 ) | ( (uint64_t)b[1] << 24 ) | ( (uint64_t)b[2] << 16 ) |
		( (uint64_t)b[3] << 8 ) | b[4];
}

static int32_t sign20( uint32_t bits )
{
	int32_t s = (int32_t)bits;
	if ( s & 0x80000 )
		s |= ~0xFFFFF;
	return s;
}

static int64_t sign40( uint64_t bits )
{
	int64_t s = (int64_t)( bits & ( ( 1ULL << 40 ) - 1u ) );
	if ( s & ( 1LL << 39 ) )
		s -= 1LL << 40;
	return s;
}

// Constant 64-bit division, compiled so it does not pull in the general
// divider. Energy is count * 3200 / 3. Charge is count * 125 / 6.
static uint64_t __attribute__( ( noinline, optimize( "O2" ) ) ) divu3( uint64_t x )
{
	return x / 3u;
}

static int64_t __attribute__( ( noinline, optimize( "O2" ) ) ) divs6( int64_t x )
{
	return x / 6;
}

static void next_addr( void )
{
	if ( s_addr >= ADDR_HI )
		s_phase = PH_MISSING;
	else
	{
		s_addr++;
		s_phase = PH_PROBE;
	}
	s_fails = 0;
}

static void fail( void )
{
	if ( ++s_fails >= 8u )
		next_addr();
}

static bool read_n( uint8_t reg, uint8_t *b, uint8_t n )
{
	if ( !i2c_read( s_addr, reg, b, n ) )
	{
		fail();
		return false;
	}
	s_fails = 0;
	return true;
}

static void publish( void )
{
	if ( s_got != GOT_ALL )
	{
		s_got = 0;
		s_phase = PH_DIAG;
		return;
	}
	s_build.addr = s_addr;
	s_build.seq = ++s_seq;
	s_pub = s_build;
	s_got = 0;
	s_phase = PH_DIAG;
}

void ina228_step( void )
{
	uint8_t b[5];
	switch ( s_phase )
	{
	case PH_PROBE:
		if ( !i2c_write( s_addr, 0, 0 ) )
			next_addr();
		else
			s_phase = PH_MFG;
		return;
	case PH_MFG:
		if ( !read_n( REG_MFG, b, 2 ) )
			return;
		if ( ( (uint16_t)b[0] << 8 | b[1] ) != 0x5449u )
			next_addr();
		else
			s_phase = PH_DEV;
		return;
	case PH_DEV:
		if ( !read_n( REG_DEV, b, 2 ) )
			return;
		if ( ( ( (uint16_t)b[0] << 8 | b[1] ) >> 4 ) != 0x228u )
			next_addr();
		else
			s_phase = PH_CAL;
		return;
	case PH_CAL:
	{
		uint8_t w[3] = { REG_SHUNT_CAL, (uint8_t)( SHUNT_CAL >> 8 ), (uint8_t)SHUNT_CAL };
		if ( !i2c_write( s_addr, w, 3 ) )
			fail();
		else
		{
			s_fails = 0;
			s_got = 0;
			s_phase = PH_DIAG;
		}
		return;
	}
	case PH_DIAG:
		if ( !read_n( REG_DIAG, b, 2 ) )
			return;
		s_build.diag = (uint16_t)( ( (uint16_t)b[0] << 8 ) | b[1] );
		s_got |= GOT_DIAG;
		s_phase = PH_VBUS;
		return;
	case PH_VBUS:
		if ( !read_n( REG_VBUS, b, 3 ) )
			return;
		// Bits 23-4, 195.3125 µV/LSB = 3125/16 µV.
		s_build.vbus_uV = ( ( be24( b ) >> 4 ) * 3125u ) / 16u;
		s_got |= GOT_VBUS;
		s_phase = PH_SHUNT;
		return;
	case PH_SHUNT:
		if ( !read_n( REG_VSHUNT, b, 3 ) )
			return;
		// Bits 23-4, 312.5 nV/LSB at ADCRANGE 0 = 625/2 nV.
		s_build.shunt_nV = sign20( be24( b ) >> 4 ) * 625 / 2;
		s_got |= GOT_SHUNT;
		s_phase = PH_TEMP;
		return;
	case PH_TEMP:
		if ( !read_n( REG_DIETEMP, b, 2 ) )
			return;
		// 7.8125 m°C/LSB = 125/16 m°C. Result in millidegrees C.
		s_build.die_mC = (int32_t)(int16_t)( ( (uint16_t)b[0] << 8 ) | b[1] ) * 125 / 16;
		s_got |= GOT_TEMP;
		s_phase = PH_CURR;
		return;
	case PH_CURR:
		if ( !read_n( REG_CURRENT, b, 3 ) )
			return;
		// 125/6 µA per count.
		s_build.current_uA = sign20( be24( b ) >> 4 ) * 125 / 6;
		s_got |= GOT_CURR;
		s_phase = PH_POWER;
		return;
	case PH_POWER:
		if ( !read_n( REG_POWER, b, 3 ) )
			return;
		// 3.2 × CURRENT_LSB = 200/3 µW per count. All 24 bits.
		s_build.power_uW = ( be24( b ) * 200u ) / 3u;
		s_got |= GOT_POWER;
		s_phase = PH_ENERGY;
		return;
	case PH_ENERGY:
		if ( !read_n( REG_ENERGY, b, 5 ) )
			return;
		// 16 × 3.2 × CURRENT_LSB = 3200/3 µJ per count.
		s_build.energy_uJ = divu3( be40( b ) * 3200u );
		s_got |= GOT_ENERGY;
		s_phase = PH_CHARGE;
		return;
	case PH_CHARGE:
		if ( !read_n( REG_CHARGE, b, 5 ) )
			return;
		// CURRENT_LSB = 125/6 µC per count. 40-bit two's complement.
		s_build.charge_uC = divs6( sign40( be40( b ) ) * 125 );
		s_got |= GOT_CHARGE;
		publish();
		return;
	default:
		return;
	}
}

const ina228_sample_t *ina228_sample( void )
{
	return s_seq ? &s_pub : 0;
}

bool ina228_missing( void )
{
	return s_phase == PH_MISSING;
}
