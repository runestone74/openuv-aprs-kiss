// APRS KISS: KISS over Bluetooth LE, both ways. Heard packets go to the phone, and the phone can transmit.
/* Comments for SA0RUN, added for the app builder. They do not change the code.
 *
 * What the app does:
 * Heard AX.25 frames are sent to the phone as KISS over Bluetooth Low Energy.
 * KISS from the phone is transmitted by the radio, after the radio's own transmit checks.
 * The system firmware is not replaced. The app is installed like any other OpenUV app.
 *
 * Using it on the radio:
 * MENU -> APPS -> APRS KISS.
 * Set MODULATION to APRS KISS, otherwise the built-in APRS app takes the modem.
 * 2 tunes 144.800 MHz. 3 tunes 144.390 MHz.
 * UP / DOWN steps through the official APRS frequencies (1.96).
 * * switches receive tones between 1200/1800 and 1200/2400.
 * 0 clears the counters. 5 drops the link and starts advertising again.
 * Branch static-addr: 8 cycles the advertising address the system is asked for (gBtRaw.addr):
 * PUBLIC (2, the default), STATIC (1, static random) or PRIVATE (0, the old rotating one).
 * Only a system with the static-app-address change uses it; older systems always use PRIVATE.
 * EXIT leaves the app running if MODULATION is APRS KISS.
 *
 * The phone:
 * The radio shows up as UV5RKISS. The service is the same BLE KISS that aprs.fi uses.
 * NA7Q's APRSdroid can read BLE KISS. ATAK's UV-PRO plugin wants classic
 * Bluetooth serial, so ATAK is reached through APRSdroid and the APRS Import plugin.
 * A connected phone can key the transmitter when the radio's checks allow it.
 * Not tried on a radio.
 */
/* APRS KISS: a UV-5R Mini app that is a KISS TNC over Bluetooth LE.
 *
 * Radio to phone: a frame FSKRX_Poll accepts (FCS already removed) is wrapped as one KISS data
 * frame and notified on the RX characteristic. The phone concatenates notifications.
 * Phone to radio: a KISS data frame written to the TX characteristic is sent with RADIO_SendAfsk
 * after RADIO_TxRefusal and RADIO_StartTx, so the radio's own TX lock still applies. The FCS is
 * added here. The phone supplies the AX.25 header; this app does not insert a call sign.
 *
 * The service is the one aprs.fi documents (hessu/aprs-specs BLE-KISS-API):
 *   00000001-ba2a-46c9-ae49-01b0961f68bb  service
 *   00000002-ba2a-46c9-ae49-01b0961f68bb  TX, phone writes
 *   00000003-ba2a-46c9-ae49-01b0961f68bb  RX, phone subscribes
 * ATT MTU stays 23. The name in the advertising packet is UV5RKISS.
 *
 * KISS commands that stick: data, TX delay, persistence, slot time, full duplex.
 * TX tail is stored and shown. The firmware always ends a frame with 3 flags, and that call is
 * not something an app can change. SetHardware and Return are counted and ignored.
 *
 * A phone that connects can key the transmitter whenever the tuned channel passes the TX lock.
 * Pairing is rejected so aprs.fi can connect without the radio's passkey.
 *
 * Store and forward (1.1): while no client is subscribed, heard frames go into a 2 KB RAM ring
 * (fcache.c), oldest dropped when full, exact duplicates within 30 s dropped. When a client
 * subscribes they are notified oldest first. A client that writes KISS SetHardware "AGE" gets an
 * AGE frame (SetHardware, "AGE" + seconds) before each cached frame, so it can date them; other
 * clients just receive the frames. An AGE client also gets one SetHardware "END" frame once the
 * cache is empty, so a client with a short time budget (a watch background task) can disconnect. The ring lives in Work, on the FM heap, and is lost when the
 * mode ends or the radio is switched off.
 *
 * Telemetry (1.92): a client that writes SetHardware "TEL" gets battery and RSSI frames, at once and every 30 s
 * (kiss.h). Opt-in like AGE, so other clients never see them.
 *
 * Station and distance (1.93): line 5 shows the source callsign of the last heard frame and, when the
 * frame carries a position and the radio's own position is known, the distance ("SA0RUN-7 22.1KM").
 * Own position is learned from a position report the connected client (the watch) transmits, and kept
 * in the app's storage together with the RX mode.
 *
 * Clean receive setup (1.93): enter(), also when the app is opened again from the background, sets FM, wide, no tones and no
 * PTT-ID, applies them and restarts the FSK receiver, as OpenUV's built-in APRS app does. The restart also
 * empties the modem's RX FIFO. Line 4 shows FSKRX_Stat(): syncs found, good frames, bad FCS.
 *
 * Distance units (1.94): 9 cycles the units of the distance on line 5: km (M/KM), mi (FT/MI), NM (FT/NM).
 * Line 5 is drawn again from the last heard frame, and the status line says UNITS KM, UNITS MI or UNITS NM.
 * The choice is kept in the app's storage with the RX mode and own position.
 *
 * Help screen (1.95): A/B switches between the status screen and a help screen with the keys. A/B or EXIT
 * returns to the status screen. Only the drawing changes; receiving, KISS and Bluetooth go on. The status
 * screen says "PRESS A/B FOR HELP" on its bottom row.
 */
#include "app/userapp.h"
#include "bt/bt.h"
#include "radio/ax25.h"
#include "radio/fskrx.h"
#include "aprspos.h"
#include "store/name.h"
#include "kiss.h"
#include "gatt_kiss.h"
#include "fcache.h"

#define APP_MODE 1
#define APP_BT 1
#define APP_VERSION "1.96"
#define APP_SYSTEM "1.0.22"
#define APP_NEEDS "BT_Raw"
#define APP_WARN "Experimental. A connected phone can key the transmitter when the radio's own checks allow it. Not tried on a radio."

#define RING 512u
/* After a client subscribes, cached frames wait this long for a SetHardware "AGE" request before they
 * are sent without AGE frames. A client that writes "AGE" before it subscribes gets them at once. */
#define CACHE_HOLD_MS 1500u
/* A client that asked for TEL frames gets one this often (kiss.h). */
#define TEL_EVERY_MS 30000u
#define MODE_KEY 0x41504B31u
#define FREQ_EU 14480000u
#define FREQ_US 14439000u

/* Official 2 m / 70 cm APRS frequencies (1200 baud), in frequency order, with a short region tag (1.96).
 * Sources: Wikipedia "Automatic Packet Reporting System" frequency list, aprs.world country table (July 2026),
 * ARISS current status (ISS APRS on 437.825 MHz). Frequencies are in 10 Hz units, as gVfo.freq. */
typedef struct {
	uint32_t    hz;
	const char *tag;
} AprsFreq_t;

static const AprsFreq_t APRS_FREQS[] = {
	{ 14439000u, "NA/SEA" },   /* North America, Colombia, Chile, Indonesia, Malaysia, Singapore, Thailand */
	{ 14457500u, "NZ" },       /* New Zealand */
	{ 14462000u, "KR" },       /* South Korea */
	{ 14464000u, "CN/TW" },    /* China, Taiwan, Hong Kong (1200 baud); Japan uses it for 9600 baud */
	{ 14466000u, "JP" },       /* Japan, 1200 baud */
	{ 14480000u, "EU/AF" },    /* Europe, Africa, Russia, Middle East */
	{ 14493000u, "AR/UY" },    /* Argentina, Uruguay, Paraguay, Panama */
	{ 14517500u, "AU" },       /* Australia */
	{ 14552500u, "TH" },       /* Thailand, also in use beside 144.390 */
	{ 14557000u, "BR" },       /* Brazil */
	{ 14582500u, "SAT" },      /* APRS satellites, formerly the ISS */
	{ 43782500u, "ISS" },      /* ISS APRS, 70 cm */
};
#define APRS_NFREQ (sizeof APRS_FREQS / sizeof APRS_FREQS[0])

/* Index of the preset the radio is on, or -1. */
static int preset_of(uint32_t hz)
{
	unsigned i;

	for (i = 0; i < APRS_NFREQ; i++)
		if (APRS_FREQS[i].hz == hz)
			return (int)i;
	return -1;
}

enum { RK_ACL = 1, RK_UP = 2, RK_DOWN = 3 };

typedef struct {
	Kiss     kiss;
	KissGatt gatt;
	uint8_t  adv[31];
	uint8_t  adv_len;
	volatile uint32_t rr, rw;
	uint8_t  ring[RING];
	volatile uint8_t lost;
	volatile uint8_t done;
	uint8_t  sent, slack, up, modem, bt_ok, rxmode, warn;
	uint16_t handle;
	uint8_t  l2[64];
	uint8_t  l2n;
	uint8_t  pend[27];
	uint8_t  pend_n;
	uint16_t pend_cid;
	uint8_t  ob[512];
	uint16_t ob_n;
	uint8_t  enc[KISS_ENCODE_MAX];
	char     last[22];
	char     why[22];
	uint16_t nrx, ntx, ndeny, nmiss;
	uint32_t csma_next, csma_start, tx_ms;
	char     shown[8][22];
	char     shown_right[8];
	FCache   cache;                    /* heard while no client was subscribed (fcache.h) */
	uint32_t sub_ms;                   /* when the client subscribed */
	uint8_t  sub_seen;
	uint8_t  end_sent;                 /* the END frame went to this AGE client */
	uint16_t nfwd;                     /* cached frames handed to a client */
	uint8_t  addrmode;                 /* gBtRaw.addr: 0 private, 1 static random, 2 public (static-addr branch) */
	uint16_t rssi_last;                /* raw RSSI right after the last frame was heard, 0 none yet (1.92) */
	uint32_t rssi_ms;                  /* when that was */
	uint32_t tel_ms;                   /* when the last TEL frame was queued */
	uint16_t ntel;                     /* TEL frames queued */
	uint8_t  own_known;                /* own position known (1.93) */
	int32_t  own_lat, own_lon;          /* own position, hundredths of a minute */
	uint8_t  own_dirty;                /* own position, RX mode or units not saved yet */
	uint8_t  units;                    /* distance units: 0 km, 1 mi, 2 NM (1.94) */
	uint8_t  last_frame[KISS_PAYLOAD_MAX]; /* last heard frame shown on line 5, to draw it again in other units */
	uint8_t  last_len;                 /* its length, 0 none or not shown as station and distance */
	uint8_t  help;                     /* 1 while the help screen is shown (A/B, 1.95) */
	uint8_t  help_drawn;               /* what is on the screen: 0 the status screen, 1 the help screen */
} Work;

static Work   *s_w;
static uint8_t s_mode;

_Static_assert(sizeof(Work) > 1024, "Work must be larger than the Bluetooth-heap filler");

/* BTRAM is 0x3000..0xC000 (src/firmware.ld). A block there is wiped the next time Bluetooth starts.
 * The block we keep has to land on the FM heap, which outlives that. */
static int in_btram(const void *p)
{
	uintptr_t a = (uintptr_t)p;

	return a >= 0x3000u && a < 0xC000u;
}

static Work *alloc_work(void)
{
	void *pad[40];
	int n = 0, i;
	Work *w;

	for (i = 0; i < 40; i++) {
		void *p = malloc(1024);

		if (!p)
			break;
		if (!in_btram(p)) {
			free(p);
			break;
		}
		pad[n++] = p;
	}
	w = malloc(sizeof *w);
	for (i = 0; i < n; i++)
		free(pad[i]);
	if (w && in_btram(w)) {
		free(w);
		return 0;
	}
	return w;
}

static void set_text(char *dst, unsigned cap, const char *src)
{
	unsigned i = 0;

	if (!src)
		src = "";
	while (src[i] && i + 1u < cap) {
		dst[i] = src[i];
		i++;
	}
	while (i < cap)
		dst[i++] = 0;
}

static void ring_put(Work *w, uint8_t kind, const uint8_t *p, unsigned n)
{
	uint32_t rw = w->rw, rr = w->rr;
	unsigned i;

	if (n > 31u || (uint32_t)(rw - rr) + 2u + n > RING) {
		w->lost = 1;
		return;
	}
	w->ring[rw++ & (RING - 1u)] = kind;
	w->ring[rw++ & (RING - 1u)] = (uint8_t)n;
	for (i = 0; i < n; i++)
		w->ring[rw++ & (RING - 1u)] = p[i];
	w->rw = rw;
}

/* The stored length, or 0 when the ring is empty. A record that does not fit sets kind to 0. */
static unsigned ring_get(Work *w, uint8_t *kind, uint8_t *buf, unsigned max)
{
	uint32_t rr = w->rr, rw = w->rw;
	unsigned n, i;

	if (rr == rw)
		return 0;
	*kind = w->ring[rr++ & (RING - 1u)];
	n = w->ring[rr++ & (RING - 1u)];
	for (i = 0; i < n; i++) {
		uint8_t b = w->ring[rr++ & (RING - 1u)];

		if (i < max)
			buf[i] = b;
	}
	w->rr = rr;
	if (n > max) {
		w->lost = 1;
		*kind = 0;
		return 1;
	}
	return n;
}

static bool on_acl(const uint8_t *p, uint16_t size)
{
	Work *w = gBtRaw.own;

	if (!w)
		return true;
	if (size < 4u || size > 31u) {
		w->lost = 1;
		return true;
	}
	ring_put(w, RK_ACL, p, size);
	return true;
}

static bool on_evt(const uint8_t *p, uint16_t n)
{
	Work *w = gBtRaw.own;

	if (!w || !n)
		return false;
	if (p[0] == 0x13 && n >= 3u) {
		unsigned i, c = p[2];

		for (i = 0; i < c && 7u + 4u * i <= n; i++) {
			const uint8_t *e = p + 3 + 4 * i;
			uint16_t h = (uint16_t)((e[0] | (e[1] & 0x0Fu) << 8));

			if (w->up && h == w->handle)
				w->done = (uint8_t)(w->done + e[2]);
		}
		return true;
	}
	if (p[0] == 0x05 && n >= 6u) {
		uint8_t b[2];

		b[0] = p[3];
		b[1] = p[4];
		ring_put(w, RK_DOWN, b, 2);
		return true;
	}
	if (p[0] == 0x3E && n >= 7u && p[2] == 0x01) {
		uint8_t b[4];

		if (p[3])
			return true;                                 /* the link was not made */
		b[0] = p[3];
		b[1] = p[4];
		b[2] = p[5];
		b[3] = p[6];
		ring_put(w, RK_UP, b, 4);
		return true;
	}
	return false;
}

static const char *link_name(const Work *w)
{
	if (!w->bt_ok)
		return "NO BT";
	if (w->up && w->gatt.cccd)
		return "KISS";
	if (w->up)
		return "LINK";
	return "ADV";
}

static int room(Work *w)
{
	uint8_t out = (uint8_t)(w->sent - w->done);

	if (w->slack > out)
		w->slack = out;
	if ((uint8_t)(out - w->slack) < 4u)
		return 1;
	if ((uint32_t)(gAppsUptimeMs - w->tx_ms) <= 1000u)
		return 0;
	w->slack++;
	w->tx_ms = gAppsUptimeMs;
	return 1;
}

static int send_l2(Work *w, uint16_t cid, const uint8_t *payload, unsigned n)
{
	uint8_t pkt[31];
	unsigned total = 4u + n;

	if (!w->up || n > 23u || total > 27u || !room(w))
		return 0;
	pkt[0] = (uint8_t)w->handle;
	pkt[1] = (uint8_t)((w->handle >> 8) & 0x0Fu);          /* first packet, not flushable, as the firmware sends */
	pkt[2] = (uint8_t)total;
	pkt[3] = 0;
	pkt[4] = (uint8_t)n;
	pkt[5] = (uint8_t)(n >> 8);
	pkt[6] = (uint8_t)cid;
	pkt[7] = (uint8_t)(cid >> 8);
	if (n)
		memcpy(pkt + 8, payload, n);
	le_hci_send_acl_packet(pkt, (uint16_t)(4u + total));
	w->sent++;
	w->tx_ms = gAppsUptimeMs;
	return 1;
}

static void queue_or_send(Work *w, uint16_t cid, const uint8_t *p, unsigned n)
{
	if (!n || n > sizeof w->pend || w->pend_n)
		return;
	if (send_l2(w, cid, p, n))
		return;
	memcpy(w->pend, p, n);
	w->pend_n = (uint8_t)n;
	w->pend_cid = cid;
}

static int flush_pend(Work *w)
{
	if (!w->pend_n)
		return 1;
	if (!send_l2(w, w->pend_cid, w->pend, w->pend_n))
		return 0;
	w->pend_n = 0;
	return 1;
}

static void on_phone(void *user, const uint8_t *p, unsigned n)
{
	Work *w = user;

	if (w && n)
		kiss_write(&w->kiss, p, n);
}

static void l2_in(Work *w, const uint8_t *f, unsigned n)
{
	uint16_t cid, len;
	uint8_t rsp[23];
	int rn;

	if (n < 4u)
		return;
	len = (uint16_t)(f[0] | f[1] << 8);
	cid = (uint16_t)(f[2] | f[3] << 8);
	if (4u + len > n || len > 60u)
		return;
	f += 4;
	if (cid == 4u) {
		rn = kiss_gatt_att(&w->gatt, f, len, rsp, sizeof rsp, on_phone, w);
		if (rn > 0)
			queue_or_send(w, 4, rsp, (unsigned)rn);
	} else if (cid == 6u) {
		uint8_t fail[2] = { 5, 5 };

		queue_or_send(w, 6, fail, 2);
	} else if (cid == 5u && len >= 1u && !(f[0] & 1u)) {
		uint8_t rej[6] = { 1, len >= 2u ? f[1] : 0, 2, 0, 0, 0 };

		queue_or_send(w, 5, rej, 6);
	}
}

static void acl_in(Work *w, const uint8_t *p, unsigned n)
{
	uint16_t handle = (uint16_t)((p[0] | p[1] << 8) & 0x0FFFu);
	uint16_t flags = (uint16_t)(p[1] & 0x30u);
	uint16_t len = (uint16_t)(p[2] | p[3] << 8);
	const uint8_t *pl = p + 4;

	if (!w->up || handle != w->handle)
		return;
	if (4u + len > n) {
		w->l2n = 0;
		return;
	}
	if (flags == 0x10u) {
		if (!w->l2n || (unsigned)w->l2n + len > sizeof w->l2) {
			w->l2n = 0;
			return;
		}
		memcpy(w->l2 + w->l2n, pl, len);
		w->l2n = (uint8_t)(w->l2n + len);
	} else {
		if (len > sizeof w->l2) {
			w->l2n = 0;
			return;
		}
		memcpy(w->l2, pl, len);
		w->l2n = (uint8_t)len;
	}
	if (w->l2n >= 4u) {
		unsigned want = 4u + (w->l2[0] | (w->l2[1] << 8));

		if (w->l2n >= want) {
			l2_in(w, w->l2, w->l2n);
			w->l2n = 0;
		}
	}
}

static void link_down(Work *w, uint16_t handle)
{
	if (w->up && handle != w->handle)
		return;
	w->up = 0;
	w->gatt.cccd = 0;
	w->pend_n = 0;
	w->l2n = 0;
	gBtRaw.links = 0;
	if (gBtRaw.acl == on_acl)
		BT_Raw(true);
}

static void link_up(Work *w, uint16_t handle, uint8_t role)
{
	static const uint8_t ask[12] = { 0x12, 1, 8, 0, 24, 0, 40, 0, 0, 0, 0x90, 0x01 };

	handle = (uint16_t)(handle & 0x0FFFu);
	if (role != 1u || w->up) {
		ll_hci_disconnect(handle, 0x13);
		return;
	}
	w->handle = handle;
	w->sent = w->done = w->slack = 0;
	w->l2n = 0;
	w->pend_n = 0;
	w->ob_n = 0;
	w->gatt.cccd = 0;
	w->gatt.mtu = KISS_ATT_MTU;
	kiss_parser_reset(&w->kiss);
	w->kiss.age = 0;                       /* each client asks for AGE frames itself */
	w->kiss.tel = 0;                       /* and for TEL frames */
	w->kiss.tel_ask = 0;
	w->sub_seen = 0;
	w->end_sent = 0;
	w->up = 1;
	gBtRaw.links = 1;
	w->tx_ms = gAppsUptimeMs;
	queue_or_send(w, 5, ask, sizeof ask);
}

static void pump_in(Work *w)
{
	if (w->lost) {
		w->lost = 0;
		w->l2n = 0;
	}
	if (!flush_pend(w))
		return;
	for (;;) {
		uint8_t kind, buf[31];
		unsigned n;

		if (w->pend_n)
			break;
		n = ring_get(w, &kind, buf, sizeof buf);
		if (!n)
			break;
		if (kind == RK_ACL)
			acl_in(w, buf, n);
		else if (kind == RK_UP)
			link_up(w, (uint16_t)(buf[1] | buf[2] << 8), buf[3]);
		else if (kind == RK_DOWN)
			link_down(w, (uint16_t)(buf[0] | buf[1] << 8));
	}
}

static void pump_out(Work *w)
{
	while (w->up && w->gatt.cccd && w->ob_n && !w->pend_n && room(w)) {
		uint8_t att[23];
		unsigned pn = kiss_gatt_notify(w->ob, w->ob_n, att, sizeof att);
		unsigned took;

		if (pn < 4u || pn - 3u > w->ob_n || !send_l2(w, 4, att, pn))
			break;
		took = pn - 3u;
		{
			unsigned i, left = w->ob_n - took;

			for (i = 0; i < left; i++)
				w->ob[i] = w->ob[took + i];
			w->ob_n = (uint16_t)left;
		}
	}
}

static void heard(Work *w, const uint8_t *frame, unsigned len)
{
	char text[80];
	unsigned n, i;

	w->nrx++;
	/* The carrier is normally still there right after the frame: its level is the frame's signal strength. */
	w->rssi_last = RADIO_Rssi();
	if (!w->rssi_last)
		w->rssi_last = 1;
	w->rssi_ms = gAppsUptimeMs;
	/* Line 5: source callsign and distance. A frame without a valid source keeps the old TNC2 text. */
	w->last_len = 0;
	if (aprspos_line(frame, len, w->own_known, w->own_lat, w->own_lon, w->units, text)) {
		if (len <= sizeof w->last_frame) {
			memcpy(w->last_frame, frame, len);
			w->last_len = (uint8_t)len;
		}
		set_text(w->last, sizeof w->last, text);
		if (s_mode)
			APP_ModeSay(w->last, COLOR_RX);
	} else if (AX25_ToText(frame, len, text, sizeof text)) {
		for (i = 0; text[i]; i++)
			if (text[i] >= 'a' && text[i] <= 'z')
				text[i] = (char)(text[i] - 32);
		set_text(w->last, sizeof w->last, text);
		if (s_mode)
			APP_ModeSay(w->last, COLOR_RX);
	} else {
		set_text(w->last, sizeof w->last, "AX.25 FRAME");
		if (s_mode)
			APP_ModeSay(w->last, COLOR_RX);
	}
	/* Nobody subscribed, or older frames are still waiting: keep it, so the order stays as heard. */
	if (!w->up || !w->gatt.cccd || w->cache.count) {
		fcache_put(&w->cache, frame, len, gAppsUptimeMs);
		return;
	}
	n = kiss_encode(frame, len, w->enc, sizeof w->enc);
	if (!n || (unsigned)w->ob_n + n > sizeof w->ob) {
		w->nmiss++;
		return;
	}
	memcpy(w->ob + w->ob_n, w->enc, n);
	w->ob_n = (uint16_t)(w->ob_n + n);
}

/* Hand cached frames to a subscribed client, oldest first, as far as the outgoing buffer has room.
 * A client that asked for AGE frames gets one before each cached frame (kiss.h). */
static void pump_cache(Work *w)
{
	uint8_t frame[KISS_PAYLOAD_MAX];
	uint8_t age[KISS_AGE_LEN * 2u + 3u];

	if (!w->up || !w->gatt.cccd) {
		w->sub_seen = 0;
		return;
	}
	if (!w->sub_seen) {
		w->sub_seen = 1;
		w->sub_ms = gAppsUptimeMs;
	}
	if (!w->cache.count) {
		/* An AGE client is told once per subscription that the cache is empty, so it can disconnect. */
		if (w->kiss.age && !w->end_sent) {
			unsigned an = kiss_encode_end(age, sizeof age);

			if (an && (unsigned)w->ob_n + an <= sizeof w->ob) {
				memcpy(w->ob + w->ob_n, age, an);
				w->ob_n = (uint16_t)(w->ob_n + an);
				w->end_sent = 1;
			}
		}
		return;
	}
	if (!w->kiss.age && (uint32_t)(gAppsUptimeMs - w->sub_ms) < CACHE_HOLD_MS)
		return;
	while (w->cache.count) {
		uint32_t t = 0;
		unsigned n = fcache_peek(&w->cache, frame, sizeof frame, &t), an = 0, en;

		if (!n)
			continue;                  /* too long: fcache_peek dropped it */
		en = kiss_encode(frame, n, w->enc, sizeof w->enc);
		if (!en) {
			fcache_pop(&w->cache);
			continue;
		}
		if (w->kiss.age)
			an = kiss_encode_age((uint32_t)(gAppsUptimeMs - t) / 1000u, age, sizeof age);
		if ((unsigned)w->ob_n + an + en > sizeof w->ob)
			break;                     /* the rest goes as notifications drain the buffer */
		memcpy(w->ob + w->ob_n, age, an);
		w->ob_n = (uint16_t)(w->ob_n + an);
		memcpy(w->ob + w->ob_n, w->enc, en);
		w->ob_n = (uint16_t)(w->ob_n + en);
		fcache_pop(&w->cache);
		w->nfwd++;
	}
}

/* Battery and RSSI for a client that asked for TEL frames: at once after the request, then every TEL_EVERY_MS. */
static void pump_tel(Work *w)
{
	uint8_t t[KISS_TEL_LEN * 2u + 3u];
	uint32_t last_s = 65535u;
	unsigned n;

	if (!w->up || !w->gatt.cccd || !w->kiss.tel)
		return;
	if (!w->kiss.tel_ask && (uint32_t)(gAppsUptimeMs - w->tel_ms) < TEL_EVERY_MS)
		return;
	if (w->rssi_last)
		last_s = (uint32_t)(gAppsUptimeMs - w->rssi_ms) / 1000u;
	n = kiss_encode_tel(BATTERY_Millivolts(), BATTERY_Percent(), RADIO_Rssi(), w->rssi_last, last_s, t, sizeof t);
	if (!n || (unsigned)w->ob_n + n > sizeof w->ob)
		return;                            /* the buffer is full: try again on the next pass */
	memcpy(w->ob + w->ob_n, t, n);
	w->ob_n = (uint16_t)(w->ob_n + n);
	w->tel_ms = gAppsUptimeMs;
	w->kiss.tel_ask = 0;
	w->ntel++;
}

static void poll_rx(Work *w)
{
	int i;

	if (!w->modem)
		return;
	for (i = 0; i < 2; i++) {
		const uint8_t *f = 0;
		unsigned n = FSKRX_Poll(&f);

		if (!n || !f)
			break;
		heard(w, f, n);
	}
}

/* Own position: a position report sent by the client through KISS. */
static void learn_own(Work *w, const uint8_t *frame, unsigned len)
{
	int32_t lat, lon;

	if (!len || !aprspos_position(frame, len, &lat, &lon))
		return;
	if (w->own_known && lat == w->own_lat && lon == w->own_lon)
		return;
	w->own_lat = lat;
	w->own_lon = lon;
	w->own_known = 1;
	w->own_dirty = 1;
}

static void try_tx(Work *w)
{
	uint8_t frame[KISS_AIR_MAX];
	unsigned n, pre;
	const char *why;
	uint16_t tone;
	uint8_t pid;
	int ok;

	if (!kiss_pending(&w->kiss)) {
		w->csma_start = 0;
		return;
	}
	if (!w->csma_start) {
		w->csma_start = gAppsUptimeMs ? gAppsUptimeMs : 1u;
		w->csma_next = w->csma_start;
	}
	APP_OwnSide();
	if (!kiss_csma(&w->kiss, RADIO_Carrier() ? 1 : 0, gAppsUptimeMs, w->csma_start, &w->csma_next, Random(256)))
		return;
	n = kiss_take(&w->kiss, frame, sizeof frame);
	w->csma_start = 0;
	if (!n)
		return;
	learn_own(w, frame, n >= 2u ? n - 2u : 0u);   /* the watch's own position report, FCS left off */
	why = RADIO_TxRefusal();
	if (why) {
		w->ndeny++;
		w->warn = 1;
		set_text(w->why, sizeof w->why, why);
		return;
	}
	pre = kiss_preamble_flags(w->kiss.txdelay_ms);
	tone = gVfo.tx_tone;
	pid = gVfo.ptt_id;
	if (w->modem) {
		FSKRX_Stop();
		w->modem = 0;
	}
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	ok = RADIO_StartTx();
	if (ok) {
		ok = RADIO_SendAfsk(frame, n, pre);
		RADIO_EndTx();
	}
	gVfo.tx_tone = tone;
	gVfo.ptt_id = pid;
	FSKRX_Start(w->rxmode & 1u);
	w->modem = 1;
	if (ok) {
		w->ntx++;
		w->warn = 0;
		set_text(w->why, sizeof w->why, "SENT");
	} else {
		w->ndeny++;
		w->warn = 1;
		why = RADIO_TxRefusal();
		set_text(w->why, sizeof w->why, why ? why : "TX REFUSED");
	}
}

static void work(Work *w)
{
	pump_in(w);
	poll_rx(w);
	try_tx(w);
	pump_cache(w);
	pump_tel(w);
	if (flush_pend(w))
		pump_out(w);
}

static void disarm(Work *w)
{
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.ver = 0;
	gBtRaw.links = 0;
	gBtRaw.own = 0;
	if (w->up) {
		ll_hci_disconnect(w->handle, 0x13);
		w->up = 0;
		w->gatt.cccd = 0;
	}
	BT_Raw(false);
	w->bt_ok = 0;
	if (w->modem) {
		FSKRX_Stop();
		w->modem = 0;
	}
}

static int arm(Work *w)
{
	gBtRaw.adv = w->adv;
	gBtRaw.adv_len = w->adv_len;
	gBtRaw.addr = w->addrmode;
	gBtRaw.ver = 1;
	gBtRaw.acl = on_acl;
	gBtRaw.evt = on_evt;
	gBtRaw.own = w;
	gBtRaw.links = w->up ? 1u : 0u;
	if (!(BT_Caps() & BT_CAP_LE_DATA)) {
		w->bt_ok = 0;
		w->warn = 1;
		set_text(w->why, sizeof w->why, "NO BLE");
		return 0;
	}
	w->bt_ok = BT_Raw(true) ? 1u : 0u;
	if (!w->bt_ok) {
		w->warn = 1;
		set_text(w->why, sizeof w->why, "BT FAILED");
	}
	return w->bt_ok;
}

static void ensure(Work *w)
{
	if (gBtRaw.acl != on_acl || gBtRaw.own != w)
		arm(w);
	if (!w->modem) {
		FSKRX_Start(w->rxmode & 1u);
		w->modem = 1;
	}
}

static const StorageFeature_t *store(void)
{
	const StorageFeature_t *s = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);

	if (!s || s->size < sizeof *s || !s->load || !s->save)
		return 0;
	return s;
}

/* Stored record under MODE_KEY, one record per app:
 *   1 byte   RX mode (as before 1.93)
 *   10 bytes RX mode, own_known, own latitude and longitude (1.93, little endian)
 *   11 bytes the same plus distance units, 0 km, 1 mi, 2 NM (1.94)
 * A shorter record leaves the units metric. */
static void put32(uint8_t *p, int32_t v)
{
	uint32_t u = (uint32_t)v;

	p[0] = (uint8_t)u;
	p[1] = (uint8_t)(u >> 8);
	p[2] = (uint8_t)(u >> 16);
	p[3] = (uint8_t)(u >> 24);
}

static int32_t get32(const uint8_t *p)
{
	return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24);
}

static void load_mode(Work *w)
{
	const StorageFeature_t *s = store();
	uint8_t m[11];
	uint32_t n;

	if (!s)
		return;
	n = s->load(MODE_KEY, m, sizeof m);
	if ((n == 1u || n == 10u || n == sizeof m) && m[0] < 2u)
		w->rxmode = m[0];
	if (n >= 10u && m[1] == 1u) {
		w->own_lat = get32(m + 2);
		w->own_lon = get32(m + 6);
		if (w->own_lat >= -90 * 6000 && w->own_lat <= 90 * 6000 && w->own_lon >= -180 * 6000 && w->own_lon <= 180 * 6000)
			w->own_known = 1;
	}
	if (n == sizeof m && m[10] < 3u)
		w->units = m[10];
}

/* Returns 1 when saved. A save can be refused by the 5 s gap between saves; then it is tried later. */
static int save_mode(Work *w)
{
	const StorageFeature_t *s = store();
	uint8_t m[11];

	if (!s)
		return 1;
	m[0] = w->rxmode;
	m[1] = w->own_known;
	put32(m + 2, w->own_lat);
	put32(m + 6, w->own_lon);
	m[10] = w->units;
	return s->save(MODE_KEY, m, sizeof m) == sizeof m;
}

/* Save a changed own position, RX mode or units once the storage allows it. Only in the foreground:
 * the storage refuses writes from a background tick. */
static void save_later(Work *w)
{
	if (w->own_dirty && save_mode(w))
		w->own_dirty = 0;
}

static void line_put(char dst[22], const char *src)
{
	int i = 0;

	while (src[i] && i < 21) {
		dst[i] = src[i];
		i++;
	}
	while (i < 22)
		dst[i++] = 0;
}

static int same_screen(const Work *w, char lines[8][22], const char *right)
{
	char tag[8];
	int r, c;

	set_text(tag, sizeof tag, right);
	for (c = 0; c < 8; c++)
		if (w->shown_right[c] != tag[c])
			return 0;
	for (r = 0; r < 8; r++)
		for (c = 0; c < 22; c++)
			if (w->shown[r][c] != lines[r][c])
				return 0;
	return 1;
}

/* The help screen (1.95): the keys the app uses, one per row, and how to go back. */
static void draw_help(Work *w)
{
	static const char *const rows[] = {
		"UP/DN  APRS FREQUENCIES",
		"2  SET 144.800 EU/AF",
		"3  SET 144.390 NA/SEA",
		"*  RX 1200/1800-2400",
		"0  CLEAR COUNTERS",
		"5  ADVERTISE AGAIN",
		"8  BT ADDRESS TYPE",
		"9  UNITS KM/MI/NM",
		"EXIT  LEAVE, APP ON",
	};
	unsigned r;

	Clear("APRS KISS HELP", link_name(w));
	for (r = 0; r < sizeof rows / sizeof rows[0]; r++)
		Print((int)r, rows[r], COLOR_TEXT);
	Print(9, "A/B OR EXIT: BACK", COLOR_DIM);
	w->help_drawn = 1;
}

static void draw(Work *w, int force)
{
	char b[40], lines[8][22];
	char *o;
	const char *right = link_name(w);
	int r;

	if (w->help) {
		if (force || !w->help_drawn)
			draw_help(w);
		return;
	}
	if (w->help_drawn) {               /* back from the help screen: draw the status screen anew */
		w->help_drawn = 0;
		force = 1;
	}
	memset(lines, 0, sizeof lines);
	o = APPS_FormatMhz(b, gVfo.freq);
	o = Put(o, gVfo.narrow ? " N" : " W");
	{
		int p = preset_of(gVfo.freq);

		if (p >= 0) {
			o = Put(o, " ");
			Put(o, APRS_FREQS[p].tag);
		}
	}
	line_put(lines[0], b);
	line_put(lines[1], w->rxmode ? "RX 1200/2400" : "RX 1200/1800");
	o = Put(b, "TD");
	o = PutInt(o, w->kiss.txdelay_ms);
	o = Put(o, " P");
	o = PutInt(o, w->kiss.persist);
	o = Put(o, " SL");
	o = PutInt(o, w->kiss.slot_ms);
	if (w->kiss.fullduplex)
		o = Put(o, " FD");
	if (w->kiss.txtail_ms) {
		o = Put(o, " TL");
		PutInt(o, w->kiss.txtail_ms);
	}
	line_put(lines[2], b);
	o = Put(b, "R");
	o = PutInt(o, w->nrx);
	o = Put(o, " T");
	o = PutInt(o, w->ntx);
	o = Put(o, " Y");
	o = PutInt(o, w->ndeny);
	o = Put(o, " C");
	PutInt(o, w->cache.count);
	line_put(lines[3], b);
	o = Put(b, "D");
	o = PutInt(o, w->kiss.drops);
	o = Put(o, " M");
	o = PutInt(o, w->nmiss);
	o = Put(o, " I");
	o = PutInt(o, w->kiss.ignored);
	{
		/* Modem diagnostics (1.93): syncs found, good frames, frames with a bad FCS. */
		const FskRxStat_t *st = FSKRX_Stat();

		o = Put(o, " S");
		o = PutInt(o, st ? st->syncs : 0);
		o = Put(o, " G");
		o = PutInt(o, st ? st->frames : 0);
		o = Put(o, " B");
		PutInt(o, st ? st->bad : 0);
	}
	line_put(lines[4], b);
	line_put(lines[5], w->last[0] ? w->last : "NO STATION YET");
	line_put(lines[6], w->why[0] ? w->why : "READY");
	line_put(lines[7], w->addrmode == 2u ? "8 ADDR PUBLIC" : w->addrmode == 1u ? "8 ADDR STATIC" : "8 ADDR PRIVATE");
	if (!force && same_screen(w, lines, right))
		return;
	Clear("APRS KISS", right);
	for (r = 0; r < 8; r++) {
		uint16_t color = COLOR_TEXT;

		if (r == 5)
			color = COLOR_RX;
		else if (r == 6 && w->warn)
			color = COLOR_WARN;
		else if (r == 7)
			color = COLOR_DIM;
		Print(r, lines[r], color);
	}
	Print(9, "PRESS A/B FOR HELP", COLOR_DIM);
	memcpy(w->shown, lines, sizeof w->shown);
	set_text(w->shown_right, sizeof w->shown_right, right);
}

static void tune(Work *w, uint32_t hz)
{
	if (!APP_TuneFreq(hz)) {
		w->warn = 1;
		set_text(w->why, sizeof w->why, "OUT OF RANGE");
		return;
	}
	gVfo.mod = MOD_FM;
	gVfo.narrow = false;
	gVfo.rx_tone = 0;
	gVfo.tx_tone = 0;
	gVfo.rx_only = false;
	gVfo.wfm = false;
	gVfo.tx_freq = 0;
	RADIO_Apply();
	if (w->modem) {
		FSKRX_Stop();
		FSKRX_Start(w->rxmode & 1u);
	}
	w->warn = 0;
	{
		char b[22];
		int p = preset_of(hz);
		char *q = APPS_FormatMhz(b, hz);

		if (p >= 0) {
			q = Put(q, " ");
			Put(q, APRS_FREQS[p].tag);
		}
		set_text(w->why, sizeof w->why, b);
	}
}

/* UP / DOWN: the next preset above / below the current frequency, wrapping around. A frequency that is
 * not a preset steps to the nearest preset in that direction. */
static void step_preset(Work *w, int up)
{
	uint32_t f = gVfo.freq;
	unsigned i, n = APRS_NFREQ;

	if (up) {
		for (i = 0; i < n && APRS_FREQS[i].hz <= f; i++)
			;
		tune(w, APRS_FREQS[i < n ? i : 0].hz);
	} else {
		for (i = n; i > 0 && APRS_FREQS[i - 1].hz >= f; i--)
			;
		tune(w, APRS_FREQS[i > 0 ? i - 1 : n - 1].hz);
	}
}

/* FM, wide, no tones, no PTT-ID, as OpenUV's built-in APRS app sets them when it opens, then the FSK
 * receiver is started again. Starting it programs the modem anew and empties its RX FIFO, so a narrow
 * channel, a CTCSS/DCS tone or a half-read packet cannot keep it from receiving. */
static void rx_setup(Work *w)
{
	gVfo.mod = MOD_FM;
	gVfo.narrow = false;
	gVfo.rx_tone = 0;
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	RADIO_Apply();
	if (w->modem)
		FSKRX_Stop();
	FSKRX_Start(w->rxmode & 1u);
	w->modem = 1;
}

static void behind(bool run)
{
	if (!s_w)
		return;
	if (!run) {
		disarm(s_w);
		return;
	}
	ensure(s_w);
	work(s_w);
}

static void enter(void)
{
	s_mode = gAppMode ? 1u : 0u;
	if (!s_w) {
		Work *w = alloc_work();

		if (!w)
			return;
		memset(w, 0, sizeof *w);
		kiss_init(&w->kiss);
		kiss_gatt_init(&w->gatt, gRadioName);
		w->adv_len = (uint8_t)kiss_adv(w->adv);
		w->addrmode = 2;
		set_text(w->why, sizeof w->why, "READY");
		load_mode(w);
		s_w = w;
		arm(w);
	}
	if (s_w)
		rx_setup(s_w);
}

static AppsResult_t key(KEY_Code_t k)
{
	if (s_w && s_w->help && !KEY_IS_LONG(k) && (k == KEY_EXIT || k == KEY_AB)) {
		s_w->help = 0;                     /* EXIT closes the help screen, not the app */
		return APPS_STAY;
	}
	if (k == KEY_EXIT)
		return APPS_EXIT;
	if (!s_w || KEY_IS_LONG(k))
		return APPS_STAY;
	if (k == KEY_AB) {
		s_w->help = 1;
		return APPS_STAY;
	}
	if (k == KEY_STAR) {
		s_w->rxmode ^= 1u;
		s_w->own_dirty = 1;                /* saved with the own position, retried if the 5 s gap refuses it */
		if (s_w->modem) {
			FSKRX_Stop();
			FSKRX_Start(s_w->rxmode & 1u);
		}
		s_w->warn = 0;
		set_text(s_w->why, sizeof s_w->why, s_w->rxmode ? "1200/2400" : "1200/1800");
	} else if (k == KEY_0) {
		s_w->nrx = s_w->ntx = s_w->ndeny = s_w->nmiss = 0;
		s_w->kiss.drops = s_w->kiss.ignored = 0;
		s_w->warn = 0;
		set_text(s_w->why, sizeof s_w->why, "CLEARED");
	} else if (k == KEY_UP)
		step_preset(s_w, 1);
	else if (k == KEY_DOWN)
		step_preset(s_w, 0);
	else if (k == KEY_2)
		tune(s_w, FREQ_EU);
	else if (k == KEY_3)
		tune(s_w, FREQ_US);
	else if (k == KEY_8) {
		/* The address is taken when advertising starts: cycle BT_Raw so the new one is used. */
		s_w->addrmode = (uint8_t)((s_w->addrmode + 2u) % 3u);
		if (s_w->up) {
			uint16_t h = s_w->handle;

			s_w->up = 0;
			s_w->gatt.cccd = 0;
			gBtRaw.links = 0;
			ll_hci_disconnect(h, 0x13);
		}
		BT_Raw(false);
		if (arm(s_w)) {
			s_w->warn = 0;
			set_text(s_w->why, sizeof s_w->why, s_w->addrmode == 2u ? "ADDR PUBLIC" : s_w->addrmode == 1u ? "ADDR STATIC" : "ADDR PRIVATE");
		}
	} else if (k == KEY_9) {
		/* Distance units on line 5: km, mi, NM, km... Line 5 is drawn again from the last heard frame. */
		char text[22];

		s_w->units = (uint8_t)((s_w->units + 1u) % 3u);
		s_w->own_dirty = 1;
		if (s_w->last_len && aprspos_line(s_w->last_frame, s_w->last_len, s_w->own_known, s_w->own_lat,
						  s_w->own_lon, s_w->units, text))
			set_text(s_w->last, sizeof s_w->last, text);
		s_w->warn = 0;
		set_text(s_w->why, sizeof s_w->why, s_w->units == 2u ? "UNITS NM" : s_w->units == 1u ? "UNITS MI" : "UNITS KM");
	} else if (k == KEY_5) {
		if (s_w->up) {
			uint16_t h = s_w->handle;

			s_w->up = 0;
			s_w->gatt.cccd = 0;
			gBtRaw.links = 0;
			ll_hci_disconnect(h, 0x13);
		}
		if (arm(s_w)) {
			s_w->warn = 0;
			set_text(s_w->why, sizeof s_w->why, "ADVERTISE");
		}
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (!s_w) {
		if (full) {
			Clear("APRS KISS", "");
			Print(3, "NO MEMORY", COLOR_WARN);
		}
		return APPS_STAY;
	}
	ensure(s_w);
	work(s_w);
	save_later(s_w);
	draw(s_w, full);
	return APPS_STAY;
}

static void leave(void)
{
	if (!s_w || !APP_Background(behind)) {
		if (s_w)
			disarm(s_w);
	}
}

USER_APP_RX("APRS KISS", enter, key, tick, leave,
	"2  SET 144.800\n3  SET 144.390\n*  RX MODE\n0  CLEAR COUNTS\n5  ADVERTISE\n8  ADDRESS TYPE\n9  UNITS KM/MI/NM\nEXIT  STAYS ON");
