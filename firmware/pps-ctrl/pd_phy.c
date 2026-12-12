// PD PHY and protocol layer of the sink. See pd_phy.h.
//
// Sources of the register sequences:
// - Attach detection, CC pins as floating inputs, PHY at 3.3 V, receive
//   start: firmware/pd-detect/pd_listen.c (proven on the bench, S7).
// - Transmit, GoodCRC reply, wait for GoodCRC with retries, Hard Reset
//   send: WCH EVT EXAM/USBPD/USBPD_SNK/User/PD_Process.c (PD_Phy_SendPack,
//   PD_Send_Handle, USBPD_IRQHandler, STA_TX_HRST), and ch32fun
//   examples_x035/usbpd_sink/usbpd.h (SendMessage). Changes:
//   - Each wait has a time limit.
//   - Flags are cleared by a write of that flag only (the register is
//     write-1-to-clear, RM section 21.2.12).
//   - The CRC of each received packet is checked before the GoodCRC.
//   - The GoodCRC MessageID must match the counter (PD32 9.1.2.2.1.6).
//
// Rules for this file:
// - No print here. The interrupt handler only counts and queues.
// - PD_RST_EN stays 0: a received Hard Reset must not reset the chip
//   (RM section 21.2.2; plan.md F1.4).
// - CC_PU stays 0 (the board has external 5.1 kOhm Rd, plan.md F2).
// - CC_LVE is 1 only during a transmit, on the active CC pin, as in EVT
//   PD_Phy_SendPack. DS Table 3-17 gives vSwing 1.04-1.20 V only for the
//   low voltage output mode (PD32 vSwing 1.05-1.2 V).
// - PC18/PC19 (SWDIO/SWCLK) and AFIO_PCFR1 are not touched.

#include "ch32fun.h"
#include <string.h>

#include "lib/crc32.h"
#include "pd/pd_phy.h"

#define TICKS_PER_US ( FUNCONF_SYSTEM_CORE_CLOCK / 1000000u )
#define TICKS_PER_MS ( FUNCONF_SYSTEM_CORE_CLOCK / 1000u )

// GoodCRC start delay after the end of the received packet. tInterFrameGap
// is at least 25 us (PD32 Table 5.10). EVT
// waits 30 us (PD_Process.c, USBPD_IRQHandler). tTransmit is at most
// 195 us (PD32 Table 7.9).
#define GOODCRC_DELAY_TICKS ( 30u * TICKS_PER_US )

// tReceive 0.9-1.1 ms (PD32 Table 7.9): wait for the GoodCRC.
#define T_RECEIVE_TICKS ( 1000u * TICKS_PER_US )

// Time limit for one transmit. The longest packet here is 2 + 28 bytes plus
// 4 CRC bytes: 64 preamble + 20 SOP + 34 x 10 + 5 EOP = 429 bits at
// 300 kbit/s = 1.43 ms (PD32 chapter 5). A Hard Reset is about 0.3 ms.
#define T_TX_MAX_TICKS ( 3000u * TICKS_PER_US )

// nRetryCount (PD32 Table 7.11: 2; PD 2.0 Table 6-34: 3, plan.md F1.2).
#define N_RETRY_REV30 2u
#define N_RETRY_REV20 3u

// Attach detection (pd-detect D9, as in EVT PD_Det_Proc: 5 polls).
#define ATTACH_POLL_MS  1u
#define ATTACH_DEBOUNCE 5u

// Largest SOP packet: 2 header bytes, 7 data objects, 4 CRC bytes.
#define PKT_MAX ( 2u + 4u * PD_MAX_OBJ + 4u )

#define RXQ_SLOTS 8u

// DMA buffers. The DMA has no length limit and a packet can have up to
// 510 bytes (RM section 21.1), so the receive buffer has 512 bytes
// (pd-detect D11). Both must be 4-byte aligned (RM section 21.2.18).
static __attribute__( ( aligned( 4 ) ) ) uint8_t s_rxBuf[512];
static __attribute__( ( aligned( 4 ) ) ) uint8_t s_txBuf[PKT_MAX];

// Mask and unmask the PD interrupt. The compiler barrier makes the main
// loop read s_prl and s_stats again after the mask (they are not volatile,
// and the build uses -flto).
#define PD_IRQ_OFF()                                \
	do                                              \
	{                                               \
		NVIC_DisableIRQ( USBPD_IRQn );              \
		__asm volatile( "" ::: "memory" );          \
	} while ( 0 )
#define PD_IRQ_ON()                                 \
	do                                              \
	{                                               \
		__asm volatile( "" ::: "memory" );          \
		if ( s_attached )                           \
			NVIC_EnableIRQ( USBPD_IRQn );           \
	} while ( 0 )

static pd_msg_t s_q[RXQ_SLOTS];
static volatile uint8_t s_qHead; // written by the interrupt handler
static volatile uint8_t s_qTail; // written by the main loop

static pd_prl_t s_prl;
static volatile uint8_t s_hardResets;
static phy_stats_t s_stats;
static bool s_attached;

// Time base (main loop only).
static uint32_t s_lastTicks;
static uint32_t s_tickRem;
static uint32_t s_ms;

// Attach state.
static uint32_t s_lastPollMs;
static uint8_t s_lastLine;
static uint8_t s_sameCount;

uint32_t phy_now_ms( void )
{
	// SysTick runs at HCLK (FUNCONF_SYSTICK_USE_HCLK = 1, ch32fun.c sets
	// SysTick->CTLR = 5 in SystemInit). CNTL is the low 32 bits. It wraps
	// after 89 s, so add the difference of each call. The main loop calls
	// this much more often than once in 89 s.
	uint32_t t = SysTick->CNTL;
	s_tickRem += t - s_lastTicks;
	s_lastTicks = t;
	s_ms += s_tickRem / TICKS_PER_MS;
	s_tickRem %= TICKS_PER_MS;
	return s_ms;
}

static volatile uint16_t *active_port( void )
{
	return ( USBPD->CONFIG & CC_SEL ) ? &USBPD->PORT_CC2 : &USBPD->PORT_CC1;
}

// Receive mode (pd_listen.c rx_start, plus the DMA address as in EVT
// PD_Rx_Mode, because a transmit changes it). BMC_CLK_CNT for receive:
// RM section 21.2.3, ch32fun UPD_TMR_RX.
static void rx_start( void )
{
	USBPD->DMA = (uint32_t)s_rxBuf;
	USBPD->BMC_CLK_CNT = UPD_TMR_RX;
	USBPD->CONTROL = ( USBPD->CONTROL & ~PD_TX_EN ) | BMC_START;
}

// Send len bytes of s_txBuf with the given SOP or reset ordered set, then
// go back to receive mode. The hardware adds the CRC (RM section 21.1). The
// PD interrupt must be masked or the caller must be the handler.
static bool tx_raw( uint16_t len, uint8_t sop )
{
	volatile uint16_t *port = active_port();
	*port |= CC_LVE;
	USBPD->BMC_CLK_CNT = UPD_TMR_TX; // RM section 21.2.3, ch32fun UPD_TMR_TX
	USBPD->DMA = (uint32_t)s_txBuf;
	USBPD->TX_SEL = sop;
	USBPD->BMC_TX_SZ = len;
	USBPD->STATUS = IF_TX_END;
	USBPD->CONTROL |= PD_TX_EN;
	USBPD->CONTROL |= BMC_START;

	bool ok = true;
	uint32_t t0 = SysTick->CNTL;
	while ( ( USBPD->STATUS & IF_TX_END ) == 0 )
	{
		if ( (uint32_t)( SysTick->CNTL - t0 ) > T_TX_MAX_TICKS )
		{
			ok = false;
			s_stats.txTimeouts++;
			break;
		}
	}
	USBPD->STATUS = IF_TX_END;
	*port &= ~CC_LVE;
	rx_start();
	return ok;
}

// Results of rx_packet().
#define RXP_NONE    0
#define RXP_GOODCRC 1
#define RXP_MSG     2

// Handle one received packet (IF_RX_ACT is set in st). t0 is the time when
// the packet end was seen. For a valid non-GoodCRC message: send GoodCRC,
// check the MessageID, queue the message. Used by the interrupt handler and
// by the GoodCRC wait in phy_tx().
static int rx_packet( uint32_t t0, uint8_t st, uint8_t *goodcrcId )
{
	uint16_t cnt = USBPD->BMC_BYTE_CNT; // includes the 4 CRC bytes (plan.md F5)
	USBPD->STATUS = IF_RX_ACT;

	// BMC_AUX = 01: SOP (RM section 21.2.12). SOP' and SOP'' are not for
	// this port. No GoodCRC for them.
	if ( ( st & BMC_AUX_MASK ) != BMC_AUX_SOP0 )
	{
		rx_start();
		return RXP_NONE;
	}
	if ( cnt < 6u || cnt > PKT_MAX )
	{
		s_stats.lenErrs++;
		rx_start();
		return RXP_NONE;
	}
	if ( !crc32_check( s_rxBuf, cnt ) )
	{
		// No GoodCRC for a bad packet. The sender retries when its
		// CRCReceiveTimer expires (PD32 7.31.1).
		s_stats.crcErrs++;
		rx_start();
		return RXP_NONE;
	}

	uint16_t hdr = (uint16_t)( s_rxBuf[0] | ( s_rxBuf[1] << 8 ) );
	uint8_t ndo = PD_HDR_NDO( hdr );
	if ( cnt != 6u + 4u * ndo )
	{
		s_stats.lenErrs++;
		rx_start();
		return RXP_NONE;
	}
	if ( pd_is_ctrl( hdr, PD_CTRL_GOODCRC ) )
	{
		*goodcrcId = PD_HDR_MSGID( hdr );
		rx_start();
		return RXP_GOODCRC;
	}

	// Copy the message before the receiver starts again.
	pd_msg_t m;
	m.header = hdr;
	m.nobj = ndo;
	for ( uint8_t i = 0; i < ndo; i++ )
	{
		const uint8_t *p = &s_rxBuf[2u + 4u * i];
		m.obj[i] = (uint32_t)p[0] | ( (uint32_t)p[1] << 8 ) | ( (uint32_t)p[2] << 16 ) | ( (uint32_t)p[3] << 24 );
	}

	// GoodCRC (PD32 9.1.2.3.3), not earlier than tInterFrameGap.
	uint16_t g = pd_goodcrc_header( hdr );
	while ( (uint32_t)( SysTick->CNTL - t0 ) < GOODCRC_DELAY_TICKS )
		;
	s_txBuf[0] = (uint8_t)g;
	s_txBuf[1] = (uint8_t)( g >> 8 );
	tx_raw( 2, UPD_SOP0 );

	// MessageID check after the GoodCRC (PD32 9.1.2.3.4).
	if ( !prl_rx_check( &s_prl, hdr ) )
	{
		s_stats.rxDups++;
		return RXP_NONE;
	}
	uint8_t head = s_qHead;
	if ( (uint8_t)( head - s_qTail ) >= RXQ_SLOTS )
	{
		s_stats.overruns++;
		return RXP_MSG;
	}
	s_q[head % RXQ_SLOTS] = m;
	__asm volatile( "" ::: "memory" );
	s_qHead = (uint8_t)( head + 1u );
	s_stats.rxMsgs++;
	return RXP_MSG;
}

// Hard Reset signaling received (BMC_AUX = 10 with IF_RX_RESET, RM
// section 21.2.12). Reset the protocol layer (PD32 9.1.2.4).
static void rx_reset( uint8_t st )
{
	USBPD->STATUS = IF_RX_RESET;
	if ( ( st & BMC_AUX_MASK ) == BMC_AUX_SOP1_HRST )
	{
		prl_reset( &s_prl );
		s_hardResets++;
	}
	rx_start();
}

void USBPD_IRQHandler( void ) INTERRUPT_DECORATOR;
void USBPD_IRQHandler( void )
{
	uint32_t t0 = SysTick->CNTL;
	uint8_t st = USBPD->STATUS;
	uint8_t id;

	if ( st & IF_RX_ACT )
		(void)rx_packet( t0, st, &id ); // a GoodCRC here is not for a send: ignore it
	if ( st & IF_RX_RESET )
		rx_reset( st );
	if ( st & BUF_ERR )
	{
		USBPD->STATUS = BUF_ERR;
		s_stats.bufErrs++;
	}
	if ( st & IF_TX_END )
		USBPD->STATUS = IF_TX_END; // tx_raw() normally clears it first
}

void phy_init( void )
{
	s_lastTicks = SysTick->CNTL;
	s_tickRem = 0;
	s_ms = 0;
	prl_reset( &s_prl );
	s_qHead = s_qTail = 0;
	s_hardResets = 0;
	memset( &s_stats, 0, sizeof( s_stats ) );
	s_attached = false;
	s_lastPollMs = 0;
	s_lastLine = 0;
	s_sameCount = 0;

	RCC->APB2PCENR |= RCC_APB2Periph_GPIOC | RCC_APB2Periph_AFIO;
	RCC->AHBPCENR |= RCC_USBPD;

	// PC14 (CC1) and PC15 (CC2): floating input (pd_listen.c, EVT PD_Init).
	// Only bits 31:24 of GPIOC_CFGHR change. PC18/PC19 are in another
	// register (GPIOC_CFGXR) and stay as they are.
	GPIOC->CFGHR = ( GPIOC->CFGHR & ~( 0xFFu << 24 ) ) | ( GPIO_CFGLR_IN_FLOAT << 24 ) |
		( GPIO_CFGLR_IN_FLOAT << 28 );

	// PHY uses VDD = 3.3 V directly, high-threshold input (RM p.75 AFIO_CTLR
	// bits 8 and 9, plan.md F2). This is AFIO_CTLR, not AFIO_PCFR1.
	AFIO->CTLR |= USBPD_IN_HVT | USBPD_PHY_V33;

	USBPD->CONFIG |= PD_ALL_CLR;
	USBPD->CONFIG &= ~PD_ALL_CLR;
	USBPD->DMA = (uint32_t)s_rxBuf;
	// IE_TX_END is on, as in EVT (set before the first transmit) and ch32fun
	// USBPD_Init. The code polls IF_TX_END; the RM does not say if the flag
	// needs the enable bit. The handler clears IF_TX_END before it returns,
	// and an entry with no flag set does nothing. PD_RST_EN = 0.
	USBPD->CONFIG = IE_RX_ACT | IE_RX_RESET | IE_TX_END | PD_DMA_EN | PD_FILT_EN;
	USBPD->STATUS = BUF_ERR | IF_RX_BIT | IF_RX_BYTE | IF_RX_ACT | IF_RX_RESET | IF_TX_END;
}

// Set the comparator level of one CC port and read the comparator output.
// Only bits 7:5 change (plan.md F2). Delay as in EVT PD_Detect.
static bool cc_above( volatile uint16_t *port, uint16_t level )
{
	*port = ( *port & ~CC_CMP_MASK ) | level;
	Delay_Us( 2 );
	return ( *port & PA_CC_AI ) != 0;
}

bool phy_poll_attach( uint32_t nowMs )
{
	if ( s_attached )
		return true;
	if ( (uint32_t)( nowMs - s_lastPollMs ) < ATTACH_POLL_MS )
		return false;
	s_lastPollMs = nowMs;

	// 0.22 V level: below vRd-USB min 0.277 V, above vRa (TC25 Table 4-36,
	// plan.md F3, pd-detect D9).
	bool cc1 = cc_above( &USBPD->PORT_CC1, CC_CMP_22 );
	bool cc2 = cc_above( &USBPD->PORT_CC2, CC_CMP_22 );
	uint8_t line = cc1 ? 1u : ( cc2 ? 2u : 0u ); // both: use CC1, as EVT PD_Detect
	if ( line == 0 || line != s_lastLine )
	{
		s_lastLine = line;
		s_sameCount = line ? 1u : 0u;
		return false;
	}
	if ( ++s_sameCount < ATTACH_DEBOUNCE )
		return false;

	volatile uint16_t *port = ( line == 2u ) ? &USBPD->PORT_CC2 : &USBPD->PORT_CC1;
	uint8_t rp = RP_DEFAULT;
	if ( cc_above( port, CC_CMP_66 ) )
		rp = cc_above( port, CC_CMP_123 ) ? RP_3A0 : RP_1A5;
	s_stats.ccLine = line;
	s_stats.rpClass = rp;

	// Receive comparator level 0.66 V, as in ch32fun USBPD_Init and EVT
	// PD_SINK_Init.
	cc_above( &USBPD->PORT_CC1, CC_CMP_66 );
	cc_above( &USBPD->PORT_CC2, CC_CMP_66 );
	if ( line == 2u )
		USBPD->CONFIG |= CC_SEL;
	else
		USBPD->CONFIG &= ~CC_SEL;

	USBPD->STATUS = IF_RX_ACT | IF_RX_RESET | BUF_ERR;
	rx_start();
	NVIC_EnableIRQ( USBPD_IRQn );
	s_attached = true;
	return true;
}

bool phy_rx_pop( pd_msg_t *m )
{
	if ( s_qTail == s_qHead )
		return false;
	__asm volatile( "" ::: "memory" );
	*m = s_q[s_qTail % RXQ_SLOTS];
	s_qTail = (uint8_t)( s_qTail + 1u );
	return true;
}

void phy_rx_flush( void )
{
	PD_IRQ_OFF();
	s_qTail = s_qHead;
	PD_IRQ_ON();
}

uint8_t phy_take_hard_resets( void )
{
	PD_IRQ_OFF();
	uint8_t n = s_hardResets;
	s_hardResets = 0;
	PD_IRQ_ON();
	return n;
}

// Put a header and nobj data objects into s_txBuf (little-endian, PD32
// section 6.2).
static void fill_tx( uint16_t hdr, uint8_t nobj, const uint32_t *obj )
{
	s_txBuf[0] = (uint8_t)hdr;
	s_txBuf[1] = (uint8_t)( hdr >> 8 );
	for ( uint8_t i = 0; i < nobj && i < PD_MAX_OBJ; i++ )
	{
		s_txBuf[2u + 4u * i] = (uint8_t)obj[i];
		s_txBuf[3u + 4u * i] = (uint8_t)( obj[i] >> 8 );
		s_txBuf[4u + 4u * i] = (uint8_t)( obj[i] >> 16 );
		s_txBuf[5u + 4u * i] = (uint8_t)( obj[i] >> 24 );
	}
}

int phy_tx( uint8_t type, uint8_t nobj, const uint32_t *obj, uint8_t rev )
{
	if ( !s_attached )
		return PHY_TX_FAIL;
	PD_IRQ_OFF();

	// A packet or a reset that came in just now has priority (PD32
	// Table 7.3). Let the interrupt handler take it.
	if ( USBPD->STATUS & ( IF_RX_ACT | IF_RX_RESET ) )
	{
		PD_IRQ_ON();
		return PHY_TX_DISCARDED;
	}

	if ( nobj == 0 && type == PD_CTRL_SOFT_RESET )
		prl_reset( &s_prl ); // PD32 7.7 and 9.1.2.2.1.3

	uint16_t hdr = pd_header( type, nobj, s_prl.txId, rev );
	uint16_t len = (uint16_t)( 2u + 4u * nobj );

	int result = PHY_TX_FAIL;
	bool hardReset = false;
	uint8_t tries = 1u + ( rev >= PD_REV_30 ? N_RETRY_REV30 : N_RETRY_REV20 );
	for ( uint8_t t = 0; t < tries && result == PHY_TX_FAIL && !hardReset; t++ )
	{
		// Each try sends the same MessageID (PD32 7.32.2). Fill the buffer
		// each time, because a GoodCRC reply also uses s_txBuf.
		fill_tx( hdr, nobj, obj );
		// On a transmit timeout, wait for the GoodCRC anyway: the packet can
		// be out even if IF_TX_END did not come.
		(void)tx_raw( len, UPD_SOP0 );

		// CRCReceiveTimer (PD32 7.31.1).
		uint32_t t0 = SysTick->CNTL;
		while ( (uint32_t)( SysTick->CNTL - t0 ) < T_RECEIVE_TICKS )
		{
			uint8_t st = USBPD->STATUS;
			if ( st & IF_RX_RESET )
			{
				rx_reset( st );
				if ( s_hardResets )
				{
					hardReset = true;
					result = PHY_TX_DISCARDED;
					break;
				}
			}
			if ( st & IF_RX_ACT )
			{
				uint8_t id = 0xFFu;
				int k = rx_packet( SysTick->CNTL, st, &id );
				if ( k == RXP_GOODCRC && id == s_prl.txId )
				{
					result = PHY_TX_OK;
					break;
				}
				if ( k == RXP_MSG )
				{
					// An incoming message discards the send (PD32 Table 7.3).
					result = PHY_TX_DISCARDED;
					break;
				}
			}
			if ( st & BUF_ERR )
			{
				USBPD->STATUS = BUF_ERR;
				s_stats.bufErrs++;
			}
		}
	}

	// MessageIDCounter: +1 after success, after the last retry and after a
	// discard (PD32 9.1.2.2.1.7, 9.1.2.2.1.9, PRL_Tx_Discard_Message). A Hard
	// Reset has already set it to 0 (rx_reset).
	if ( !hardReset )
		prl_tx_done( &s_prl );
	PD_IRQ_ON();
	return result;
}

void phy_tx_hard_reset( void )
{
	if ( !s_attached )
		return;
	PD_IRQ_OFF();
	// Hard Reset ordered set, no data (EVT PD_Main_Proc STA_TX_HRST:
	// PD_Phy_SendPack( 0x01, NULL, 0, UPD_HARD_RESET )).
	tx_raw( 0, UPD_HARD_RESET );
	prl_reset( &s_prl ); // PD32 9.1.2.4: reset the protocol layer
	s_qTail = s_qHead;
	PD_IRQ_ON();
}

bool phy_sink_tx_ok( void )
{
	if ( !s_attached )
		return false;
	PD_IRQ_OFF();
	bool ok = false;
	if ( ( USBPD->STATUS & ( IF_RX_ACT | IF_RX_RESET ) ) == 0 )
	{
		// SinkTxOK = Rp for 3.0 A, SinkTxNG = Rp for 1.5 A (PD32 section
		// 5.2.2, Table 5.1). vRd-3.0 is at least 1.369 V and vRd-1.5 at most 1.164 V
		// (TC25 Table 4-36), so the 1.23 V comparator level separates them.
		// The level is set back to 0.66 V for receive at once.
		volatile uint16_t *port = active_port();
		ok = cc_above( port, CC_CMP_123 );
		cc_above( port, CC_CMP_66 );
	}
	PD_IRQ_ON();
	return ok;
}

void phy_get_stats( phy_stats_t *s )
{
	PD_IRQ_OFF();
	*s = s_stats;
	PD_IRQ_ON();
}
