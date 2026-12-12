// Analysis of received PD messages. See pd_capture.h.

#include <string.h>

#include "crc32.h"
#include "pd_capture.h"

static bool s_crcCheck;
static uint16_t s_validSop; // SOP messages with a correct length and CRC

static bool check_is_valid( uint8_t check )
{
	return check == MSG_CHECK_OK || check == MSG_CHECK_OK_SWAPPED || check == MSG_CHECK_NOT_CHECKED;
}

uint8_t cap_check_message( const uint8_t *data, uint16_t count, bool crcCheck )
{
	if ( count < 6 || count > PD_RX_KEEP )
		return MSG_CHECK_LEN_ERROR;
	uint16_t header = data[0] | ( data[1] << 8 );
	if ( count != 2u + 4u * PD_HDR_NDO( header ) + 4u )
		return MSG_CHECK_LEN_ERROR;
	if ( !crcCheck )
		return MSG_CHECK_NOT_CHECKED;

	// The PHY sends CRC32[7:0] first (RM p.254), so the CRC is little-endian
	// in the buffer. The reverse byte order is also checked, to find a byte
	// order problem without a new firmware (plan S5, verify 3).
	uint32_t crc = crc32( data, count - 4u );
	const uint8_t *r = data + count - 4u;
	uint32_t le = r[0] | ( r[1] << 8 ) | ( r[2] << 16 ) | ( (uint32_t)r[3] << 24 );
	uint32_t be = r[3] | ( r[2] << 8 ) | ( r[1] << 16 ) | ( (uint32_t)r[0] << 24 );
	if ( crc == le )
		return MSG_CHECK_OK;
	if ( crc == be )
		return MSG_CHECK_OK_SWAPPED;
	return MSG_CHECK_CRC_ERROR;
}

void cap_reset( log_capture_t *c, bool crcCheck )
{
	memset( c, 0, sizeof( *c ) );
	c->firstCapsUs = 0xFFFFFFFFu;
	c->attachUs = 0xFFFFFFFFu;
	s_crcCheck = crcCheck;
	s_validSop = 0;
}

bool cap_have_valid_caps( const log_capture_t *c )
{
	return c->pdoCount > 0 && check_is_valid( c->capsCheck );
}

static void store_caps( log_capture_t *c, const pd_rx_t *m, uint16_t header, uint8_t check )
{
	uint8_t n = PD_HDR_NDO( header );
	c->capsHeader = header;
	c->capsCheck = check;
	c->pdoCount = n;
	memset( c->pdo, 0, sizeof( c->pdo ) );
	for ( uint8_t i = 0; i < n; i++ )
	{
		const uint8_t *p = m->data + 2 + 4 * i;
		c->pdo[i] = p[0] | ( p[1] << 8 ) | ( p[2] << 16 ) | ( (uint32_t)p[3] << 24 );
	}
	memcpy( c->capsCrcRaw, m->data + m->count - 4, 4 );
}

static bool caps_same( const log_capture_t *c, const pd_rx_t *m, uint16_t header )
{
	// The MessageID is not part of the content.
	if ( ( c->capsHeader & ~PD_HDR_MSGID_MASK ) != ( header & ~PD_HDR_MSGID_MASK ) )
		return false;
	for ( uint8_t i = 0; i < c->pdoCount; i++ )
	{
		const uint8_t *p = m->data + 2 + 4 * i;
		uint32_t w = p[0] | ( p[1] << 8 ) | ( p[2] << 16 ) | ( (uint32_t)p[3] << 24 );
		if ( w != c->pdo[i] )
			return false;
	}
	return true;
}

void cap_add_message( log_capture_t *c, const pd_rx_t *m )
{
	if ( m->aux == PD_AUX_SOP1 || m->aux == PD_AUX_SOP2 )
	{
		c->sopPrimePackets++;
		return;
	}
	if ( m->aux != PD_AUX_SOP )
	{
		c->otherPackets++;
		return;
	}

	c->sopPackets++;
	uint16_t header = ( m->count >= 2 ) ? ( m->data[0] | ( m->data[1] << 8 ) ) : 0;
	uint8_t check = cap_check_message( m->data, m->count, s_crcCheck );

	if ( c->msgCount < CAP_MSG_RECORDS )
	{
		cap_msg_t *r = &c->msg[c->msgCount++];
		r->header = header;
		r->byteCount = m->count > 255 ? 255 : (uint8_t)m->count;
		r->check = check;
		r->timeUs = m->timeUs;
	}

	if ( check == MSG_CHECK_LEN_ERROR )
	{
		c->lenErrors++;
		return;
	}
	if ( check == MSG_CHECK_CRC_ERROR )
		c->crcErrors++;

	bool valid = check_is_valid( check );
	bool isCaps = !PD_HDR_EXT( header ) && PD_HDR_NDO( header ) > 0 &&
		PD_HDR_TYPE( header ) == PD_DATA_SOURCE_CAPS;

	if ( valid )
		s_validSop++;

	if ( isCaps )
	{
		if ( valid )
		{
			c->capsCopies++;
			if ( !cap_have_valid_caps( c ) )
			{
				// First valid copy. It replaces a copy with a CRC error.
				store_caps( c, m, header, check );
				c->flags &= ~CAP_FLAG_CAPS_CRC_BAD;
				c->firstCapsUs = m->timeUs;
			}
			else if ( !caps_same( c, m, header ) )
			{
				c->flags |= CAP_FLAG_CAPS_DIFFER;
			}
		}
		else if ( c->pdoCount == 0 )
		{
			// Correct length, CRC error, and nothing stored yet. Keep it, so
			// that the dump can show it (marked as not valid).
			store_caps( c, m, header, check );
			c->flags |= CAP_FLAG_CAPS_CRC_BAD;
		}
	}
	else if ( valid && !c->nonCapsValid )
	{
		c->nonCapsHeader = header;
		c->nonCapsValid = 1;
	}
}

void cap_finish( log_capture_t *c, bool attached )
{
	if ( !s_crcCheck )
		c->flags |= CAP_FLAG_CRC_NOT_CHECKED;
	if ( c->hardResets )
		c->flags |= CAP_FLAG_HARD_RESET_SEEN;
	// Revision 00b (1.0) is read as 2.0 (PD R3.2 Table 6.2). Neither can
	// carry an APDO (F1.5).
	if ( c->pdoCount > 0 && PD_HDR_REV( c->capsHeader ) < 2 )
		c->flags |= CAP_FLAG_REV2_HEADER;

	if ( !attached )
		c->status = CAP_STATUS_NO_RP;
	else if ( c->sopPackets == 0 )
		c->status = CAP_STATUS_NO_PD;
	else if ( cap_have_valid_caps( c ) )
		c->status = CAP_STATUS_CAPTURE_OK;
	else if ( s_validSop > 0 )
		c->status = CAP_STATUS_PD_NO_CAPS;
	else
		c->status = CAP_STATUS_BAD_ONLY;
}
