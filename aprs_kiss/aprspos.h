/* APRS station and position from a received AX.25 frame (1.93).
 *
 * The firmware's own APRS_Describe / APRS_Distance are not exported to apps, so the app
 * parses the frame itself. Positions are kept as signed hundredths of a minute
 * (1/6000 degree): north and east positive. Integer arithmetic only.
 */
#ifndef APRSPOS_H
#define APRSPOS_H

#include <stdint.h>

/* Source callsign and SSID of an AX.25 frame as text ("SA0RUN-7", "SM0ABC"), capitals.
 * Returns the length, or 0 when the address field is not valid. out holds at least 10 bytes. */
unsigned aprspos_source(const uint8_t *frame, unsigned len, char *out);

/* Position report in the frame: uncompressed (! = / @), compressed, or Mic-E.
 * lat/lon in hundredths of a minute. Returns 1 when a position was found, else 0. */
int aprspos_position(const uint8_t *frame, unsigned len, int32_t *lat, int32_t *lon);

/* Distance between two positions in metres: equirectangular, cosine from a table, integer sqrt. */
uint32_t aprspos_distance_m(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2);

/* "450M" under 1 km, "22.1KM" from 1 km. out holds at least 10 bytes. Returns the length. */
unsigned aprspos_format_distance(uint32_t m, char *out);

/* Line 5: the source callsign, followed by " " and the distance when the frame has a position
 * and own_known is set. out holds at least 22 bytes. Returns the length, 0 when there is no source. */
unsigned aprspos_line(const uint8_t *frame, unsigned len, int own_known, int32_t own_lat, int32_t own_lon, char *out);

#endif
