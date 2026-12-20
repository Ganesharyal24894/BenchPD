// INA228 on the display I2C bus (SLYS021A). The shunt is marked R015
// (15 mΩ). ADCRANGE stays 0, so the shunt full scale is ±163.84 mV and
// about 10.9 A. One call of ina228_step() does one bus transfer.
// Main loop context only.

#ifndef INA228_H
#define INA228_H

#include <stdbool.h>
#include <stdint.h>

#define INA228_SHUNT_MOHM 15u

// Latest complete set. Units are fixed so the caller does no scaling.
// energy_uJ and charge_uC grow until the chip rolls them over.
typedef struct
{
	uint8_t addr;
	uint32_t seq;       // 1, 2, ... each completed set
	uint32_t vbus_uV;   // bus voltage, register 0x05
	int32_t shunt_nV;   // IN+ minus IN−, register 0x04
	int32_t current_uA; // register 0x07, after the 15 mΩ calibration
	uint32_t power_uW;  // register 0x08
	uint64_t energy_uJ; // register 0x09
	int64_t charge_uC;  // register 0x0A, negative when the current is
	int32_t die_mC;     // die temperature, register 0x06, millidegrees C
	uint16_t diag;      // DIAG_ALRT, register 0x0B
} ina228_sample_t;

// One bus transfer: search 0x40-0x4F, write the shunt calibration, then
// refresh the sample one register at a time.
void ina228_step( void );

// NULL until the first complete sample. The pointer stays valid.
const ina228_sample_t *ina228_sample( void );

// True after 0x40-0x4F have been tried and none is an INA228.
bool ina228_missing( void );

#endif
