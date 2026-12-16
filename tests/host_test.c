/* Host checks for the KISS codec and the BLE KISS GATT server.
 * Nothing here talks to a radio. gcc -std=c11 -Wall -Wextra -Werror.
 */
#include "kiss.h"
#include "gatt_kiss.h"

#include <stdio.h>
#include <string.h>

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
		KISS_FEND, 0x01, 50, KISS_FEND,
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
	check(k.txdelay_ms == 500, "TX delay is 50 x 10 ms");
	check(k.persist == 63, "persistence");
	check(k.slot_ms == 100, "slot time is 10 x 10 ms");
	check(k.txtail_ms == 50, "TX tail is stored");
	check(k.fullduplex == 1, "full duplex on");
	check(k.ignored == 3, "SetHardware, Return and an unknown command are ignored");
	kiss_parser_reset(&k);
	check(k.txdelay_ms == 500 && k.fullduplex == 1, "a new link keeps the parameters");
}

static void test_drops(void)
{
	Kiss k;
	uint8_t shortf[14], bad[22], big[245], one[20];
	unsigned i;

	kiss_init(&k);
	shortf[0] = KISS_FEND;
	shortf[1] = KISS_DATA;
	for (i = 0; i < 10; i++)
		shortf[2 + i] = 1;
	shortf[12] = KISS_FEND;
	check(feed(&k, shortf, 13) == 0 && k.drops == 1 && !kiss_pending(&k), "shorter than 16 bytes is dropped");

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
	for (i = 0; i < 241; i++)
		big[2 + i] = 3;
	big[243] = KISS_FEND;
	check(feed(&k, big, 244) == 0 && k.drops == 3, "more than 240 bytes is dropped");

	one[0] = KISS_FEND;
	one[1] = KISS_DATA;
	for (i = 0; i < 16; i++)
		one[2 + i] = 4;
	one[18] = KISS_FEND;
	check(feed(&k, one, 19) == 1, "first frame queued");
	check(feed(&k, one, 19) == 1, "second frame queued");
	check(feed(&k, one, 19) == 0 && k.drops == 4 && kiss_pending(&k) == 2, "the queue holds two");
	kiss_parser_reset(&k);
	check(kiss_pending(&k) == 2, "resetting the parser keeps the queue");
}

static void test_preamble(void)
{
	check(kiss_preamble_flags(500) == 75, "500 ms is 75 flags");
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

	kiss_gatt_init(&g, "SA0RUN");
	check(g.name_len == 6 && memcmp(g.name, "SA0RUN", 6) == 0, "GAP name");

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

int main(void)
{
	test_fcs();
	test_roundtrip();
	test_commands();
	test_drops();
	test_preamble();
	test_csma();
	test_gatt();
	if (fails) {
		fprintf(stderr, "%d failed\n", fails);
		return 1;
	}
	printf("ok\n");
	return 0;
}
