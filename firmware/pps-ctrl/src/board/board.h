// Board start-up helpers.

#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

// Read RCC_RSTSCKR of this boot, then clear the flags (RMVF) for the next
// boot. Call once, after SystemInit().
uint32_t board_take_reset_flags( void );

// Service mode. Forced true: every boot behaves as if the knob is held, so
// SDI stays on and the Developer Mode screen shows. Call first in main(),
// after SystemInit().
bool board_service_mode( void );

// Normal mode only (control panel D11, D12): SDI off (AFIO_PCFR1 SW_CFG =
// 100) and USART3 remap 01 (TX PC18, RX PC19), in one read-modify-write.
// Then PC18 = alternate push-pull output, PC19 = input with pull-up,
// through GPIOC->CFGXR. The only AFIO_PCFR1 write in the firmware. After
// it, the WCH-LinkE cannot reach the chip until a reset with the knob
// pressed (PA5).
void board_debug_pins_to_uart( void );

// Blue LED D1 on PB12, active high (10 kΩ to GND). led_ok() asks for two
// short flashes. led_step() runs them. Neither call waits.
void led_init( void );
void led_ok( void );
void led_step( uint32_t now );

#endif
