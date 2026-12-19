// Bit-bang I2C master. See i2c_bb.h.
//
// Based on the open-drain driver of firmware/hwtest/board_io.h, which was
// checked on this board with the SSD1306 module.

#include "ch32fun.h"

#include "board/i2c_bb.h"

#define PIN_SDA PB1
#define PIN_SCL PB3

#define HALF_US     3  // half of the SCL period; with the call and GPIO
                       // time the clock is about 85 kHz (bench)
#define SCL_WAIT_US 50 // SCL high time limit after release (the SSD1306
                       // does not stretch the clock; no module = no pull-up)

static inline void sda_low( void ) { funDigitalWrite( PIN_SDA, FUN_LOW ); }
static inline void sda_release( void ) { funDigitalWrite( PIN_SDA, FUN_HIGH ); }
static inline void scl_low( void ) { funDigitalWrite( PIN_SCL, FUN_LOW ); }
static inline bool sda_read( void ) { return funDigitalRead( PIN_SDA ); }
static inline void half( void ) { Delay_Us( HALF_US ); }

// Release SCL and wait until it is high. Return false on a time-out.
static bool scl_release( void )
{
	funDigitalWrite( PIN_SCL, FUN_HIGH );
	for ( int i = 0; i < SCL_WAIT_US; i++ )
	{
		if ( funDigitalRead( PIN_SCL ) )
			return true;
		Delay_Us( 1 );
	}
	return false;
}

void i2c_init( void )
{
	RCC->APB2PCENR |= RCC_APB2Periph_GPIOB;
	// OUTDR 1 first, so the switch to output gives no low pulse.
	sda_release();
	funDigitalWrite( PIN_SCL, FUN_HIGH );
	funPinMode( PIN_SDA, GPIO_CFGLR_OUT_10Mhz_OD );
	funPinMode( PIN_SCL, GPIO_CFGLR_OUT_10Mhz_OD );
	// A device that holds SDA low after a reset in the middle of a byte:
	// up to 9 clocks free it.
	for ( int i = 0; i < 9 && !sda_read(); i++ )
	{
		scl_low();
		half();
		if ( !scl_release() )
			break;
		half();
	}
}

static bool start( void )
{
	sda_release();
	if ( !scl_release() )
		return false;
	half();
	sda_low();
	half();
	scl_low();
	half();
	return true;
}

static void stop( void )
{
	sda_low();
	half();
	(void)scl_release();
	half();
	sda_release();
	half();
}

// One byte. Return true on ACK.
static bool put( uint8_t b )
{
	for ( int i = 7; i >= 0; i-- )
	{
		if ( b & ( 1u << i ) )
			sda_release();
		else
			sda_low();
		half();
		if ( !scl_release() )
			return false;
		half();
		scl_low();
	}
	// ACK bit: release SDA; the device pulls it low.
	sda_release();
	half();
	if ( !scl_release() )
		return false;
	half();
	bool ack = !sda_read();
	scl_low();
	half();
	return ack;
}

bool i2c_write( uint8_t addr7, const uint8_t *data, uint8_t n )
{
	if ( !start() )
	{
		stop();
		return false;
	}
	bool ok = put( (uint8_t)( addr7 << 1 ) );
	for ( uint8_t i = 0; i < n && ok; i++ )
		ok = put( data[i] );
	stop();
	return ok;
}

// One byte from the device. ack is the bit this master sends after it.
static bool get( uint8_t *b, bool ack )
{
	uint8_t v = 0;
	sda_release();
	for ( int i = 7; i >= 0; i-- )
	{
		half();
		if ( !scl_release() )
			return false;
		half();
		if ( sda_read() )
			v = (uint8_t)( v | ( 1u << i ) );
		scl_low();
	}
	if ( ack )
		sda_low();
	else
		sda_release();
	half();
	if ( !scl_release() )
		return false;
	half();
	scl_low();
	sda_release();
	half();
	*b = v;
	return true;
}

bool i2c_read( uint8_t addr7, uint8_t reg, uint8_t *data, uint8_t n )
{
	if ( !n || !data )
		return false;
	if ( !start() )
	{
		stop();
		return false;
	}
	bool ok = put( (uint8_t)( addr7 << 1 ) ) && put( reg );
	if ( ok )
		ok = start(); // repeated start
	if ( ok )
		ok = put( (uint8_t)( ( addr7 << 1 ) | 1u ) );
	for ( uint8_t i = 0; i < n && ok; i++ )
		ok = get( &data[i], i + 1u < n );
	stop();
	return ok;
}
