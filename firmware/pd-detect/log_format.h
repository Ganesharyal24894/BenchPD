// Flash log entry layout (decisions D22, D24).
//
// One entry fills one 256-byte flash page. Each entry starts with the same
// 16-byte header. The CRC-32 covers the full page, with the crc field set to
// 0 during the calculation. A page with no valid magic and CRC is free.

#ifndef LOG_FORMAT_H
#define LOG_FORMAT_H

#include <stdint.h>

#define LOG_PAGE_SIZE      256u
#define LOG_MAGIC          0x314C4450u // bytes "PDL1" in flash order
#define LOG_LAYOUT_VERSION 1u

#define LOG_KIND_BOOT    1u
#define LOG_KIND_CAPTURE 2u

typedef struct
{
	uint32_t magic;
	uint8_t version;
	uint8_t kind;
	uint16_t reserved;
	uint32_t seq; // attach counter, starts at 1 after an erase
	uint32_t crc;
} log_header_t;

// Boot entry (kind 1).
typedef struct
{
	log_header_t hdr;
	uint32_t resetFlags; // RCC_RSTSCKR at boot (F7)
	char fwVersion[16];
	char buildDate[24];
} log_boot_t;

// Capture status codes (D22).
#define CAP_STATUS_NONE       0u // no capture yet (RAM only)
#define CAP_STATUS_CAPTURE_OK 1u
#define CAP_STATUS_NO_RP      2u // no attach seen
#define CAP_STATUS_NO_PD      3u // Rp seen, no SOP packet
#define CAP_STATUS_PD_NO_CAPS 4u // SOP packets, no valid Source_Capabilities
#define CAP_STATUS_BAD_ONLY   5u // only length or CRC errors

// Capture flags (D22). CAP_FLAG_CAPS_CRC_BAD is an addition: the stored
// Source_Capabilities has the correct length but a CRC error, because no copy
// with a correct CRC arrived. The dump then shows these PDOs as not checked.
#define CAP_FLAG_REV2_HEADER     0x0001u
#define CAP_FLAG_CAPS_DIFFER     0x0002u
#define CAP_FLAG_HARD_RESET_SEEN 0x0004u
#define CAP_FLAG_CRC_NOT_CHECKED 0x0008u
#define CAP_FLAG_NO_BOOT_ENTRY   0x0010u
#define CAP_FLAG_CAPS_CRC_BAD    0x0020u

// CC line codes.
#define CAP_CC_NONE 0u
#define CAP_CC1     1u
#define CAP_CC2     2u
#define CAP_CC_BOTH 3u // Rp on both lines; the firmware used CC1

// Rp classes (D9).
#define RP_NONE    0u // below 0.22 V
#define RP_DEFAULT 1u // 0.22-0.66 V
#define RP_1A5     2u // 0.66-1.23 V
#define RP_3A0     3u // above 1.23 V

// Result of the check of one received message.
#define MSG_CHECK_NOT_CHECKED 0u // build with CRC_CHECK=0
#define MSG_CHECK_OK          1u // length and CRC correct
#define MSG_CHECK_LEN_ERROR   2u
#define MSG_CHECK_CRC_ERROR   3u
#define MSG_CHECK_OK_SWAPPED  4u // CRC correct only with the 4 CRC bytes in reverse order

#define CAP_MSG_RECORDS 8u
#define CAP_MAX_PDOS    7u

typedef struct
{
	uint16_t header;   // raw message header (0 if fewer than 2 bytes)
	uint8_t byteCount; // BMC_BYTE_CNT, 255 if larger
	uint8_t check;     // MSG_CHECK_*
	uint32_t timeUs;   // time from boot
} cap_msg_t;

// Capture entry (kind 2).
typedef struct
{
	log_header_t hdr;
	uint8_t status;
	uint8_t ccLine;
	uint16_t flags;
	uint16_t rpCount[4];   // samples per Rp class (D9)
	uint32_t firstCapsUs;  // time from boot to the first valid Source_Capabilities, 0xFFFFFFFF if none
	uint32_t endUs;        // time from boot to the capture end
	uint32_t attachUs;     // time from boot to the attach, 0xFFFFFFFF if none
	// Message counts.
	uint16_t sopPackets;
	uint16_t capsCopies;   // valid Source_Capabilities copies
	uint16_t lenErrors;
	uint16_t crcErrors;
	uint16_t hardResets;
	uint16_t cableResets;
	uint16_t sopPrimePackets; // SOP' and SOP''
	uint16_t bufErrors;
	uint16_t overruns;     // RAM ring full, message lost
	uint16_t otherPackets; // receive end with BMC_AUX = 00
	// First Source_Capabilities.
	uint16_t capsHeader;
	uint8_t capsCheck;     // MSG_CHECK_*
	uint8_t pdoCount;      // 0 if no Source_Capabilities is stored
	uint8_t capsCrcRaw[4]; // the 4 CRC bytes as received
	uint32_t pdo[CAP_MAX_PDOS];
	// First 8 received SOP messages.
	uint8_t msgCount;
	uint8_t nonCapsValid;  // 1 if nonCapsHeader is set
	uint16_t nonCapsHeader; // first valid SOP message that is not Source_Capabilities
	cap_msg_t msg[CAP_MSG_RECORDS];
} log_capture_t;

typedef union
{
	log_header_t hdr;
	log_boot_t boot;
	log_capture_t cap;
	uint8_t bytes[LOG_PAGE_SIZE];
	uint32_t words[LOG_PAGE_SIZE / 4];
} log_page_t;

_Static_assert( sizeof( log_header_t ) == 16, "log header size" );
_Static_assert( sizeof( log_boot_t ) <= LOG_PAGE_SIZE, "boot entry size" );
_Static_assert( sizeof( log_capture_t ) <= LOG_PAGE_SIZE, "capture entry size" );
_Static_assert( sizeof( log_page_t ) == LOG_PAGE_SIZE, "page size" );

#endif
