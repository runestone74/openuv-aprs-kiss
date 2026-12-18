/* APRS station and position from a received AX.25 frame (1.93). See aprspos.h. */
#include "aprspos.h"

#define H_PER_DEG 6000            /* hundredths of a minute in one degree */

static int digit(uint8_t c)
{
	return c >= '0' && c <= '9';
}

/* n decimal digits, spaces (position ambiguity) read as 0. -1 when a character is not allowed. */
static int digits(const uint8_t *p, unsigned n)
{
	int v = 0;
	unsigned i;

	for (i = 0; i < n; i++) {
		uint8_t c = p[i] == ' ' ? '0' : p[i];

		if (!digit(c))
			return -1;
		v = v * 10 + (c - '0');
	}
	return v;
}

/* Four base-91 characters. -1 when one is out of range. */
static int32_t base91(const uint8_t *p)
{
	int32_t v = 0;
	unsigned i;

	for (i = 0; i < 4u; i++) {
		if (p[i] < 33u || p[i] > 123u)
			return -1;
		v = v * 91 + (p[i] - 33);
	}
	return v;
}

/* Offset of the information field: past the addresses, control and PID. 0 when the frame is not UI. */
static unsigned info_at(const uint8_t *f, unsigned len)
{
	unsigned pos = 0;

	if (len < 16u)
		return 0;
	while (pos + 7u <= len && !(f[pos + 6u] & 1u)) {
		pos += 7u;
		if (pos > 7u * 10u)
			return 0;
	}
	pos += 7u;
	if (pos + 2u >= len || f[pos] != 0x03u || f[pos + 1u] != 0xF0u)
		return 0;
	return pos + 2u;
}

unsigned aprspos_source(const uint8_t *f, unsigned len, char *out)
{
	unsigned i, n = 0, ssid;

	out[0] = 0;
	if (len < 16u)
		return 0;
	for (i = 0; i < 6u; i++) {
		uint8_t c = (uint8_t)(f[7u + i] >> 1);

		if (c == ' ')
			break;
		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
			return 0;
		out[n++] = (char)c;
	}
	if (!n)
		return 0;
	ssid = (f[13] >> 1) & 0x0Fu;
	if (ssid) {
		out[n++] = '-';
		if (ssid >= 10u)
			out[n++] = '1';
		out[n++] = (char)('0' + ssid % 10u);
	}
	out[n] = 0;
	return n;
}

/* "DDMM.hhN" + table + "DDDMM.hhW" + symbol */
static int plain(const uint8_t *p, unsigned n, int32_t *lat, int32_t *lon)
{
	int ld, lm, lh, od, om, oh;

	if (n < 19u || p[4] != '.' || p[14] != '.')
		return 0;
	ld = digits(p, 2); lm = digits(p + 2, 2); lh = digits(p + 5, 2);
	od = digits(p + 9, 3); om = digits(p + 12, 2); oh = digits(p + 15, 2);
	if (ld < 0 || lm < 0 || lh < 0 || od < 0 || om < 0 || oh < 0)
		return 0;
	if ((p[7] != 'N' && p[7] != 'S') || (p[17] != 'E' && p[17] != 'W'))
		return 0;
	if (ld > 90 || lm > 59 || od > 180 || om > 59)
		return 0;
	*lat = ld * H_PER_DEG + lm * 100 + lh;
	*lon = od * H_PER_DEG + om * 100 + oh;
	if (p[7] == 'S')
		*lat = -*lat;
	if (p[17] == 'W')
		*lon = -*lon;
	return 1;
}

/* table + YYYY + XXXX (base 91) + symbol + cs + T */
static int compressed(const uint8_t *p, unsigned n, int32_t *lat, int32_t *lon)
{
	int32_t y, x;

	if (n < 13u)
		return 0;
	if (!(p[0] == '/' || p[0] == '\\' || (p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'j')))
		return 0;
	y = base91(p + 1);
	x = base91(p + 5);
	if (y < 0 || x < 0)
		return 0;
	/* lat = 90 - y / 380926 degrees, lon = -180 + x / 190463 degrees */
	*lat = 90 * H_PER_DEG - (int32_t)(((int64_t)y * H_PER_DEG + 190463) / 380926);
	*lon = -180 * H_PER_DEG + (int32_t)(((int64_t)x * H_PER_DEG + 95231) / 190463);
	return 1;
}

/* Mic-E: latitude in the destination address, longitude in the information field. */
static int mice(const uint8_t *f, const uint8_t *p, unsigned n, int32_t *lat, int32_t *lon)
{
	int d[6], north = 0, offset = 0, west = 0, i;
	int lon_deg, lon_min, lon_hun;

	if (n < 8u)
		return 0;
	for (i = 0; i < 6; i++) {
		uint8_t c = (uint8_t)(f[i] >> 1);
		int high;

		if (c >= '0' && c <= '9') { d[i] = c - '0'; high = 0; }
		else if (c >= 'A' && c <= 'J') { d[i] = c - 'A'; high = 0; }
		else if (c >= 'P' && c <= 'Y') { d[i] = c - 'P'; high = 1; }
		else if (c == 'K' || c == 'L' || c == 'Z') { d[i] = 0; high = c == 'Z'; }
		else return 0;
		if (i == 3) north = high;
		if (i == 4) offset = high;
		if (i == 5) west = high;
	}
	lon_deg = p[0] - 28;
	if (offset)
		lon_deg += 100;
	if (lon_deg >= 180 && lon_deg <= 189)
		lon_deg -= 80;
	else if (lon_deg >= 190 && lon_deg <= 199)
		lon_deg -= 190;
	lon_min = p[1] - 28;
	if (lon_min >= 60)
		lon_min -= 60;
	lon_hun = p[2] - 28;
	if (lon_deg < 0 || lon_deg > 179 || lon_min < 0 || lon_min > 59 || lon_hun < 0 || lon_hun > 99)
		return 0;
	if (d[0] * 10 + d[1] > 90 || d[2] * 10 + d[3] > 59)
		return 0;
	*lat = (d[0] * 10 + d[1]) * H_PER_DEG + (d[2] * 10 + d[3]) * 100 + d[4] * 10 + d[5];
	*lon = lon_deg * H_PER_DEG + lon_min * 100 + lon_hun;
	if (!north)
		*lat = -*lat;
	if (west)
		*lon = -*lon;
	return 1;
}

int aprspos_position(const uint8_t *f, unsigned len, int32_t *lat, int32_t *lon)
{
	unsigned at = info_at(f, len), n;
	const uint8_t *info, *p;

	if (!at)
		return 0;
	info = f + at;
	n = len - at;
	p = info + 1;
	switch (info[0]) {
	case '!': case '=': case '/': case '@':
		if (info[0] == '/' || info[0] == '@') {
			if (n < 8u)
				return 0;
			p += 7;                    /* timestamp */
			n -= 7u;
		}
		n -= 1u;
		if (digit(*p) || *p == ' ')
			return plain(p, n, lat, lon);
		return compressed(p, n, lat, lon);
	case '`': case '\'': case 0x1C: case 0x1D:
		return mice(f, p, n - 1u, lat, lon);
	default:
		return 0;
	}
}

/* cos(d degrees) * 1024, d = 0..90 */
static const uint16_t COS1024[91] = {
	1024, 1024, 1023, 1023, 1022, 1020, 1018, 1016, 1014, 1011,
	1008, 1005, 1002, 998, 994, 989, 985, 980, 974, 968,
	962, 956, 949, 943, 936, 928, 921, 913, 905, 896,
	887, 878, 869, 859, 849, 839, 828, 818, 807, 796,
	784, 773, 761, 749, 737, 724, 711, 698, 685, 672,
	658, 644, 630, 616, 602, 587, 573, 558, 543, 527,
	512, 497, 481, 465, 449, 433, 416, 400, 383, 367,
	350, 333, 316, 299, 282, 265, 248, 231, 213, 196,
	178, 161, 143, 125, 107, 89, 71, 54, 36, 18,
	0
};

static uint32_t isqrt64(uint64_t v)
{
	uint64_t r = 0, bit = (uint64_t)1 << 62;

	while (bit > v)
		bit >>= 2;
	while (bit) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else
			r >>= 1;
		bit >>= 2;
	}
	return (uint32_t)r;
}

uint32_t aprspos_distance_m(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2)
{
	int32_t dy = lat2 - lat1, dx = lon2 - lon1, mid;
	uint32_t c, ym, xm, deg, frac;

	if (dx < 0)
		dx = -dx;
	if (dx > 180 * H_PER_DEG)
		dx = 360 * H_PER_DEG - dx;     /* across the date line */
	if (dy < 0)
		dy = -dy;
	mid = lat1 + lat2;
	mid = mid < 0 ? -mid : mid;                    /* twice the mean latitude, hundredths of a minute */
	deg = mid / (2 * H_PER_DEG);
	if (deg > 89)
		deg = 89;
	/* cosine from the table, straight line between the two neighbouring degrees */
	frac = mid - deg * 2 * H_PER_DEG;              /* 0 .. 2 * H_PER_DEG */
	c = (uint32_t)COS1024[deg] - (uint32_t)(((int32_t)COS1024[deg] - (int32_t)COS1024[deg + 1]) * frac / (2 * H_PER_DEG));
	/* one hundredth of a minute is 1.852 m */
	ym = (uint32_t)(((uint64_t)dy * 1852u + 50u) / 100u);
	xm = (uint32_t)(((uint64_t)dx * 1852u * c + 51200u) / 102400u);
	return isqrt64((uint64_t)xm * xm + (uint64_t)ym * ym);
}

static unsigned put_uint(char *out, uint32_t v)
{
	char t[10];
	unsigned n = 0, k = 0;

	do {
		t[n++] = (char)('0' + v % 10u);
		v /= 10u;
	} while (v);
	while (n)
		out[k++] = t[--n];
	return k;
}

unsigned aprspos_format_distance(uint32_t m, int units, char *out)
{
	unsigned n;

	if (units == APRSPOS_MI || units == APRSPOS_NM) {
		/* 1 ft = 0.3048 m, so feet = m * 10000 / 3048; 0.1 mi = 528 ft */
		uint32_t ft = (uint32_t)(((uint64_t)m * 10000u + 1524u) / 3048u);

		/* statute: 0.1 mi = 528 ft; nautical: 0.1 NM = 185.2 m = 607.6 ft */
		if (units == APRSPOS_NM ? m < 186u : ft < 528u) {
			n = put_uint(out, ft);
			out[n++] = 'F';
			out[n++] = 'T';
		} else {
			uint32_t t;

			if (units == APRSPOS_NM)
				/* tenths of a nautical mile, rounded: m / 185.2 */
				t = (uint32_t)(((uint64_t)m * 10u + 926u) / 1852u);
			else
				/* tenths of a statute mile, rounded: m / 160.9344 */
				t = (uint32_t)(((uint64_t)m * 100000u + 8046720u) / 16093440u);
			n = put_uint(out, t / 10u);
			out[n++] = '.';
			out[n++] = (char)('0' + t % 10u);
			if (units == APRSPOS_NM) {
				out[n++] = 'N';
				out[n++] = 'M';
			} else {
				out[n++] = 'M';
				out[n++] = 'I';
			}
		}
		out[n] = 0;
		return n;
	}

	if (m < 1000u) {
		n = put_uint(out, m);
		out[n++] = 'M';
	} else {
		uint32_t t = (m + 50u) / 100u;  /* tenths of a km, rounded */

		n = put_uint(out, t / 10u);
		out[n++] = '.';
		out[n++] = (char)('0' + t % 10u);
		out[n++] = 'K';
		out[n++] = 'M';
	}
	out[n] = 0;
	return n;
}

unsigned aprspos_line(const uint8_t *f, unsigned len, int own_known, int32_t own_lat, int32_t own_lon,
		      int units, char *out)
{
	unsigned n = aprspos_source(f, len, out);
	int32_t lat, lon;

	if (!n)
		return 0;
	if (own_known && aprspos_position(f, len, &lat, &lon)) {
		out[n++] = ' ';
		n += aprspos_format_distance(aprspos_distance_m(own_lat, own_lon, lat, lon), units, out + n);
	}
	return n;
}
