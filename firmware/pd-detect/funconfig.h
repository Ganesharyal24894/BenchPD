#ifndef _FUNCONFIG_H
#define _FUNCONFIG_H

// pd-detect configuration (decision D19).
// The ch32fun usbpd_sink example had FUNCONF_USE_5V_VDD 1. This board has
// VDD = 3.3 V, so that line is removed. The ch32fun default is 0.

// No ch32fun print back end. All USB output goes through the CDC writer in
// usb_cdc.c. With these values, ch32fun defines no _write() and no putchar(),
// so a call to printf() or puts() stops the link.
#define FUNCONF_USE_DEBUGPRINTF     0
#define FUNCONF_USE_UARTPRINTF      0
#define FUNCONF_USE_USBPRINTF       0

// No hard-fault print. With 1, the fault handler waits for a debugger with no
// time limit.
#define FUNCONF_DEBUG_HARDFAULT     0

// No hardware interrupt stack. INTERRUPT_DECORATOR is then the plain
// "interrupt" attribute (F11).
#define FUNCONF_ENABLE_HPE          0

#define FUNCONF_SYSTICK_USE_HCLK    1
#define FUNCONF_USE_HSI             1

#endif
