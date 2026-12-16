/* Shared KISS definitions for aprs_kiss.c and kiss.c. */
/* KISS (AX.25 TNC) codec for the UV-5R Mini APRS bridge.
 * No radio and no Bluetooth in here: the app and the host test both call it.
 *
 * A data frame on the air is the KISS payload plus the CRC-16/X.25 FCS, low byte
 * first, which is what RADIO_SendAfsk sends and what FSKRX_Poll has already
 * removed on receive. Commands use the low nibble; the port nibble is ignored.
 */
#ifndef APRS_KISS_KISS_H
#define APRS_KISS_KISS_H

#include <stdint.h>

#define KISS_FEND  0xC0u
#define KISS_FESC  0xDBu
#define KISS_TFEND 0xDCu
#define KISS_TFESC 0xDDu

#define KISS_DATA     0x00u
#define KISS_TXDELAY  0x01u
#define KISS_P        0x02u
#define KISS_SLOTTIME 0x03u
#define KISS_TXTAIL   0x04u
#define KISS_FULLDUP  0x05u
#define KISS_SETHW    0x06u
#define KISS_RETURN   0x0Fu

#define KISS_PAYLOAD_MAX 240u                              /* bytes before the FCS */
#define KISS_PAYLOAD_MIN 16u                               /* two addresses, control, PID */
#define KISS_AIR_MAX     (KISS_PAYLOAD_MAX + 2u)
#define KISS_AIR_SLOTS   2u
#define KISS_ENCODE_MAX  (KISS_PAYLOAD_MAX * 2u + 3u)

typedef struct {
	uint16_t txdelay_ms;
	uint8_t  persist;
	uint16_t slot_ms;
	uint16_t txtail_ms;                                /* remembered; the radio's tail is fixed */
	uint8_t  fullduplex;
	uint16_t accepted;
	uint16_t drops;
	uint16_t ignored;                                  /* SetHardware, Return, anything else */
	uint8_t  in, got, esc, over, bad;
	uint8_t  cmd, param;
	uint16_t n;
	uint8_t  buf[KISS_PAYLOAD_MAX];
	uint8_t  qh, qn;
	uint16_t qlen[KISS_AIR_SLOTS];
	uint8_t  q[KISS_AIR_SLOTS][KISS_AIR_MAX];
} Kiss;

void     kiss_init(Kiss *k);
void     kiss_parser_reset(Kiss *k);
uint16_t kiss_fcs(const uint8_t *p, unsigned n);
/* Bytes from the phone. Newly queued air frames (payload + FCS) are counted. */
unsigned kiss_write(Kiss *k, const uint8_t *p, unsigned n);
int      kiss_pending(const Kiss *k);
/* One queued air frame, including FCS. 0 if the queue is empty or max is short. */
unsigned kiss_take(Kiss *k, uint8_t *out, unsigned max);
/* One KISS data frame around an FCS-less AX.25 frame. 0 if it does not fit. */
unsigned kiss_encode(const uint8_t *frame, unsigned n, uint8_t *out, unsigned max);
/* Flags before the frame. 1 flag is 8 bits at 1200 bit/s, about 6.7 ms. */
unsigned kiss_preamble_flags(uint16_t txdelay_ms);
/* 1: key the transmitter. roll is 0..255. *next is the following CSMA check. */
int      kiss_csma(const Kiss *k, int carrier, uint32_t now, uint32_t start,
                   uint32_t *next, int roll);

#endif
