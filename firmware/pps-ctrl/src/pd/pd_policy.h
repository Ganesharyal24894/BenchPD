// USB PD sink policy engine with PPS (PD32 section 9.2.4, Figure 9.18).
//
// The main loop calls pe_step(). The policy engine sends through pd_phy.h
// and prints through out.h, always after a send, never before one.

#ifndef PD_POLICY_H
#define PD_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#include "pd/pd_msg.h"
#include "pd/pps_limits.h"

// Times. Each value is inside the range of PD32 Table 7.9.
#define T_SINK_WAIT_CAP_MS    620u  // tTypeCSinkWaitCap 310-620 ms
#define T_SENDER_RESPONSE_MS  40u   // tSenderResponse 27-50 ms
#define T_PS_TRANSITION_MS    550u  // tPSTransition (SPR) 450-550 ms
#define T_SINK_REQUEST_MS     200u  // tSinkRequest at least 100 ms
#define T_PPS_KEEPALIVE_MS    5000u // requirements.md; tPPSRequest at most 10 s
// If Rp stays at SinkTxNG, a PPS keep-alive waits up to this time after the
// last PS_RDY, then goes out anyway, so that the source does not reach
// tPPSTimeout (12-15 s). See impl-notes.md.
#define T_PPS_FORCE_MS        9000u
#define N_HARD_RESET_COUNT    2u    // nHardResetCount (PD32 Table 7.11)

// Policy engine states (names follow PD32 9.2.4).
#define PE_DISCONNECTED     0 // no attach yet
#define PE_WAIT_CAPS        1 // PE_SNK_Wait_for_Capabilities
#define PE_WAIT_ACCEPT      2 // PE_SNK_Select_Capability
#define PE_WAIT_PS_RDY      3 // PE_SNK_Transition_Sink
#define PE_READY            4 // PE_SNK_Ready
#define PE_WAIT_SR_ACCEPT   5 // PE_SNK_Send_Soft_Reset (PD32 9.2.5.2)
#define PE_WAIT_SRC_CAP     6 // PE_SNK_Get_Source_Cap (PD32 9.2.4.12)
#define PE_WAIT_PPS_ST      7 // PE_SNK_Get_PPS_Status (PD32 9.2.11.3.1)

// Result of the last Get_Source_Cap (scan).
#define SCR_NONE    0 // no scan yet
#define SCR_WAIT    1 // Get_Source_Cap due or sent
#define SCR_CAPS    2 // Source_Capabilities received
#define SCR_TIMEOUT 3 // no answer in tSenderResponse
#define SCR_NOT_SUP 4 // Not_Supported or Reject received

// Result of the last Get_PPS_Status (control panel D54).
#define PST_NONE    0 // no check, or the check was dropped or reset
#define PST_WAIT    1 // Get_PPS_Status due or sent
#define PST_DATA    2 // PPS_Status received and decoded (ppsSt)
#define PST_TIMEOUT 3 // no answer in tSenderResponse
#define PST_NOT_SUP 4 // Not_Supported, Reject or a PPS_Status that does not decode

#define CT_NONE  0
#define CT_FIXED 1
#define CT_PPS   2

typedef struct
{
	uint8_t kind; // CT_*
	uint8_t pos;  // object position 1..7
	uint16_t mv;  // fixed: PDO voltage; PPS: output voltage
	uint16_t ma;  // operating current (PPS: the current limit)
	uint32_t rdo;
} pd_contract_t;

// Why a Request was sent.
#define REQ_CAPS      0 // answer to Source_Capabilities
#define REQ_USER      1 // "set" or "5v" command
#define REQ_KEEPALIVE 2 // PPS keep-alive

typedef struct
{
	uint32_t capsRx;
	uint32_t requests;
	uint32_t keepAlive;
	uint32_t accept;
	uint32_t reject;
	uint32_t wait;
	uint32_t psRdy;
	uint32_t hardResetRx;
	uint32_t hardResetTx;
	uint32_t softResetRx;
	uint32_t softResetTx;
	uint32_t txFail;
	uint32_t notSupported;
	uint32_t sinkCapTx;
	uint32_t sinkTxNg;      // sink AMS delayed by Rp = SinkTxNG
	uint32_t sinkTxForced;  // keep-alive sent with Rp = SinkTxNG (T_PPS_FORCE_MS)
	uint32_t protocolErr;
	uint32_t ppsStTx;      // Get_PPS_Status sent
	uint32_t ppsStRx;      // PPS_Status received in the wait state
	uint32_t ppsStTimeout; // no answer in tSenderResponse
	uint32_t ppsStNotSup;  // Not_Supported or Reject to Get_PPS_Status
	uint32_t ppsStLate;    // PPS_Status in PE_READY (Soft_Reset)
} pe_counts_t;

typedef struct
{
	uint8_t state;
	uint8_t rev; // PD_REV_20 or PD_REV_30 (after Source_Capabilities)
	uint16_t capsHeader;
	uint8_t npdo; // 0: no Source_Capabilities since the last reset
	uint32_t pdo[PD_MAX_OBJ];

	pd_contract_t active;  // explicit contract now in place
	pd_contract_t pending; // contract in the Request that was sent last
	pd_contract_t target;  // what the user wants (fixed 5 V, a scan row, or a PPS point)
	bool targetPending;    // target differs from active: send a Request
	uint8_t pinPos;        // scan row: object position to keep (0: choose an APDO)
	uint8_t reqReason;     // REQ_* of the pending Request

	uint32_t stateMs;      // time of the state entry
	uint32_t readyMs;      // time of the last entry to PE_READY
	uint32_t notBeforeMs;  // no Request before this time (after Wait)
	bool ngActive;         // Rp = SinkTxNG seen, AMS delayed
	uint32_t ngCheckMs;    // time of the last Rp check
	bool capsReqDue;       // Request for Source_Capabilities not sent yet
	pd_contract_t capsReq; // that Request
	bool softResetTried;   // SinkWaitCap path: Soft_Reset already sent
	uint8_t hardResetCount; // HardResetCounter (PD32 9.2.4.8)
	bool gaveUp;           // SinkWaitCap path ended (source not responsive)
	bool srcCapDue;        // Get_Source_Cap not sent yet
	uint8_t srcCapResult;  // SCR_* of the last scan
	bool firstPsRdyDone;   // first PS_RDY of this boot seen (reduced caps check)
	pps_user_t user;       // user limits (control panel D36), a copy
	bool ppsStDue;         // Get_PPS_Status not sent yet
	uint8_t ppsStResult;   // PST_* of the last check
	pd_pps_status_t ppsSt; // data of the last PST_DATA
	uint32_t ppsStMs;      // time of that data
	uint32_t ppsStRdo;     // active.rdo at that time
	uint32_t ppsStToMs;    // time of the last PPS_Status timeout
	bool ppsStHave;        // a PST_DATA in this boot (ppsSt holds it)
	bool ppsStClSeen;      // a PPS_Status of this boot had OMF = 1 (D55)

	pe_counts_t c;
} pe_t;

void pe_init( pe_t *pe );

// One step: Hard Reset signals, received messages, timers, user requests.
void pe_step( pe_t *pe, uint32_t nowMs );

// User request results.
#define PE_REQ_OK      0
#define PE_REQ_BUSY    1 // negotiation in progress
#define PE_REQ_NO_CAPS 2 // no Source_Capabilities yet
#define PE_REQ_REV20   3 // PPS needs Revision 3.0
#define PE_REQ_SAME    4 // already the active contract
#define PE_REQ_BAD_PDO 5 // PDO 1 is not a fixed 5 V PDO
#define PE_REQ_REFUSED 6 // set point outside the limits (see sel)
#define PE_REQ_NOT_PPS 7 // no PPS contract

// Ask for a PPS set point. mv and ma must be rounded to 20 mV and 50 mA.
// No Request goes out if the result is not PE_REQ_OK. Outside the user
// limits: PE_REQ_REFUSED with SEL_LIMIT. Equal to the active PPS
// contract: PE_REQ_SAME (the target is the active contract again).
int pe_request_pps( pe_t *pe, uint16_t mv, uint16_t ma, pd_sel_t *sel );

// The checks of pe_request_pps() with no state change and no BUSY result:
// PE_REQ_NO_CAPS, PE_REQ_REV20, PE_REQ_REFUSED (see sel) or PE_REQ_OK
// (sel->pos set). The preset n/a rule uses it (control panel D53).
int pe_check_pps( const pe_t *pe, uint16_t mv, uint16_t ma, pd_sel_t *sel );

// Ask for the fixed 5 V PDO 1.
int pe_request_5v( pe_t *pe );

// Ask for one Source PDO from the scan list. index is 0 .. npdo-1.
// A fixed PDO uses its voltage and its current. A PPS APDO uses its
// minimum voltage and its current. With the user limits on, a voltage
// below min V or above max V, or a current above max I, returns
// PE_REQ_REFUSED and SEL_LIMIT and sends nothing. The active contract
// returns PE_REQ_SAME. *mv and *ma receive the row voltage and current.
int pe_request_row( pe_t *pe, uint8_t index, uint16_t *mv, uint16_t *ma, pd_sel_t *sel );

// User limits (control panel D36): store a copy, then move a PPS target
// that is outside the effective range to the inside (or to fixed 5 V when
// nothing is left). The new target goes out as any other target.
void pe_set_user_limits( pe_t *pe, const pps_user_t *u );

// True when a flash erase or program step does not risk the PD timing
// (control panel D42): Ready with nothing due, 100 ms after the last
// PS_RDY, and 500 ms or more before a PPS keep-alive; or no PD source
// (no capabilities since boot and 2 s or more with none).
bool pe_flash_ok( const pe_t *pe, uint32_t now );

// Ask for Source_Capabilities (Get_Source_Cap). The answer goes through the
// same path as new capabilities: the present target is requested again.
// Sets srcCapResult to SCR_WAIT. Return PE_REQ_OK, PE_REQ_BUSY or
// PE_REQ_NO_CAPS.
int pe_request_src_caps( pe_t *pe );

// Ask for the PPS status of the source (Get_PPS_Status, control panel
// D54). The check has the lowest priority in PE_READY (after a Request, a
// keep-alive and a scan), never goes at SinkTxNG and ends in PE_READY with
// ppsStResult set; readyMs does not restart. Return PE_REQ_NO_CAPS,
// PE_REQ_BUSY (not Ready, or a Request, scan or check is due),
// PE_REQ_REV20, PE_REQ_NOT_PPS or PE_REQ_OK (ppsStResult = PST_WAIT).
int pe_request_pps_status( pe_t *pe );

const char *pe_state_name( uint8_t state );

#endif
