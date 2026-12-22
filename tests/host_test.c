/* Host checks for the KISS codec and the BLE KISS GATT server.
 * Nothing here talks to a radio. gcc -std=c11 -Wall -Wextra -Werror.
 */
#include "kiss.h"
#include "gatt_kiss.h"
#include "fcache.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int fails;

static void check(int cond, const char *msg)
{
	if (!cond) {
		fprintf(stderr, "FAIL %s\n", msg);
		fails++;
	}
}

static void check_mem(const uint8_t *got, const uint8_t *want, unsigned n, const char *msg)
{
	unsigned i;

	if (!memcmp(got, want, n))
		return;
	fprintf(stderr, "FAIL %s\n  got ", msg);
	for (i = 0; i < n; i++)
		fprintf(stderr, "%02X", got[i]);
	fprintf(stderr, "\n want ");
	for (i = 0; i < n; i++)
		fprintf(stderr, "%02X", want[i]);
	fprintf(stderr, "\n");
	fails++;
}

static unsigned feed(Kiss *k, const uint8_t *p, unsigned n)
{
	return kiss_write(k, p, n);
}

static void test_fcs(void)
{
	static const uint8_t s[] = "123456789";

	check(kiss_fcs(s, 9) == 0x906E, "CRC-16/X.25 of 123456789 is 0x906E");
}

static void test_roundtrip(void)
{
	Kiss k;
	uint8_t frame[16], enc[64], out[32];
	unsigned n, m, i;
	uint16_t f;
	uint8_t split;

	for (i = 0; i < 16; i++)
		frame[i] = (uint8_t)(0x20 + i);
	frame[3] = KISS_FEND;
	frame[4] = KISS_FESC;
	n = kiss_encode(frame, 16, enc, sizeof enc);
	check(n > 16, "escaped frame is longer");
	check(enc[0] == KISS_FEND && enc[1] == KISS_DATA && enc[n - 1] == KISS_FEND, "FEND data FEND");
	check(memchr(enc + 2, KISS_FEND, n - 3) == 0, "a FEND inside the frame is escaped");
	kiss_init(&k);
	split = (uint8_t)(n / 2u);
	check(feed(&k, enc, split) == 0, "a split write does not finish the frame");
	check(feed(&k, enc + split, n - split) == 1, "the rest queues one frame");
	m = kiss_take(&k, out, sizeof out);
	check(m == 18, "air frame is payload plus two FCS bytes");
	check(memcmp(out, frame, 16) == 0, "payload comes back");
	f = kiss_fcs(frame, 16);
	check(out[16] == (uint8_t)f && out[17] == (uint8_t)(f >> 8), "FCS is low byte first");
	enc[1] = 0x20;
	kiss_init(&k);
	check(feed(&k, enc, n) == 1, "port nibble is ignored, it is still data");
}

static void test_commands(void)
{
	Kiss k;
	uint8_t cmd[] = {
		KISS_FEND, 0x01, 30, KISS_FEND,
		KISS_FEND, 0x22, 63, KISS_FEND,
		KISS_FEND, 0x03, 10, KISS_FEND,
		KISS_FEND, 0x04, 5, KISS_FEND,
		KISS_FEND, 0x05, 1, KISS_FEND,
		KISS_FEND, 0x06, 0x11, KISS_FEND,
		KISS_FEND, 0x0F, KISS_FEND,
		KISS_FEND, 0x07, 0, KISS_FEND
	};

	kiss_init(&k);
	check(feed(&k, cmd, sizeof cmd) == 0, "commands do not queue air frames");
	check(k.txdelay_ms == 300, "TX delay default is 30 x 10 ms");
	check(k.txdelay_ms == 300, "TX delay is 30 x 10 ms");
	check(k.persist == 63, "persistence");
	check(k.slot_ms == 100, "slot time is 10 x 10 ms");
	check(k.txtail_ms == 50, "TX tail is stored");
	check(k.fullduplex == 1, "full duplex on");
	check(k.ignored == 3, "SetHardware, Return and an unknown command are ignored");
	kiss_parser_reset(&k);
	check(k.txdelay_ms == 300 && k.fullduplex == 1, "a new link keeps the parameters");
}

static void test_drops(void)
{
	Kiss k;
	uint8_t shortf[18], bad[22], big[KISS_PAYLOAD_MAX + 5u], maxf[KISS_PAYLOAD_MAX + 4u], su[18], out[KISS_AIR_MAX];
	unsigned i, n;
	uint16_t fcs;

	kiss_init(&k);
	shortf[0] = KISS_FEND;
	shortf[1] = KISS_DATA;
	for (i = 0; i < 14; i++)
		shortf[2 + i] = 1;
	shortf[16] = KISS_FEND;
	check(feed(&k, shortf, 17) == 0 && k.drops == 1 && !kiss_pending(&k), "shorter than 15 bytes is dropped");

	bad[0] = KISS_FEND;
	bad[1] = KISS_DATA;
	bad[2] = KISS_FESC;
	bad[3] = 0x00;
	for (i = 0; i < 15; i++)
		bad[4 + i] = 2;
	bad[19] = KISS_FEND;
	check(feed(&k, bad, 20) == 0 && k.drops == 2, "a bad escape is dropped");

	big[0] = KISS_FEND;
	big[1] = KISS_DATA;
	for (i = 0; i < KISS_PAYLOAD_MAX + 1u; i++)
		big[2 + i] = 3;
	big[KISS_PAYLOAD_MAX + 3u] = KISS_FEND;
	check(feed(&k, big, KISS_PAYLOAD_MAX + 4u) == 0 && k.drops == 3, "more than 330 bytes is dropped");

	/* 15-byte AX.25 S/U control frame (e.g. SABM/UA/RR/DISC without digipeaters or PID) */
	su[0] = KISS_FEND;
	su[1] = KISS_DATA;
	for (i = 0; i < 14; i++)
		su[2 + i] = (uint8_t)('A' << 1);
	su[15] |= 1u;
	su[16] = 0x2Fu; /* SABM */
	su[17] = KISS_FEND;
	check(feed(&k, su, 18) == 1 && kiss_pending(&k) == 1, "15-byte AX.25 S/U control frame accepted");
	n = kiss_take(&k, out, sizeof out);
	fcs = kiss_fcs(su + 2, 15);
	check(n == 17 && out[15] == (uint8_t)fcs && out[16] == (uint8_t)(fcs >> 8), "15-byte frame gets valid FCS");

	/* Full 330-byte AX.25 v2.2 frame (also verifies no buffer overflow into qh/qn when appending FCS) */
	maxf[0] = KISS_FEND;
	maxf[1] = KISS_DATA;
	for (i = 0; i < KISS_PAYLOAD_MAX; i++)
		maxf[2 + i] = (uint8_t)(0x20u + (i % 64u));
	maxf[KISS_PAYLOAD_MAX + 2u] = KISS_FEND;
	check(feed(&k, maxf, KISS_PAYLOAD_MAX + 3u) == 1 && kiss_pending(&k) == 1, "330-byte max AX.25 frame accepted");
	n = kiss_take(&k, out, sizeof out);
	fcs = kiss_fcs(maxf + 2, KISS_PAYLOAD_MAX);
	check(n == KISS_AIR_MAX && !memcmp(out, maxf + 2, KISS_PAYLOAD_MAX) &&
	      out[KISS_PAYLOAD_MAX] == (uint8_t)fcs && out[KISS_PAYLOAD_MAX + 1u] == (uint8_t)(fcs >> 8),
	      "330-byte frame comes back intact with valid FCS");

	/* Back-to-back FENDs and KISS Return (0xFF) are handled cleanly */
	{
		static const uint8_t edge[] = { KISS_FEND, KISS_FEND, 0xFF, KISS_FEND, KISS_FEND };
		unsigned ign = k.ignored;
		check(feed(&k, edge, sizeof edge) == 0 && k.ignored == ign + 1 && !kiss_pending(&k),
		      "back-to-back FEND and 0xFF Return ignored cleanly");
	}

	/* Burst fills KISS_AIR_SLOTS (4 frames); 5th frame is dropped */
	for (i = 0; i < KISS_AIR_SLOTS; i++) {
		su[16] = (uint8_t)(0x20u + i);
		check(feed(&k, su, 18) == 1, "burst frame queued");
	}
	check(feed(&k, su, 18) == 0 && k.drops == 4 && kiss_pending(&k) == KISS_AIR_SLOTS, "the queue holds four");
	kiss_parser_reset(&k);
	check(kiss_pending(&k) == KISS_AIR_SLOTS, "resetting the parser keeps the queue");
	for (i = 0; i < KISS_AIR_SLOTS; i++) {
		n = kiss_take(&k, out, sizeof out);
		check(n == 17 && out[14] == (uint8_t)(0x20u + i), "burst frames drain in FIFO order");
	}
	check(kiss_pending(&k) == 0, "queue is empty after draining");
}

static void test_preamble(void)
{
	check(kiss_preamble_flags(500) == 75, "500 ms is 75 flags");
	check(kiss_preamble_flags(300) == 45, "300 ms (TXDELAY 30) is 45 flags");
	check(kiss_preamble_flags(2550) == 150, "TXDELAY 255 stops at 150 flags");
	check(kiss_preamble_flags(0) == 8, "no delay still sends 8 flags");
	check(kiss_preamble_flags(5000) == 150, "a long delay stops at 150 flags");
}

static void test_csma(void)
{
	Kiss k;
	uint32_t next;

	kiss_init(&k);
	k.fullduplex = 1;
	next = 0;
	check(kiss_csma(&k, 1, 1000, 1000, &next, 255) == 1, "full duplex sends on a busy channel");

	k.fullduplex = 0;
	k.slot_ms = 100;
	k.persist = 63;
	next = 5000;
	check(kiss_csma(&k, 0, 4000, 4000, &next, 0) == 0 && next == 5000, "a future slot waits");

	next = 1000;
	check(kiss_csma(&k, 1, 1000, 1000, &next, 0) == 0 && next == 1100, "a carrier waits one slot");

	k.slot_ms = 0;
	next = 1000;
	check(kiss_csma(&k, 1, 1000, 1000, &next, 0) == 0 && next == 1010, "a slot of 0 is 10 ms");

	k.slot_ms = 100;
	next = 1000;
	check(kiss_csma(&k, 0, 1000, 1000, &next, 200) == 0 && next == 1100, "a high roll waits");
	next = 1000;
	check(kiss_csma(&k, 0, 1000, 1000, &next, 10) == 1, "a low roll sends");

	k.persist = 0;
	next = 0;
	check(kiss_csma(&k, 0, 10000, 0, &next, 255) == 1, "a clear channel sends after 10 s");

	k.persist = 255;
	next = 0;
	check(kiss_csma(&k, 0, 0, 0, &next, 255) == 1, "persistence 255 always sends");
}

static void on_kiss(void *user, const uint8_t *p, unsigned n)
{
	kiss_write(user, p, n);
}

static void test_gatt(void)
{
	KissGatt g;
	Kiss k;
	uint8_t rsp[32], req[40], frame[16], enc[48], note[23], note2[23];
	unsigned i, n, n2;
	static const uint8_t gap[] = { 0x11, 6, 1, 0, 3, 0, 0x00, 0x18 };
	uint8_t svc[22];
	uint8_t txd[23], rxd[23];

	kiss_gatt_init(&g, "N0CALL");
	check(g.name_len == 6 && memcmp(g.name, "N0CALL", 6) == 0, "GAP name");

	req[0] = 0x02;
	req[1] = 0x00;
	req[2] = 0x01;
	check(kiss_gatt_att(&g, req, 3, rsp, sizeof rsp, 0, 0) == 3, "MTU response length");
	check(rsp[0] == 0x03 && rsp[1] == 23 && rsp[2] == 0, "MTU stays 23");

	req[0] = 0x10;
	req[1] = 1;
	req[2] = 0;
	req[3] = 0xFF;
	req[4] = 0xFF;
	req[5] = 0x00;
	req[6] = 0x28;
	check(kiss_gatt_att(&g, req, 7, rsp, sizeof rsp, 0, 0) == 8, "GAP group length");
	check_mem(rsp, gap, 8, "GAP service 0x1800 handles 1-3");

	req[1] = 4;
	n = (unsigned)kiss_gatt_att(&g, req, 7, rsp, sizeof rsp, 0, 0);
	svc[0] = 0x11;
	svc[1] = 20;
	svc[2] = 4;
	svc[3] = 0;
	svc[4] = 9;
	svc[5] = 0;
	memcpy(svc + 6, KISS_UUID_SVC, 16);
	check(n == 22, "KISS group length");
	check_mem(rsp, svc, 22, "KISS service UUID handles 4-9");

	req[0] = 0x08;
	req[1] = 5;
	req[5] = 0x03;
	req[6] = 0x28;
	txd[0] = 0x09;
	txd[1] = 21;
	txd[2] = 5;
	txd[3] = 0;
	txd[4] = 0x0C;
	txd[5] = 6;
	txd[6] = 0;
	memcpy(txd + 7, KISS_UUID_TX, 16);
	check(kiss_gatt_att(&g, req, 7, rsp, sizeof rsp, 0, 0) == 23, "TX declaration length");
	check_mem(rsp, txd, 23, "TX write characteristic");

	req[1] = 7;
	rxd[0] = 0x09;
	rxd[1] = 21;
	rxd[2] = 7;
	rxd[3] = 0;
	rxd[4] = 0x12;
	rxd[5] = 8;
	rxd[6] = 0;
	memcpy(rxd + 7, KISS_UUID_RX, 16);
	check(kiss_gatt_att(&g, req, 7, rsp, sizeof rsp, 0, 0) == 23, "RX declaration length");
	check_mem(rsp, rxd, 23, "RX notify characteristic");

	req[0] = 0x06;
	req[1] = 1;
	req[2] = 0;
	req[3] = 0xFF;
	req[4] = 0xFF;
	req[5] = 0x00;
	req[6] = 0x28;
	memcpy(req + 7, KISS_UUID_SVC, 16);
	check(kiss_gatt_att(&g, req, 23, rsp, sizeof rsp, 0, 0) == 5, "find by type value length");
	check(rsp[0] == 0x07 && rsp[1] == 4 && rsp[2] == 0 && rsp[3] == 9 && rsp[4] == 0,
	      "find by type value is the KISS service");

	req[0] = 0x12;
	req[1] = 9;
	req[2] = 0;
	req[3] = 1;
	req[4] = 0;
	check(kiss_gatt_att(&g, req, 5, rsp, sizeof rsp, 0, 0) == 1 && rsp[0] == 0x13 && g.cccd == 1,
	      "writing the CCCD turns notifications on");

	kiss_init(&k);
	for (i = 0; i < 16; i++)
		frame[i] = (uint8_t)i;
	n = kiss_encode(frame, 16, enc, sizeof enc);
	req[0] = 0x52;
	req[1] = 6;
	req[2] = 0;
	memcpy(req + 3, enc, n / 2u);
	check(kiss_gatt_att(&g, req, 3 + n / 2u, rsp, sizeof rsp, on_kiss, &k) == 0, "write command has no response");
	memcpy(req + 3, enc + n / 2u, n - n / 2u);
	check(kiss_gatt_att(&g, req, 3 + n - n / 2u, rsp, sizeof rsp, on_kiss, &k) == 0, "second write command");
	check(kiss_pending(&k) == 1, "the phone's KISS frame is queued for the radio");

	for (i = 0; i < 40; i++)
		req[i] = (uint8_t)(0xA0 + i);
	n = kiss_gatt_notify(req, 40, note, sizeof note);
	n2 = kiss_gatt_notify(req + 20, 20, note2, sizeof note2);
	check(n == 23 && n2 == 23, "40 KISS bytes are two notifications");
	check(note[0] == 0x1B && note[1] == 8 && note[2] == 0, "notify RX handle 8");
	check(memcmp(note + 3, req, 20) == 0 && memcmp(note2 + 3, req + 20, 20) == 0,
	      "the two notifications concatenate to the KISS stream");

	n = kiss_adv(rsp);
	check(n == 31, "advertising is 31 bytes");
	check(rsp[0] == 2 && rsp[1] == 0x01 && rsp[2] == 0x06, "flags");
	check(memcmp(rsp + 5, KISS_UUID_SVC, 16) == 0, "the service UUID is in the advert");
	check(memcmp(rsp + 23, "UV5RKISS", 8) == 0, "the advert name is UV5RKISS");
}

static void mkframe(uint8_t *f, unsigned n, uint8_t seed)
{
	unsigned i;

	for (i = 0; i < n; i++)
		f[i] = (uint8_t)(seed + i);
}

static void test_fcache(void)
{
	static FCache c;
	uint8_t f[FCACHE_FRAME_MAX], out[FCACHE_FRAME_MAX];
	uint32_t t = 0;
	unsigned n, i, stored = 0;

	fcache_init(&c);
	check(fcache_peek(&c, out, sizeof out, &t) == 0, "cache: empty peek");
	mkframe(f, 60, 1);
	check(fcache_put(&c, f, 60, 1000) == 1, "cache: first frame stored");
	check(fcache_put(&c, f, 60, 5000) == 0 && c.dupes == 1, "cache: exact duplicate within 30 s dropped");
	check(fcache_put(&c, f, 60, 40000) == 1 && c.count == 2, "cache: same frame after 30 s kept");
	n = fcache_peek(&c, out, sizeof out, &t);
	check(n == 60 && t == 1000 && !memcmp(out, f, 60), "cache: oldest first, with its heard time");
	fcache_pop(&c);
	n = fcache_peek(&c, out, sizeof out, &t);
	check(n == 60 && t == 40000, "cache: second record");
	fcache_pop(&c);
	check(c.count == 0 && c.used == 0, "cache: empty after pops");
	mkframe(f, FCACHE_FRAME_MAX, 9);
	check(fcache_put(&c, f, FCACHE_FRAME_MAX, 2) == 1 && fcache_peek(&c, out, sizeof out, &t) == FCACHE_FRAME_MAX &&
	      !memcmp(out, f, FCACHE_FRAME_MAX), "cache: max-size frame (330 B) stored and retrieved");
	fcache_pop(&c);
	check(fcache_put(&c, f, 0, 1) == 0 && fcache_put(&c, f, FCACHE_FRAME_MAX + 1u, 1) == 0, "cache: empty and oversized frames refused");

	/* fill past capacity: the oldest go, the newest stay, and records wrap around the ring */
	fcache_init(&c);
	for (i = 0; i < 100; i++) {
		mkframe(f, 70, (uint8_t)i);
		stored += (unsigned)fcache_put(&c, f, 70, i * 100000u);
	}
	check(stored == 100, "cache: 100 distinct frames accepted");
	check(c.count == FCACHE_BYTES / 76u, "cache: holds as many 70-byte frames as fit");
	check(c.dropped == 100u - c.count, "cache: oldest dropped for room");
	check(c.used <= FCACHE_BYTES, "cache: never over capacity");
	{
		unsigned first = 100u - c.count, k = first;

		while (c.count) {
			n = fcache_peek(&c, out, sizeof out, &t);
			mkframe(f, 70, (uint8_t)k);
			if (n != 70 || t != k * 100000u || memcmp(out, f, 70)) {
				check(0, "cache: wrapped records come back intact and in order");
				break;
			}
			fcache_pop(&c);
			k++;
		}
		check(k == 100, "cache: all remaining records read back");
	}
	/* mixed sizes wrap correctly */
	fcache_init(&c);
	for (i = 0; i < 300; i++) {
		unsigned len = 16u + (i * 37u) % 220u;

		mkframe(f, len, (uint8_t)(i * 7u));
		fcache_put(&c, f, len, i * 40000u);
		check(c.used <= FCACHE_BYTES, "cache: mixed sizes stay within capacity");
	}
	n = 0;
	while (c.count) {
		unsigned len;

		i = 0;
		len = fcache_peek(&c, out, sizeof out, &t);
		i = t / 40000u;
		mkframe(f, 16u + (i * 37u) % 220u, (uint8_t)(i * 7u));
		if (len != 16u + (i * 37u) % 220u || memcmp(out, f, len))
			n++;
		fcache_pop(&c);
	}
	check(n == 0, "cache: mixed-size records intact after wrap");
}

static void test_age(void)
{
	Kiss k;
	uint8_t out[32];
	static const uint8_t ask[] = { KISS_FEND, 0x06, 'A', 'G', 'E', KISS_FEND };
	static const uint8_t other[] = { KISS_FEND, 0x06, 'A', 'G', 'X', KISS_FEND };
	static const uint8_t want[] = { KISS_FEND, 0x06, 'A', 'G', 'E', 0x01, 0x2C, KISS_FEND };
	static const uint8_t want_esc[] = { KISS_FEND, 0x06, 'A', 'G', 'E', KISS_FESC, KISS_TFEND, KISS_FESC, KISS_TFESC, KISS_FEND };
	static const uint8_t want_cap[] = { KISS_FEND, 0x06, 'A', 'G', 'E', 0xFF, 0xFF, KISS_FEND };
	unsigned n;

	kiss_init(&k);
	feed(&k, other, sizeof other);
	check(k.age == 0 && k.ignored == 1, "AGE: another SetHardware payload is ignored");
	feed(&k, ask, sizeof ask);
	check(k.age == 1, "AGE: SetHardware AGE turns AGE frames on");
	n = kiss_encode_age(300, out, sizeof out);
	check(n == sizeof want, "AGE: frame length");
	check_mem(out, want, sizeof want, "AGE: 300 s");
	n = kiss_encode_age(0xC0DBu, out, sizeof out);
	check(n == sizeof want_esc, "AGE: escaped length");
	check_mem(out, want_esc, sizeof want_esc, "AGE: C0 and DB in the age are escaped");
	n = kiss_encode_age(100000u, out, sizeof out);
	check_mem(out, want_cap, sizeof want_cap, "AGE: capped at 65535 s");
	check(kiss_encode_age(1, out, 4) == 0, "AGE: short buffer refused");
	{
		static const uint8_t end[] = { KISS_FEND, 0x06, 'E', 'N', 'D', KISS_FEND };

		n = kiss_encode_end(out, sizeof out);
		check(n == sizeof end, "END: frame length");
		check_mem(out, end, sizeof end, "END: frame bytes");
	}
	kiss_init(&k);
	feed(&k, ask, 3);
	feed(&k, ask + 3, 3);
	check(k.age == 1, "AGE: request split across two writes");
}

static void test_tel(void)
{
	Kiss k;
	uint8_t out[40];
	static const uint8_t ask[] = { KISS_FEND, 0x06, 'T', 'E', 'L', KISS_FEND };
	static const uint8_t want[] = { KISS_FEND, 0x06, 'T', 'E', 'L', 0x1D, 0xB0, 87, 0x00, 0x8C, 0x01, 0x04, 0x00, 0x2A, KISS_FEND };
	unsigned n;

	kiss_init(&k);
	check(k.tel == 0 && k.tel_ask == 0, "TEL: off until asked");
	feed(&k, ask, sizeof ask);
	check(k.tel == 1 && k.tel_ask == 1 && k.age == 0 && k.ignored == 0, "TEL: SetHardware TEL turns TEL frames on");
	/* 7600 mV, 87 %, RSSI raw 140 (-90 dBm) now, 260 (-30 dBm) at the last frame, 42 s ago */
	n = kiss_encode_tel(7600, 87, 140, 260, 42, out, sizeof out);
	check(n == sizeof want, "TEL: frame length");
	check_mem(out, want, sizeof want, "TEL: frame bytes");
	n = kiss_encode_tel(0xC0DB, 100, 0, 0, 100000u, out, sizeof out);
	check(n == 3u + KISS_TEL_LEN + 2u && out[5] == KISS_FESC && out[6] == KISS_TFEND && out[7] == KISS_FESC
	      && out[8] == KISS_TFESC && out[n - 3] == 0xFF && out[n - 2] == 0xFF, "TEL: escaped, age capped");
	check(kiss_encode_tel(1, 1, 1, 1, 1, out, 8) == 0, "TEL: short buffer refused");
}

/* ---- APRS station, position and distance (1.93) ---- */
#include "aprspos.h"
#include <math.h>

/* AX.25 UI frame: dst, src with SSID, optional digi, control 03, PID F0, info. */
static unsigned apos_frame(uint8_t *f, const char *dst, const char *src, int digi, const uint8_t *info, unsigned ilen)
{
	unsigned n = 0, i;
	char call[7];
	int ssid;
	const char *dash;

	for (int a = 0; a < (digi ? 3 : 2); a++) {
		const char *c = a == 0 ? dst : a == 1 ? src : "WIDE1-1";
		dash = strchr(c, '-');
		memset(call, ' ', 6);
		for (i = 0; i < 6 && c[i] && c[i] != '-'; i++)
			call[i] = c[i];
		ssid = dash ? atoi(dash + 1) : 0;
		for (i = 0; i < 6; i++)
			f[n++] = (uint8_t)(call[i] << 1);
		f[n++] = (uint8_t)(0x60 | ssid << 1 | (a == (digi ? 2 : 1) ? 1 : 0));
	}
	f[n++] = 0x03;
	f[n++] = 0xF0;
	memcpy(f + n, info, ilen);
	return n + ilen;
}

static void check_pos(const char *dst, const char *src, int digi, const char *info, double lat, double lon, const char *msg)
{
	uint8_t f[200];
	unsigned n = apos_frame(f, dst, src, digi, (const uint8_t *)info, (unsigned)strlen(info));
	int32_t la = 0, lo = 0;

	if (!aprspos_position(f, n, &la, &lo)) {
		fprintf(stderr, "FAIL %s: no position\n", msg);
		fails++;
		return;
	}
	if (fabs(la / 6000.0 - lat) > 0.0005 || fabs(lo / 6000.0 - lon) > 0.0005) {
		fprintf(stderr, "FAIL %s: got %.5f %.5f want %.5f %.5f\n", msg, la / 6000.0, lo / 6000.0, lat, lon);
		fails++;
	}
}

static void test_aprspos(void)
{
	uint8_t f[200];
	char out[22];
	unsigned n;
	int32_t la, lo;

	/* source callsign */
	n = apos_frame(f, "APAT16", "N0CALL-7", 1, (const uint8_t *)">status", 7);
	check(aprspos_source(f, n, out) == 8 && !strcmp(out, "N0CALL-7"), "source N0CALL-7");
	n = apos_frame(f, "APAT16", "W1TEST", 0, (const uint8_t *)">status", 7);
	check(aprspos_source(f, n, out) == 6 && !strcmp(out, "W1TEST"), "source W1TEST no SSID");
	n = apos_frame(f, "APAT16", "N0CALL-12", 0, (const uint8_t *)">status", 7);
	check(aprspos_source(f, n, out) && !strcmp(out, "N0CALL-12"), "source SSID 12");
	check(!aprspos_source(f, 10, out), "source: short frame rejected");

	/* uncompressed */
	check_pos("APAT16", "N0CALL-7", 1, "!4903.50N/07201.75W-", 49 + 3.50 / 60, -(72 + 1.75 / 60), "uncompressed !");
	check_pos("APAT16", "N0CALL-7", 0, "=5920.06N/01804.03E>", 59 + 20.06 / 60, 18 + 4.03 / 60, "uncompressed = Stockholm");
	check_pos("APAT16", "N0CALL-7", 0, "/092345z4903.50S/07201.75E-", -(49 + 3.50 / 60), 72 + 1.75 / 60, "uncompressed / timestamp, S E");
	check_pos("APAT16", "N0CALL-7", 0, "@092345z4903.50N/07201.75W-", 49 + 3.50 / 60, -(72 + 1.75 / 60), "uncompressed @ timestamp");
	check_pos("APAT16", "N0CALL-7", 0, "!4903.5 N/07201.7 W-", 49 + 3.5 / 60, -(72 + 1.7 / 60), "uncompressed ambiguity spaces");
	n = apos_frame(f, "APAT16", "N0CALL-7", 0, (const uint8_t *)">no position", 12);
	check(!aprspos_position(f, n, &la, &lo), "status report has no position");
	n = apos_frame(f, "APAT16", "N0CALL-7", 0, (const uint8_t *)"!49xx.50N/07201.75W-", 20);
	check(!aprspos_position(f, n, &la, &lo), "bad digits rejected");

	/* compressed: the APRS 1.0.1 example, /5L!!<*e7> sT, 49 03.50 N, 072 01.75 W */
	check_pos("APAT16", "N0CALL-7", 0, "!/5L!!<*e7> sT", 49 + 30.0 / 60, -(72 + 45.0 / 60), "compressed");
	check_pos("APAT16", "N0CALL-7", 0, "=/5L!!<*e7> sT", 49 + 30.0 / 60, -(72 + 45.0 / 60), "compressed =");
	n = apos_frame(f, "APAT16", "N0CALL-7", 0, (const uint8_t *)"!/5L!\x01<*e7>", 12);
	check(!aprspos_position(f, n, &la, &lo), "compressed out-of-range base 91 rejected");

	/* Mic-E: the APRS 1.0.1 chapter 10 example, S32UVT and INFO: 33 25.64 N, 112 07.74 W */
	{
		static const uint8_t info[] = { 0x60, '(', '_', 'f', 'n', '"', 'O', 'j', '/', ']', 'c' };
		n = apos_frame(f, "S32UVT", "N0CALL-7", 1, info, sizeof info);
		check(aprspos_position(f, n, &la, &lo), "Mic-E parses");
		if (fabs(la / 6000.0 - (33 + 25.64 / 60)) > 0.0005 || fabs(lo / 6000.0 + (112 + 7.74 / 60)) > 0.0005) {
			fprintf(stderr, "FAIL Mic-E: got %.5f %.5f\n", la / 6000.0, lo / 6000.0);
			fails++;
		}
		/* the same, sent with the 0x1C Mic-E data type */
		f[n - sizeof info] = 0x1C;
		check(aprspos_position(f, n, &la, &lo) && fabs(lo / 6000.0 + (112 + 7.74 / 60)) < 0.0005, "Mic-E 0x1C parses");
	}

	/* distance */
	{
		int32_t a_lat = (int32_t)(59.5 * 6000), a_lon = (int32_t)(18.0 * 6000);
		uint32_t d;
		char t[12];

		check(aprspos_distance_m(a_lat, a_lon, a_lat, a_lon) == 0, "distance to itself 0");
		d = aprspos_distance_m(a_lat, a_lon, a_lat + 6000, a_lon);      /* 1 degree north = 111.12 km */
		check(d > 111000 && d < 111250, "1 degree latitude about 111.1 km");
		d = aprspos_distance_m(0, 0, 0, 6000);                          /* 1 degree east at equator */
		check(d > 111000 && d < 111250, "1 degree longitude at equator about 111.1 km");
		d = aprspos_distance_m(a_lat, a_lon, a_lat, a_lon + 6000);      /* 1 degree east at 59.5 N: * cos 59.5 */
		check(d > 56300 && d < 56600, "1 degree longitude at 59.5 N about 56.4 km");
		d = aprspos_distance_m(a_lat, a_lon, a_lat + 600, a_lon + 600); /* 6' north, 6' east */
		{
			double y = 6 * 1852.0, x = 6 * 1852.0 * cos(59.55 * 3.141592653589793 / 180);
			double e = sqrt(x * x + y * y);
			check(fabs(d - e) < e * 0.003 + 2, "diagonal within 0.3 % of equirectangular");
		}
		d = aprspos_distance_m(0, 179 * 6000 + 3000, 0, -(179 * 6000 + 3000));  /* across the date line: 1 degree */
		check(d > 111000 && d < 111250, "date line wrap");
		d = aprspos_distance_m(a_lat, a_lon, a_lat + 24, a_lon);        /* 0.24' = 444.5 m */
		check(d > 440 && d < 449, "short distance in metres");

		aprspos_format_distance(450, 0, t);
		check(!strcmp(t, "450M"), "format 450M");
		aprspos_format_distance(0, 0, t);
		check(!strcmp(t, "0M"), "format 0M");
		aprspos_format_distance(999, 0, t);
		check(!strcmp(t, "999M"), "format 999M");
		aprspos_format_distance(22100, 0, t);
		check(!strcmp(t, "22.1KM"), "format 22.1KM");
		aprspos_format_distance(22149, 0, t);
		check(!strcmp(t, "22.1KM"), "format rounds down");
		aprspos_format_distance(22150, 0, t);
		check(!strcmp(t, "22.2KM"), "format rounds up");
		aprspos_format_distance(1000, 0, t);
		check(!strcmp(t, "1.0KM"), "format 1.0KM");
	}

	/* line 5 */
	{
		int32_t own_lat = (int32_t)((59 + 20.06 / 60) * 6000), own_lon = (int32_t)((18 + 4.03 / 60) * 6000);

		n = apos_frame(f, "APAT16", "N0CALL-7", 1, (const uint8_t *)"!5920.06N/01804.03E>", 20);
		aprspos_line(f, n, 1, own_lat, own_lon, 0, out);
		check(!strncmp(out, "N0CALL-7 ", 9) && strstr(out, "M") && !strstr(out, "KM"), "line: same position a few metres");
		n = apos_frame(f, "APAT16", "N0CALL-7", 1, (const uint8_t *)"!5932.00N/01804.03E>", 20);
		aprspos_line(f, n, 1, own_lat, own_lon, 0, out);
		check(!strcmp(out, "N0CALL-7 22.1KM N"), "line: N0CALL-7 22.1KM N");
		aprspos_line(f, n, 0, own_lat, own_lon, 0, out);
		check(!strcmp(out, "N0CALL-7"), "line: own position unknown, callsign only");
		n = apos_frame(f, "APAT16", "N0CALL-7", 1, (const uint8_t *)">status only", 12);
		aprspos_line(f, n, 1, own_lat, own_lon, 0, out);
		check(!strcmp(out, "N0CALL-7"), "line: no position, callsign only");
	}

	/* units (1.94): imperial FT/MI and nautical FT/NM */
	{
		char t[12];

		aprspos_format_distance(0, APRSPOS_MI, t);
		check(!strcmp(t, "0FT"), "imperial 0FT");
		aprspos_format_distance(137, APRSPOS_MI, t);
		check(!strcmp(t, "449FT"), "imperial 137 m = 449FT");
		aprspos_format_distance(160, APRSPOS_MI, t);
		check(!strcmp(t, "525FT"), "imperial 160 m = 525FT");
		aprspos_format_distance(161, APRSPOS_MI, t);
		check(!strcmp(t, "0.1MI"), "imperial 161 m = 528 ft = 0.1MI");
		aprspos_format_distance(1609, APRSPOS_MI, t);
		check(!strcmp(t, "1.0MI"), "imperial 1609 m = 1.0MI");
		aprspos_format_distance(22050, APRSPOS_MI, t);
		check(!strcmp(t, "13.7MI"), "imperial 22050 m = 13.7MI");
		aprspos_format_distance(22130, APRSPOS_MI, t);
		check(!strcmp(t, "13.8MI"), "imperial rounds up to 13.8MI");
		aprspos_format_distance(160934, APRSPOS_MI, t);
		check(!strcmp(t, "100.0MI"), "imperial 100.0MI");

		aprspos_format_distance(137, APRSPOS_NM, t);
		check(!strcmp(t, "449FT"), "nautical 137 m = 449FT");
		aprspos_format_distance(185, APRSPOS_NM, t);
		check(!strcmp(t, "607FT"), "nautical 185 m = 607FT, under 0.1 NM");
		aprspos_format_distance(186, APRSPOS_NM, t);
		check(!strcmp(t, "0.1NM"), "nautical 186 m = 0.1NM");
		aprspos_format_distance(1852, APRSPOS_NM, t);
		check(!strcmp(t, "1.0NM"), "nautical 1852 m = 1.0NM");
		aprspos_format_distance(22039, APRSPOS_NM, t);
		check(!strcmp(t, "11.9NM"), "nautical 22039 m = 11.9NM");
		aprspos_format_distance(22132, APRSPOS_NM, t);
		check(!strcmp(t, "12.0NM"), "nautical 22132 m rounds up to 12.0NM");
		aprspos_format_distance(450, 7, t);
		check(!strcmp(t, "450M"), "unknown units treated as metric");
	}

	/* line 5 in each unit */
	{
		int32_t own_lat = (int32_t)((59 + 20.06 / 60) * 6000), own_lon = (int32_t)((18 + 4.03 / 60) * 6000);
		uint8_t f[200];
		char out[22];
		unsigned n = apos_frame(f, "APAT16", "N0CALL-7", 1, (const uint8_t *)"!5932.00N/01804.03E>", 20);

		aprspos_line(f, n, 1, own_lat, own_lon, APRSPOS_KM, out);
		check(!strcmp(out, "N0CALL-7 22.1KM N"), "line km");
		aprspos_line(f, n, 1, own_lat, own_lon, APRSPOS_MI, out);
		check(!strcmp(out, "N0CALL-7 13.7MI N"), "line mi");
		aprspos_line(f, n, 1, own_lat, own_lon, APRSPOS_NM, out);
		check(!strcmp(out, "N0CALL-7 11.9NM N"), "line NM");
	}
}


static void test_v197(void)
{
	/* All 8 compass directions at Stockholm latitude (59.5 N, 18.0 E):
	 * cos(59.5 deg) ~= 0.5075, so 2 degrees of longitude ~= 1 degree of latitude in distance. */
	{
		int32_t lat = (int32_t)(59.5 * 6000), lon = (int32_t)(18.0 * 6000);
		int32_t dlat = 600, dlon = 1182; /* ~11.1 km N/S and ~11.1 km E/W */

		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat + dlat, lon)), "N"), "bearing N");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat + dlat, lon + dlon)), "NE"), "bearing NE");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat, lon + dlon)), "E"), "bearing E");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat - dlat, lon + dlon)), "SE"), "bearing SE");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat - dlat, lon)), "S"), "bearing S");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat - dlat, lon - dlon)), "SW"), "bearing SW");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat, lon - dlon)), "W"), "bearing W");
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(lat, lon, lat + dlat, lon - dlon)), "NW"), "bearing NW");
		/* Date-line wrap: 179.5 E -> 179.5 W is East */
		check(!strcmp(aprspos_bearing_str(aprspos_bearing(0, 179 * 6000 + 3000, 0, -(179 * 6000 + 3000))), "E"), "bearing date-line E");
	}

	/* APRS message parsing & callsign matching */
	{
		uint8_t f[200];
		char from[10], to[10], text[48], msgno[8];
		unsigned n;

		n = apos_frame(f, "APZUV5", "K1TEST-4", 1, (const uint8_t *)":N0CALL-9 :Hello from Stockholm{123", 35);
		check(aprspos_msg_parse(f, n, from, to, text, sizeof text, msgno, sizeof msgno) == 1, "msg parse returns 1");
		check(!strcmp(from, "K1TEST-4"), "msg from K1TEST-4");
		check(!strcmp(to, "N0CALL-9"), "msg to N0CALL-9");
		check(!strcmp(text, "Hello from Stockholm"), "msg text");
		check(!strcmp(msgno, "123"), "msg msgno 123");

		/* Message without {msgno */
		n = apos_frame(f, "APZUV5", "K1TEST-4", 0, (const uint8_t *)":N0CALL   :No ack needed", 24);
		check(aprspos_msg_parse(f, n, from, to, text, sizeof text, msgno, sizeof msgno) == 1, "msg without msgno returns 1");
		check(!strcmp(to, "N0CALL"), "msg trimmed addressee N0CALL");
		check(!strcmp(text, "No ack needed"), "msg text without msgno");
		check(msgno[0] == 0, "msg empty msgno");

		/* ack / rej ignored as user messages (return 2) */
		n = apos_frame(f, "APZUV5", "K1TEST-4", 0, (const uint8_t *)":N0CALL-9 :ack123", 17);
		check(aprspos_msg_parse(f, n, from, to, text, sizeof text, msgno, sizeof msgno) == 2, "ack returns 2");
		n = apos_frame(f, "APZUV5", "K1TEST-4", 0, (const uint8_t *)":N0CALL-9 :rej45", 16);
		check(aprspos_msg_parse(f, n, from, to, text, sizeof text, msgno, sizeof msgno) == 2, "rej returns 2");

		/* Position frame is not a message */
		n = apos_frame(f, "APAT16", "N0CALL-7", 0, (const uint8_t *)"!5920.06N/01804.03E>", 20);
		check(aprspos_msg_parse(f, n, from, to, text, sizeof text, msgno, sizeof msgno) == 0, "pos frame not msg");

		/* Callsign matching */
		check(aprspos_call_match("N0CALL-9", "N0CALL-9") == 1, "call match exact");
		check(aprspos_call_match("n0call-9", "N0CALL-9") == 1, "call match case-insensitive");
		check(aprspos_call_match("N0CALL", "N0CALL-9") == 1, "call match base to SSID");
		check(aprspos_call_match("N0CALL-7", "N0CALL-9") == 0, "call mismatch SSID");
		check(aprspos_call_match("K1TEST", "N0CALL-9") == 0, "call mismatch different");
	}

	/* ACK info + AX.25 UI frame building */
	{
		uint8_t info[32], f[128];
		char from[10], to[10], text[48], msgno[8];
		unsigned ilen = aprspos_build_ack_info("K1TEST-4", "123", info, sizeof info);
		unsigned flen;
		uint16_t fcs;

		check(ilen == 17 && !memcmp(info, ":K1TEST-4 :ack123", 17), "ack info payload");
		flen = aprspos_build_ui(f, sizeof f, "APZUV5", "N0CALL-9", "WIDE1-1,WIDE2-1", info, ilen);
		check(flen > 32, "ack UI frame built");
		fcs = kiss_fcs(f, flen - 2u);
		check(f[flen - 2u] == (uint8_t)fcs && f[flen - 1u] == (uint8_t)(fcs >> 8), "ack UI FCS valid");
		check(aprspos_msg_parse(f, flen - 2u, from, to, text, sizeof text, msgno, sizeof msgno) == 2, "ack UI parses as ack");
	}

	/* Quick-reply AX.25 UI frame building & round-trip */
	{
		uint8_t info[32], f[128];
		char from[10], to[10], text[48], msgno[8];
		unsigned ilen = aprspos_build_msg_info("K1TEST-4", "ON MY WAY", info, sizeof info);
		unsigned flen;
		uint16_t fcs;

		check(ilen == 20 && !memcmp(info, ":K1TEST-4 :ON MY WAY", 20), "quick-reply info payload");
		flen = aprspos_build_ui(f, sizeof f, "APZUV5", "N0CALL-9", "WIDE1-1,WIDE2-1", info, ilen);
		check(flen > 32, "quick-reply UI frame built");
		fcs = kiss_fcs(f, flen - 2u);
		check(f[flen - 2u] == (uint8_t)fcs && f[flen - 1u] == (uint8_t)(fcs >> 8), "quick-reply UI FCS valid");
		check(aprspos_msg_parse(f, flen - 2u, from, to, text, sizeof text, msgno, sizeof msgno) == 1, "quick-reply round-trip");
		check(!strcmp(from, "N0CALL-9") && !strcmp(to, "K1TEST-4") && !strcmp(text, "ON MY WAY") && !msgno[0], "quick-reply fields");
	}
}

static void test_csma_198(void)
{
	Kiss k;
	uint32_t next;
	uint8_t frame[20];
	unsigned i, sent, roll;

	kiss_init(&k);
	/* KISS parameter commands: TXDELAY 30, persistence 100, slot time 25, TXTAIL, full duplex 0 */
	{
		static const uint8_t cmd[] = {
			KISS_FEND, 0x01, 30, KISS_FEND,
			KISS_FEND, 0x02, 100, KISS_FEND,
			KISS_FEND, 0x03, 25, KISS_FEND,
			KISS_FEND, 0x04, 7, KISS_FEND,
			KISS_FEND, 0x05, 0, KISS_FEND
		};
		kiss_write(&k, cmd, sizeof cmd);
		check(k.txdelay_ms == 300 && k.persist == 100 && k.slot_ms == 250, "commands 1, 2, 3 set delay, persistence, slot");
		check(k.txtail_ms == 70 && k.fullduplex == 0, "TXTAIL stored, full duplex 0 keeps half duplex");
	}
	k.fullduplex = 0;
	k.slot_ms = 100;
	k.persist = 255;

	/* busy: never sends, and the slot timer restarts while the channel is busy */
	next = 1000;
	check(kiss_csma(&k, 1, 1050, 1000, &next, 0) == 0 && next == 1150, "busy restarts the slot timer");
	check(kiss_csma(&k, 1, 1200, 1000, &next, 0) == 0 && next == 1300, "still busy, still waiting");
	/* idle but the slot after the busy period has not passed */
	check(kiss_csma(&k, 0, 1250, 1000, &next, 0) == 0, "idle before the slot ends waits");
	check(kiss_csma(&k, 0, 1300, 1000, &next, 0) == 1, "idle after the slot sends with persistence 255");

	/* persistence gating: P(send) = (p + 1) / 256, one roll per idle slot */
	k.persist = 63;
	next = 0;
	check(kiss_csma(&k, 0, 0, 0, &next, 63) == 1, "roll 63 <= 63 sends");
	next = 0;
	check(kiss_csma(&k, 0, 0, 0, &next, 64) == 0 && next == 100, "roll 64 > 63 waits one slot");
	check(kiss_csma(&k, 0, 50, 0, &next, 0) == 0, "no second roll inside the slot");
	k.persist = 0;
	next = 0;
	check(kiss_csma(&k, 0, 0, 0, &next, 0) == 1, "persistence 0 sends only on roll 0");
	next = 0;
	check(kiss_csma(&k, 0, 0, 0, &next, 1) == 0, "persistence 0 waits on roll 1");
	next = 0;
	check(kiss_csma(&k, 0, 10000, 0, &next, 255) == 1, "persistence 0 still sends after 10 s clear");
	next = 0;
	check(kiss_csma(&k, 1, 20000, 0, &next, 0) == 0, "a busy channel never sends, even after 10 s");

	/* statistical check of the idle gating over all 256 rolls */
	for (sent = 0, roll = 0; roll < 256u; roll++) {
		k.persist = 63;
		next = 0;
		sent += (unsigned)kiss_csma(&k, 0, 0, 0, &next, (int)roll);
	}
	check(sent == 64, "persistence 63 sends on 64 of 256 rolls");

	/* self-built frames share the KISS TX queue */
	kiss_init(&k);
	for (i = 0; i < sizeof frame; i++)
		frame[i] = (uint8_t)i;
	for (i = 0; i < KISS_AIR_SLOTS; i++)
		check(kiss_queue(&k, frame, sizeof frame) == 1 && kiss_pending(&k) == (int)(i + 1u), "kiss_queue adds a frame");
	check(kiss_queue(&k, frame, sizeof frame) == 0 && k.drops == 1, "kiss_queue refuses a fifth frame");
	{
		uint8_t out[32];
		unsigned n = kiss_take(&k, out, sizeof out);

		check(n == sizeof frame && !memcmp(out, frame, sizeof frame), "queued frame comes back unchanged, first in first out");
	}
}

int main(void)
{
	test_aprspos();
	test_v197();
	test_csma_198();
	test_fcs();
	test_roundtrip();
	test_commands();
	test_drops();
	test_preamble();
	test_csma();
	test_gatt();
	test_fcache();
	test_age();
	test_tel();
	if (fails) {
		fprintf(stderr, "%d failed\n", fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
