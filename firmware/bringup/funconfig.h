#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

// Decision D19: no ch32fun print back end. All USB output goes through the
// CDC writer in bringup.c.
#define FUNCONF_USE_DEBUGPRINTF     0
#define FUNCONF_USE_UARTPRINTF      0
#define FUNCONF_USE_USBPRINTF       0
#define FUNCONF_DEBUG_HARDFAULT     0

// Decision D19: no hardware interrupt stack. INTERRUPT_DECORATOR is then the
// plain "interrupt" attribute.
#define FUNCONF_ENABLE_HPE          0

#define FUNCONF_SYSTICK_USE_HCLK    1
#define FUNCONF_USE_HSI             1
#define FUNCONF_USE_5V_VDD          0

#endif
