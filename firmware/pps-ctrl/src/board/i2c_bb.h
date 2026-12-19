// Bit-bang I2C master on SDA = PB1, SCL = PB3, about 100 kHz.
//
// The pins are open-drain outputs: OUTDR 0 pulls the line low, OUTDR 1
// releases it. The pins never drive high; the pull-ups of the display
// module pull the lines high (control panel D13, requirements.md).
// No interrupt masking: a PD interrupt only makes a clock phase longer,
// which is safe for an I2C master. Main loop context only.

#ifndef I2C_BB_H
#define I2C_BB_H

#include <stdbool.h>
#include <stdint.h>

// GPIOB clock on, both lines released.
void i2c_init( void );

// Start, address (write), n bytes, stop. Return false on a NACK or when
// SCL does not go high (no pull-up, no module). n = 0: address probe.
bool i2c_write( uint8_t addr7, const uint8_t *data, uint8_t n );

// Write the register pointer, repeated start, then read n bytes. The last
// byte is NACKed. Return false on a NACK or a stuck SCL.
bool i2c_read( uint8_t addr7, uint8_t reg, uint8_t *data, uint8_t n );

#endif
