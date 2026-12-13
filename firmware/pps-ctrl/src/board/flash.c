// Fast page erase and program. See flash.h.
//
// A port of firmware/pd-detect/flash_fast.c (RM sections 20.4.2 and
// 20.4.4-20.4.6). The FTPG or FTER bit stays set for all steps of one
// operation. The code waits for BSY = 0 with a time limit. It never
// writes FLASH->STATR: that write also changes BOOT_MODE and BOOT_LOCK.
// Interrupts are off only for the unlock key writes.

#include "ch32fun.h"

#include "board/flash.h"

// Longest wait for one flash step: 20 ms. A page erase takes at most
// 3.0 ms and a page program at most 2.0 ms (DS Table 3-11). SysTick runs
// at HCLK (FUNCONF_SYSTICK_USE_HCLK = 1, funconfig.h).
#define FLASH_WAIT_LIMIT_TICKS ( FUNCONF_SYSTEM_CORE_CLOCK / 1000u * 20u )

// Wait until BSY = 0. Return 0, or -1 at the time limit (the read-back of
// the caller then finds the error).
static int wait_not_busy( void )
{
	uint32_t start = SysTick->CNTL;
	while ( FLASH->STATR & FLASH_STATR_BSY )
	{
		if ( SysTick->CNTL - start > FLASH_WAIT_LIMIT_TICKS )
			return -1;
	}
	return 0;
}

// Unlock the flash controller and the fast mode. The key writes must come
// one after the other with no other access between them (RM 20.4.2).
static void unlock( void )
{
	__disable_irq();
	if ( FLASH->CTLR & FLASH_CTLR_LOCK )
	{
		FLASH->KEYR = FLASH_KEY1;
		FLASH->KEYR = FLASH_KEY2;
	}
	if ( FLASH->CTLR & FLASH_CTLR_FLOCK )
	{
		FLASH->MODEKEYR = FLASH_KEY1;
		FLASH->MODEKEYR = FLASH_KEY2;
	}
	__enable_irq();
}

static void lock( void )
{
	FLASH->CTLR |= FLASH_CTLR_FLOCK;
	FLASH->CTLR |= FLASH_CTLR_LOCK;
}

static uint32_t page_addr( uint8_t i )
{
	return ( i & 1u ) ? FLASH_PAGE_B : FLASH_PAGE_A;
}

static const uint8_t *page( uint8_t i )
{
	return (const uint8_t *)page_addr( i );
}

static void erase( uint8_t i )
{
	unlock();
	if ( wait_not_busy() == 0 )
	{
		FLASH->CTLR |= FLASH_CTLR_FTER;
		FLASH->ADDR = page_addr( i );
		FLASH->CTLR |= FLASH_CTLR_STRT;
		wait_not_busy();
		FLASH->CTLR &= ~FLASH_CTLR_FTER;
	}
	lock();
}

static void program( uint8_t i, const uint32_t *words )
{
	uint32_t addr = page_addr( i );
	unlock();
	if ( wait_not_busy() != 0 )
	{
		lock();
		return;
	}
	// Clear the 256-byte buffer, load 64 words, program the page.
	FLASH->CTLR |= FLASH_CTLR_FTPG;
	FLASH->CTLR |= FLASH_CTLR_BUFRST;
	int err = wait_not_busy();
	for ( unsigned k = 0; k < FLASH_PORT_PAGE_WORDS && !err; k++ )
	{
		*(volatile uint32_t *)( addr + 4u * k ) = words[k];
		FLASH->CTLR |= FLASH_CTLR_BUFLOAD;
		err = wait_not_busy();
	}
	if ( !err )
	{
		FLASH->ADDR = addr;
		FLASH->CTLR |= FLASH_CTLR_STRT;
		wait_not_busy();
	}
	FLASH->CTLR &= ~FLASH_CTLR_FTPG;
	lock();
}

const flash_port_t flash_port = { page, erase, program };
