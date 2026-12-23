# APRS KISS

![APRS KISS](aprs_kiss/aprs_kiss.png)

![APRS KISS on a Baofeng UV-5R Mini paired with a Garmin MARQ watch](docs/watch-and-radio.jpg)

*APRS KISS running on a Baofeng UV-5R Mini, paired over BLE with a Garmin MARQ watch.*

A user app for [Open UV-5R Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) that turns the radio into a KISS TNC on Bluetooth LE. Install the app and leave the system firmware as it is.

Both directions are in the app:

- **Radio to phone.** A frame the FSK modem accepts is sent as one KISS data frame.
- **Phone to radio.** A KISS data frame is transmitted as AX.25 after the radio's own transmit checks (TX lock and the amateur-band rules, the same path as any other transmission).

The phone builds the AX.25 header. This app does not insert a call sign.


## Advertising address for Garmin watches (OpenUV 1.0.26+)

Garmin Connect IQ watches ignore connectable BLE advertising that uses a non-resolvable private address, but list public or static-random addresses.
Key **8** cycles `gBtRaw.addr` (built into stock OpenUV 1.0.26+): **PUBLIC** (2, default), **STATIC** (1, static random) and **PRIVATE** (0, rotating). The bottom line shows the current mode.

## Telemetry for the Garmin watch app (1.92)

A client that writes KISS SetHardware "TEL" (C0 06 54 45 4C C0) gets the radio's battery and signal strength: one frame at
once and then one every 30 s while it stays subscribed. Writing "TEL" again asks for one at once.

    C0 06 'T' 'E' 'L' <battery mV, 16 bits> <battery %, 0..100> <RSSI now, raw 16 bits>
                      <RSSI of the last frame heard, raw 16 bits, 0 none yet> <seconds since that frame, 16 bits, capped> C0

16-bit values are big endian and the frame is KISS-escaped like any other. Raw RSSI is the radio's own scale:
dBm = raw / 2 - 160. The level of the last frame is read right after the modem hands the frame over, while the carrier is
normally still up. The values come from the app API (BATTERY_Millivolts, BATTERY_Percent, RADIO_Rssi). Clients that never
ask, such as aprs.fi, Radio Messenger, and RadioMail, never get a TEL frame, so nothing changes for them, and the watch app works with 1.91 as
before (it just shows no radio battery). The counters line shows "TEL n" once frames have been sent.
Built with the app builder's toolchain (tools/site_build.mjs); not tried on a radio.

## Install

The app is built on the firmware's web page, not by flashing a system image.

1. Open [the app builder](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make) in a browser.
2. Give it this `aprs_kiss` folder (`manifest.json` and the seven source files).
3. Build it and install it over the programming cable, or over BT SERIAL if the radio's Bluetooth menu is already on.
4. On the radio, open it from **MENU -> APPS -> APRS KISS**, or from the **BLUETOOTH** list.

To keep it running on the main screen, set **MODULATION** to **APRS KISS**. That is a different mode from the built-in APRS app. The two cannot share the modem. If MODULATION stays on APRS, this app is stopped and APRS starts again. FM does not do that. **EXIT** leaves this app running; with MODULATION set to APRS KISS the mode takes it over within a few seconds.

The app does not retune by itself. **2** sets 144.800 MHz, FM, wide, no tone. **3** sets 144.390 MHz the same way. **\*** switches the receive tones and saves that choice. **0** clears the counters. **5** drops the link and advertises again. The flashlight key, held, shows the same list.

## Connect a phone

The radio advertises the BLE KISS service used by aprs.fi, under the name **UV5RKISS**.

| | UUID |
| --- | --- |
| Service | `00000001-ba2a-46c9-ae49-01b0961f68bb` |
| TX, phone writes | `00000002-ba2a-46c9-ae49-01b0961f68bb` |
| RX, phone subscribes | `00000003-ba2a-46c9-ae49-01b0961f68bb` |

These apps can use that service: **aprs.fi** (iOS and Android), **Radio Messenger** (iOS), **RadioMail** (iOS), **PocketPacket** (iOS), and **APRS Connect** (Bluetooth LE TNC). Standard **APRSdroid** does not support Bluetooth LE KISS TNCs directly (it uses Classic Bluetooth SPP or TCP KISS, so it requires a local BLE-to-TCP KISS bridge).

There is no pairing. The link rejects pairing so aprs.fi can connect without the radio's passkey. The title shows **ADV** while it is advertising, **LINK** when a phone is connected, and **KISS** once the phone has subscribed.

ATT MTU stays 23, so each notification carries at most 20 KISS bytes. A frame may span notifications. The phone concatenates them.

A KISS data frame is `C0`, command `00` (port nibble ignored), the AX.25 bytes with `C0` and `DB` escaped, then `C0`. On the air the FCS is not in that payload: the app adds it before transmitting, and the modem has already removed it from a frame that was heard.

## KISS commands

| Command | What it does |
| --- | --- |
| `0x00` data | Queued and transmitted, up to four frames. Payload 15 to 330 bytes (full AX.25 v2.2 including 15-byte S/U control frames), then the FCS. |
| `0x01` TX delay | Units of 10 ms. Default 30 (300 ms) since 1.98, as in aprs-pro. Becomes the opening flags, at least 8 and at most 150. |
| `0x02` persistence | 0 to 255. Default 63. |
| `0x03` slot time | Units of 10 ms. Default 10 (100 ms). A value of 0 is treated as 10 ms. |
| `0x04` TX tail | Stored and shown as `TL`. Not applied on the air: `RADIO_SendAfsk` always ends with 3 flags, and an app cannot change that. |
| `0x05` full duplex | Off unless the phone sets it. When on, the app does not wait for a clear channel. |
| `0x06` SetHardware | Payload `AGE` asks for dated cached frames (see [Store and forward](#store-and-forward)). Anything else is ignored. The link stays in KISS. |
| `0x0F` Return | Ignored. The link stays in KISS. |

Channel access (1.98, after aprs-pro `kiss_ready`): while `RADIO_Carrier()` says the channel is busy, a queued frame waits and the slot timer starts again. Once the channel is idle, the app waits one slot time and then rolls a random number 0 to 255 once per slot. It sends when the roll is at most the persistence, so the chance per slot is (persistence + 1) / 256: persistence 255 always sends, and persistence 0 sends on 1 roll in 256. After 10 seconds of a clear channel without a winning roll the frame is sent anyway. A busy channel never forces a send. The check never blocks: it runs once per app tick, so the screen, keys and Bluetooth keep working while a frame waits. Full duplex skips the check.

Since 1.98 the frames this app builds itself (manual beacon on key 1, auto-beacon, auto-ACK and quick replies) go into the same four-frame KISS TX queue and follow the same channel access. Key 1 shows `BEACON QUEUED`, then `SENT` once the frame has gone out. If the queue is full, the frame is not sent and the status line shows `TX QUEUE FULL`. Auto-ACK and auto-beacon still only run while no Bluetooth client is subscribed. The screen counts received frames (`R`), transmissions (`T`), refusals (`Y`), dropped KISS frames (`D`), frames that did not fit toward the phone (`M`), ignored commands (`I`), and frames waiting in the cache (`C`).

## Store and forward

While no client is subscribed (no link, or a link without the RX notify switched on), every frame the modem accepts goes into a RAM ring of 2048 bytes instead of being lost. Each entry costs 6 bytes plus the frame, so a typical 70 to 80 byte APRS position leaves room for about 25 frames. When the ring is full the oldest frames are dropped. An exact copy of a frame already in the ring and heard less than 30 seconds earlier (the same packet through a second digipeater) is dropped too. The cache lives in the app's RAM, so it is lost when the mode ends or the radio is switched off.

When a client subscribes, the cached frames are sent first, oldest first, then live ones. While cached frames are still waiting, live frames join the end of the cache, so the order is always the order they were heard.

**Heard time.** KISS has no timestamp. A client that wants to know how old a cached frame is asks for it with a non-data KISS command, SetHardware with the payload `AGE`, written before (or right after) it subscribes:

| Direction | Bytes | Meaning |
| --- | --- | --- |
| client to radio | `C0 06 41 47 45 C0` | "date my cached frames" (`06` = SetHardware, `AGE`) |
| radio to client | `C0 06 41 47 45 hi lo C0` | the next data frame was heard `hi*256+lo` seconds ago (capped at 65535, escaped like any KISS byte) |
| radio to client | `C0 06 45 4E 44 C0` | `END`: the cache is empty, everything from now on is live. Sent once per subscription, also when nothing was cached |

A client that never sends `AGE` (aprs.fi, Radio Messenger, RadioMail) sees no extra frames: its cached frames come 1.5 seconds after it subscribes, undated, as plain KISS data frames, and it treats them as just heard. The Garmin watch app ([garmin-aprs-kiss](../garmin-aprs-kiss)) uses `AGE` and `END`: it dates each cached frame as "now minus age" and uses `END` to know when a short background visit can disconnect.

**RAM budget.** An app's work area is allocated from the firmware's FM heap of 24 KB (22 KB with FMTX), shared with the FM receiver (about 10.2 KB while it is open), and a mode app keeps that RAM for as long as it runs. The work area (`Work`) is 8016 bytes (including the 2058-byte store-and-forward cache, four 332-byte TX queue slots, and a shared off-stack frame scratch buffer). Shared app variables (limit 1536 bytes) are not used. The constants are in `kiss.h` and `fcache.h`.

## Transmit

Before a frame goes out, the app calls `RADIO_TxRefusal` and `RADIO_StartTx`. A channel the radio will not transmit on is refused, the frame is dropped, and the reason is shown. That includes TX lock, the amateur bands, a receive-only channel, AM or USB, and a missing calibration. 144.800 MHz is inside the default ham lock for ITU and EU.

The transmit audio is Bell 202, 1200 and 2200 Hz. The receive modem is 1200/1800 or 1200/2400, the same two choices as the APRS app. **\*** selects which one. Both sit away from Bell 202's 2200 Hz mark tone.

While a phone is connected it can key the transmitter, on whatever frequency the radio is tuned to, whenever those checks pass. That is the point of a KISS TNC and it is also the risk. If another radio is already beaconing as N0CALL-7, use a different SSID here, or do not beacon from both at once.

## ATAK and a Garmin watch

aprs.fi can show the stations on a map. This link stays KISS. It does not produce Cursor on Target, so ATAK has nothing to plot, and a Garmin watch that shows ATAK's Garmin plugin has nothing to display. That hop is outside the radio. A Garmin watch can instead talk to this app directly over Bluetooth LE: see [garmin-aprs-kiss](../garmin-aprs-kiss), which uses the store-and-forward cache above.

A few more limits, all in the current firmware, and none of them need a patch:

- The Bluetooth address is a random address and it changes about every 15 minutes. If the phone loses the radio, scan again.
- With the Bluetooth menu on, and this app only in the background, the radio alternates this advert with the serial-port advert about every 2 seconds. Leave the app on the screen, or turn that menu off, when you want a steady advert.
- The app cannot call `BT_Quiet`. A frame that is still queued after the phone disconnects can go out while the radio is advertising, and those bursts can be heard in the audio.
- Opening any other app stops the mode. Dual watch pauses it.

## Known limitations

These hardware, firmware (stock OpenUV 1.0.26), and protocol limits remain:

- **Receive frame length (16 to 254 bytes before FCS):** Stock OpenUV's `FSKRX_Poll` / `AX25_RxBit` enforces `AX25_MIN_FRAME = 18` and `AX25_MAX_FRAME = 256` bytes including the 2-byte FCS. Incoming on-air 15-byte AX.25 S/U control frames without digipeaters (`SABM`, `UA`, `RR`, `DISC`) and incoming frames longer than 254 bytes payload (for example, maximum-length Radio Messenger Enhanced Messaging or 256-byte info + path frames) are dropped by the firmware RX modem, even though TX supports the full 15 to 330 bytes via `RADIO_SendAfsk`.
- **TX queue depth (4 frames):** `KISS_AIR_SLOTS = 4` buffers bursts of up to four outgoing frames while transmitting at 1200 bps. Larger bursts drop excess frames (counted in `D`).
- **BLE ATT MTU = 23:** OpenUV `BT_Raw` uses single 27-byte Link Layer ACL packets without L2CAP TX fragmentation, so each GATT write or notification carries at most 20 KISS bytes. KISS clients stream-reassemble frames across packets.
- **No CAT / frequency control over KISS:** Standard BLE KISS carries no frequency or mode commands. Clients such as Radio Messenger cannot automatically switch between APRS and Enhanced Messaging frequencies; tune the radio manually (keys **2**, **3**, or **UP**/**DOWN**).
- **Fixed TX tail and blocking TX:** `KISS_TXTAIL` is stored and displayed, but `RADIO_SendAfsk` always appends 3 closing flags (~20 ms at 1200 bps) and blocks the main loop for the full transmission.
- **Half-duplex 1200 bps AFSK only:** Setting KISS Full Duplex skips CSMA, but the BK4819 cannot receive while transmitting. 9600 bps G3RUH and FX.25 forward error correction are not supported.
- **No BLE pairing:** SMP pairing is rejected so iOS, Android, and Garmin Connect IQ KISS clients connect without a passkey. Any connected client can key PTT while radio TX checks allow it.

## What was tested

`make test` compiles `kiss.c`, `fcache.c` and `gatt_kiss.c` with `gcc -std=c11 -Wall -Wextra -Werror` and checks:

- CRC-16/X.25 of `123456789` is `0x906E`, and a data frame gets that FCS low byte first
- `C0` and `DB` inside a frame are escaped, and a frame split across two writes is reassembled
- the port nibble is ignored
- TX delay, persistence, slot time, TX tail and full duplex
- SetHardware, Return and an unknown command are ignored
- 14-byte short frames, broken escapes and frames over 330 bytes are dropped; 15-byte AX.25 S/U control frames and 330-byte max AX.25 v2.2 frames are accepted with valid FCS; bursts up to 4 frames queue FIFO and a 5th frame is dropped; back-to-back FEND and `0xFF` Return are handled cleanly
- preamble flags for 500 ms, 300 ms, 0 ms and a very long delay
- KISS commands 1 to 5 with TXDELAY 30, and self-built frames in the TX queue (`kiss_queue`, first in first out, fifth frame refused)
- CSMA 1.98: busy restarts the slot timer, idle waits for the slot, persistence 63 sends on 64 of 256 rolls, persistence 0, and a busy channel never sends even after 10 s
- CSMA: full duplex on a busy channel, a future slot, carrier sense, a slot of 0, persistence, and the 10 second ceiling
- the cache: duplicates within 30 seconds dropped and allowed again after, oldest first, wrap-around, oldest dropped when full, mixed frame sizes
- `AGE`: the request (also split across writes), other SetHardware payloads still ignored, the AGE frame with escaping and the 65535 cap, the END frame
- GATT: MTU 23, the GAP and KISS services, the TX and RX declarations, find-by-type-value, the notify switch, a KISS write command, a 40-byte notify split into two 20-byte notifications, and a 31-byte advert that contains the service UUID and the name UV5RKISS

`make syntax` also type-checks `aprs_kiss.c` against the Open-UV5R-Mini headers.

Version 1.1 (store and forward) was also built the way the app builder page builds it: `node tools/site_build.mjs`, run in an Open-UV5R-Mini checkout with the page's WebAssembly toolchain in `build/site/toolchain`, compiles the manifest's sources with the same clang flags and links them the same way. It gives an 8660-byte app (1.0 was 7476 bytes). That binary was not installed. The Garmin watch app's host test also compiles `kiss.c` and `fcache.c` and replays a cache delivery through its own decoder. No radio was flashed, and nothing here was tried on the air.

## Credit

This app calls the Open UV-5R Mini interface. The firmware is separate, under its own MIT licence, Commons Clause and credit condition: [MegaTheLEGEND/Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini). The sources in this folder were written for this app.

## Support

If you find this project useful and want to support ongoing development, you can [buy me a coffee on Ko-fi](https://ko-fi.com/runestone74).
