# Heater firmware

| Folder | What |
|---|---|
| `heater_link/` | The ESP32 on the heater's blue wire. Logs every exchange to USB and Splunk and serves a web page. Three builds: listen only, tap (sends start/stop alongside the display), and man in the middle (the ESP32 between display and heater). Was `blue_wire_sniffer/` until 2026-12-11. |
| `bus_sim/` | Bench simulator of the display and the heater, on one wire or split onto two (to test the man in the middle), for testing `heater_link` without the real heater. |
| `libraries/HeaterProto/` | Shared code: `blue_wire.h` (frames, CRC, decoding, command frames) and `heater_model.h` (the bench heater). |
| `test/` | Native (Mac) tests: protocol code against Ray Jones's captures, command frames and the heater model. |
| `build.sh` | Build and flash: `./build.sh link [--tap\|--mitm]`, `./build.sh sim [--split] [--esp32]`, then `--upload PORT` (USB) or `--ota [HOST]` (Wi-Fi); `--release` for Gitea images. |

## heater_link: listening

**What it does:**
- An ESP32 DevKit V1 listens on the blue wire and prints every exchange over USB: the
  controller's 24-byte frame and the heater's reply, as hex and decoded.
- **The default build never transmits.** The only thing joined to the heater is a high-value
  resistor divider into an input pin.
- **If nothing valid arrives for 8 s,** it measures raw pulse widths on the pin instead, to
  tell what kind of signal is there.

### Parts

- **Board:** an ESP32 DevKit V1, and a USB cable to the Mac.
- **Resistors:** 2, for a divider of about 1:2 (5 V down to ~3.4 V). Any of these pairs works:

  | Series (R1) | To GND (R2) |
  |---|---|
  | 47k | 100k |
  | 22k | 47k |
  | 10k | 22k |

- **Wire:** 2 thin wires, plus a multimeter.

### Wiring

```
 controller blue pad ──[R1]──┬── GPIO16 (RX2 on the DevKit V1)
                             │
                           [R2]
                             │
 controller black pad ───────┴── GND (ESP32)

 Leave GPIO17 (TX2) unconnected. Do not connect the red (+5 V) pad.
```

The handiest tap is the three pads at the controller board's lower right, where the red, blue
and black wires are soldered. Solder the thin wires onto those joints with everything unplugged.

**Check before connecting the ESP32.** With the controller plugged in and the heater powered
(heater off is fine):
1. **Red to black** should read about **5 V.** That confirms which pad is ground.
2. **Blue to black** should read **about 5 V, or a bit less** (it's mostly idle-high, with
   data bursts). If it reads above ~5.5 V, stop and check the wiring. If it sits near 0 V, the line
   may idle low; the sniffer's pulse test will show it, so carry on.

**Ground:** the ESP32's GND joins the heater's ground while the board is plugged into the Mac.
If the heater runs from a mains power supply rather than a battery, run the Mac on battery for
the capture.

### Splunk over Wi-Fi

With `heater_link/home_config.h` present, the board joins the home Wi-Fi, takes the time
from NTP and sends decoded exchanges to Splunk:

| Setting | Value |
|---|---|
| Collector | HEC, `splunk.local:8088` |
| Index | `diesel_heater` (the token's default) |
| Exchanges | sourcetype `diesel_heater:exchange` |
| Counters | sourcetype `diesel_heater:stats`, once a minute |

How often it sends exchanges:
- **At once** when the heater's state or error changes, or the controller's command or
  settings change.
- Otherwise **once a second** while the heater is doing anything.
- **Once every 30 seconds** while it's off.
- Key `f` sends every exchange (~3/s).

A heater reply that couldn't be read is not a change (from v9; before, it sent an event on about
every other exchange).

Events wait in RAM, up to 40 KB (about 45 readings), if Splunk is down; the oldest are dropped
beyond that. While Wi-Fi is down the readings aren't kept at all, only command, schedule and
update events (from v9; the old limit of 600 events was more memory than the board has).

**From the page (v11):** More, "Logging and time" sets the HEC server, port and token, and the
time server, on any build (`POST /api/logging`, form fields `host`, `port`, `token`, `ntp`,
`clear=1` to remove the token). The token is never sent back to the page. A build with
`home_config.h` writes its own values back at every boot, so on such a board a page change lasts
until the next restart; release builds keep it.

**Setup (done 2026-12-11):** `python3 tools/splunk_setup.py --apply`, from the repo root.
- It creates the index and the `diesel_heater` HEC token, using a Splunk REST login in
  `splunk/api.json` (`{"url": "https://splunk.local:8089", "token": "..."}`, gitignored;
  or the path in `SPLUNK_API_JSON`).
- It writes the gitignored `home_config.h`, keeping the Wi-Fi name and password already in
  it (copy `home_config.example.h` to `home_config.h` and fill those in first).
- It never prints secrets. Run it without `--apply` to just check.

Searches:
- `index=diesel_heater sourcetype=diesel_heater:exchange | timechart span=10s avg(hx_c) avg(pump_hz) avg(fan_rpm) avg(glow_a)`
- `index=diesel_heater kind=exchange | streamstats current=f last(state_name) as prev by host | where state_name!=prev | table _time state_name err_name pump_hz hx_c supply_v`

**Ground loop warning (learned 2026-12-11).** With the battery on a charger and the Mac on its
power adapter, a USB-connected board sits in a ground loop with the heater. About 16 s after
the fuel pump started (glow plug at ~7 A), the board's USB serial chip locked up and the Mac
could no longer open the port. The Mac's trackpad cursor also jumped around while the board was wired to both, and settled once the heater side was disconnected. During runs:
- Power the board from a phone charger or power bank, and use Splunk.
- Or keep the Mac on battery.

### Build, flash, log

```bash
cd firmware
```

```bash
./build.sh link --upload /dev/cu.usbserial-0001
```

The shared code lives in `libraries/HeaterProto`, so plain `arduino-cli compile` needs
`--libraries libraries`; `build.sh` adds it.

```bash
arduino-cli monitor -p /dev/cu.usbserial-0001 -c baudrate=115200 | tee capture-$(date +%Y%m%d-%H%M).log
```

Or, with timestamps on every line (from the repo root):

```bash
uv run --with pyserial python tools/capture.py /dev/cu.usbserial-0001 captures/$(date +%Y-%m-%d-%H%M).log 40
```

`python3 tools/analyze.py captures/<file>.log out.csv` turns a capture into an event list and a CSV.

Flash it before wiring it in. On the bench it prints the banner and then, every ~8 s, a pulse
test. With GPIO16 unconnected the pin floats and picks up noise: thousands of junk bytes and
edges, with "shortest" pulses of a few µs. That's expected. Once R2 (100k to GND) is fitted, an
idle bench board shows "no activity". Don't add the ESP32's internal pull-up or pull-down: either
one fights the divider and breaks the logic levels.

Keys in the monitor:

| Key | Action |
|---|---|
| `h` | hex on/off |
| `S` / `X` | start / stop the heater (tap and mitm builds) |
| `+` / `-` | level up / down (mitm build) |
| `w` | Wi-Fi and Splunk status |
| `t` | send a test event to Splunk |
| `f` | Splunk full rate (every exchange) on/off |
| `d` | decoded lines on/off |
| `s` | stats (frame counts, CRC failures, controller repeat period) |
| `p` | run the pulse test now |

### What to capture

The tuning values (pump Hz, fan RPM) are in every controller frame, so no menu needs changing
to see them. Capture these, with a note of the time at each step:

1. About a minute with the heater **off and idle.**
2. **Up/down** on the setpoint; switch between **thermostat and Hz mode**.
3. **Start** the heater and leave it until it's **Running** (state 5, usually ~5 min).
   Change the setpoint while it runs.
4. **Stop** it and leave it through **cooldown** until it's **Off** (state 0).
5. **The key fob:** on, off, up/down.
6. Optional: enter the **1688 menu** and just look, without saving changes.

### Reading the result

| You see | Means |
|---|---|
| `CTL LCD …` / `HTR state=…` blocks, CRC failures near 0 | **Classic blue-wire protocol confirmed** |
| Pulse test: shortest pulse ~40 µs, but no valid frames | 25000 baud, but a different frame format, or noise: open an issue with the log |
| Shortest pulse ~208 µs | 4800 baud: the Vevor-style UART family |
| Shortest pulse ~417 µs | 2400 baud family |
| Pulses in the 5-20 ms bins | the slow "PWM" pulse-code family |
| `level at start=0 end=0` with activity | line idles low (inverted): open an issue with the log |
| `no activity` | wiring, ground, or nothing powered |

Example of a decoded exchange (from the native test, not a real capture):

```
CTL LCD cmd=none room=18C set=22C mode=thermostat pump=1.6-5.5Hz fan=1680-4500rpm sys=12.0V SN-1 limits=8-35C PF-5 prime=no b18-19=EB47 alt=3500m
HTR state=5 Running | err=no error, started (b3=1) | supply=12.6V fan=2800rpm 9.8V | hx=180C | glow=0.0V 0.00A | pump=3.2Hz fixedHz=3.0 b20=100
```

## heater_link: tap, sending start/stop alongside the display

Built with `./build.sh link --tap`. The bus pin (GPIO16) becomes receive and transmit at once:
the core's one-wire mode, with the pin set to open drain, so the ESP32 can only pull the line
low and never drives it high. It needs an external pull-up: the level converter's own
resistors, or a 10k on the bench.

**How it sends a command:**
1. It waits for the next display-to-heater exchange to finish.
2. It sends a copy of the display's latest frame with only the command byte changed: `A0`
   start, `05` stop. Every setting the heater sees is exactly what the display is already
   sending.
3. It sends ~25 ms after the heater's reply. The display's next frame is ~250 ms away, and
   our frame plus the heater's answer take ~70 ms.
4. It checks the heater's run state confirms the command, and tries up to 3 times within 5 s.
   Each command and its outcome goes to Splunk (`diesel_heater:command`).

**When a command is refused:**
- Start only when the heater is Off.
- Stop only while it's starting or running.
- No command without a recent heater report and display frame.

**Limit of this alongside approach:** start and stop work, because they're one-off commands.
Anything the display sends every frame (level, mode, room temperature) would be overwritten by
the display's next frame. Changing those needs the man in the middle, below.

**Wiring to the heater (level converter, BSS138 4-channel):**

```
 controller red pad (5 V) ─── HV        LV ─── ESP32 3V3
 controller blue pad ──────── HV1      LV1 ─── GPIO16
 controller black pad ─────── GND      GND ─── ESP32 GND
```

The resistor divider comes off. The board is powered from a phone charger or power bank, never
the Mac (ground loop).

**Web page:** http://heater.local/ (or the board's IP, printed at boot), on any heater_link
build with Wi-Fi.
- Live state, fault, heat exchanger, battery, pump, fan, glow plug and level, refreshed every
  second. Units in °F or °C.
- Start and Stop buttons, enabled only on the transmit build and only when the heater is in a
  state that allows them. Start asks for confirmation.
- No login: home network only.

## heater_link: man in the middle

Built with `./build.sh link --mitm`. The blue wire is cut and the ESP32 sits between the halves:

```
 display ──blue──► HV2 │conv│ LV2 ──► GPIO4  ┐
                                            ESP32
 heater  ──blue──► HV1 │conv│ LV1 ──► GPIO16 ┘
 red (5 V) and black (GND) stay joined display-to-heater, and also go to HV and GND.
```

**What it does:**
- **To the heater, it's the controller.** It sends a frame every 312 ms, like the display did,
  and reads each reply.
- **To the display, it's the heater.** It answers each display frame with the heater's latest
  real reply, so the display shows everything as before.
- **If the heater goes quiet** (unplugged, ESP32 lost its side), the ESP32 stops answering the
  display after 2 s, so the display shows its own communication fault rather than stale
  numbers.

**What reaches the heater:**
- **Settings:** the display's latest settings (mode, room temperature, mixture limits,
  voltage, prime), passed through unchanged.
- **Display start/stop:** the display's own start or stop, and the key fob's (the fob talks to
  the display), becomes a request. It gets the same checks as the web page, and the ESP32 sends
  it until the heater confirms.
- **Web start/stop:** the same.
- **Web level:** the level set on the web page (or `+`/`-` on serial) holds until the display's
  own level changes; whoever changed it last wins.
  - The display keeps showing its own number meanwhile.
  - Fixed-Hz mode only: in thermostat mode the same byte is the set temperature. From v5 a
    display mode change also clears it (on 2026-12-11 the display kept 8 in that byte when
    switched to thermostat, so the old check alone would have sent the web level as the
    setpoint), and it is never sent in thermostat mode.
- **Thermostat mode on the display** doesn't affect start, stop, schedules or the run limit
  (they use the command byte). Only the web level control is off. The event log records the
  display's mode when first heard and on every change.
- **No display frame yet** (just booted, display unplugged): it uses the last display frame
  saved in flash, or the 2026-12-11 capture. So the web page still works without the display.

**Fail-safe:** if the ESP32 stops, the heater gets no frames, times out and shuts down with
E-08, exactly as with a dead display.

### Wiring

![Man-in-the-middle wiring: display, heater, BSS138 level converter, ESP32](../docs/wiring-mitm.svg)

(`docs/wiring-mitm.svg`: the drawing of the table below, with the DevKit V1 pins and the S3
Super Mini's in brackets.)

Uses channels 1 and 2 of the BSS138 converter:

| Converter pin | Goes to (DevKit V1) | Goes to (ESP32-S3 Super Mini) |
|---|---|---|
| HV | red (5 V) | red (5 V) |
| GND (HV side) | black | black |
| LV | ESP32 3V3 | 3V3 |
| GND (LV side) | ESP32 GND | GND |
| HV1 | heater-side blue (the wire towards the heater) | same |
| LV1 | GPIO16 (RX2) | GPIO4 |
| HV2 | display-side blue (the wire towards the display) | same |
| LV2 | GPIO4 (D4: right column, 5th from the bottom) | GPIO5 |

**ESP32-S3 Super Mini** (from v6): the firmware runs on it too. Build with `--s3`, e.g.
`./build.sh link --mitm --s3 --upload /dev/cu.usbmodem*`.
- It doesn't break out GPIO16, so the heater side is GPIO4 and the display side GPIO5. (In
  listen mode GPIO6 is claimed as the unused TX: leave it free.)
- Its USB port is the chip's own: serial output goes over it (`CDCOnBoot=cdc`), and the port is
  `/dev/cu.usbmodem*`, not `usbserial`.
- Its RGB LED (GPIO48) shows the heater in orange (see "The board's LED" below).
- 4 MB flash, the same `min_spiffs` layout as the first board, so updates work the same. The S3's
  bootloader in the 4.0.0 core has rollback enabled too.
- Gitea releases carry `heater_link_<mode>_s3.bin` beside the ESP32 images; each board fetches
  the one for its chip. An S3 board needs one USB flash first (it has no heater firmware yet).
- Its small ceramic antenna usually reaches less far than the DevKit's PCB antenna.
- Not run on a Super Mini yet: compiled only. Bench test it with `bus_sim --split` first.
- Two heater boards on one network would both claim `heater.local`; use their IPs.

**Make the cut reversible.** Don't cut the heater's own loom. Either:
- **Inside the display:** lift the blue wire off its pad, and join the pad and the wire again
  through a 2-pin header and jumper. Remove the jumper to put the ESP32 in, refit it to go back
  to stock. The display side is then the pad, the heater side is the wire.
- **Inline adapter cable:** a short pass-through, plug on one end and socket on the other, if
  the connector parts can be had.

Either way, joining the two blue halves again (and unplugging the ESP32) restores the original
system.

Power the first board from a phone charger or power bank, never the Mac (ground loop).

**Bring-up order:**
1. Flash the mitm build with the first board on the Mac, nothing else connected.
2. Bench test with `bus_sim --split` (below).
3. Wire to the heater.
4. Check that the display shows the heater normally, with no fault, and http://heater.local/
   says "Display: connected".
5. Try Start and Stop from the display, then from the web page, then a web level change.

**Web page (mitm build):** adds a level control (−/+), and a line saying whether the display is
connected.

## History graphs (firmware v5, all builds)

A History card on the web page graphs the last 1, 6 or 24 hours. There's one small chart each
for heat-exchanger temperature, fuel pump, fan and battery, plus the display's room temperature
when the display is in thermostat mode. Hovering (or tapping) shows every value at that moment,
and shaded spans mark when the heater was on. The temperature graphs follow the page's °C/°F
button.
- **Where the data comes from:** the board takes a sample every 30 s from the latest heater
  report and keeps 24 h in RAM (~35 KB, `heater_link/history.h`). It's lost on a restart; Splunk
  keeps the long-term record. A sample with no fresh heater report is a gap in the lines.
- **`GET /api/history?s=<seconds>`** streams plain text, at most 720 rows. The 24 h view sends
  every 4th sample, so a 30 s spike can be missed there. The heater link is serviced between
  chunks, so a graph request doesn't hold up the blue wire.

## The home screen (firmware v10)

Laid out like a home thermostat. Tabs at the bottom: Home, Schedule, History, More.
- **Dial:** the room temperature from the display's sensor (thermostat mode only), with a
  marker at the temperature to keep. **+ and −** change that temperature (1 °F or 0.5 °C a
  press). It starts at 72 °F ± 2 °F; the board keeps the last one (NVS `sched/dtgt`, `dband`),
  and a change while the thermostat is on applies at once. The ± range is under More, Settings.
- **Turn on**, with **Thermostat** or **Just run** and how long:
  - Thermostat: keeps the room in the range (see "Holding a temperature" below), 12 h to start
    with, up to 3 days. Needs the display in thermostat mode.
  - Just run: on for a set time, 2 h to start with, 15 min to 12 h, no longer than the run
    limit. The only choice when the display is in power-level mode.
  - With no clock (no NTP yet) Turn on is a plain start that runs until turned off or the run
    limit.
- **Turn off** ends whatever is running (thermostat, just run, a scheduled run, or a run
  started from the display) and stops the heater. It's always available unless the heater
  reports it's off or already stopping.
- **Chips** under it: battery, the heat exchanger while on, the next schedule, an update.
- The power level (fixed-Hz mode) moved to More, Heater details.
- API: `POST /api/hold?tgt=&band=&dur=` (thermostat, up to 4320 min), `POST /api/run?dur=`
  (just run), `POST /api/target?tgt=&band=` (0.1 °C), `POST /api/hold/end` (turn off a
  session), `POST /api/reboot` (only while off).

## Password for the controls (firmware v11)

Off to start with; More, "Password for the controls" turns it on (6 to 64 characters).
- **Locked:** every request that changes something (`ctl()` in `web.h`: start, stop, target,
  schedules, settings, Wi-Fi, logging, updates, restart, the lock's own settings) answers 401
  without a login. Reading (`/`, `/api/status`, history, log, changelog) is open. The display,
  its key fob, schedules already set and the USB serial keys are not affected.
- **Login:** `POST /api/login` (`pw`) sets a session cookie `hs` (128-bit random token, HttpOnly,
  SameSite=Strict). Up to 4 sessions, in RAM (a restart logs everyone out). A session ends 15 min
  after the last control used; `POST /api/logout` or "Lock now" ends it at once.
- **Allowlist:** up to 4 IP addresses that never need the password (`POST /api/auth`, `a=allow`,
  `ip=` or `ip=me`; `a=unallow`). Give those devices a reserved address in the router.
- **Storage:** NVS `auth`: `on`, a random 16-byte salt and the PBKDF2-HMAC-SHA256 hash (2000
  rounds), never the password. Changing it (`a=change`, needs `cur`) logs out every session.
  Turning it off (`a=off`) needs the current password.
- **Wrong passwords:** after 5 in a row, every login waits 30 s, doubling up to 15 min (one
  counter for everyone; allowlisted devices still work during a wait). Each is logged.
- **Forgotten:** hold BOOT (GPIO0) 5 s, or key `P` on USB serial: the lock goes off (logged).
- **Other sites:** a POST whose `Origin` isn't this board is refused (403), so another web page
  can't use the controls through a visitor's browser. The page is sent with
  `X-Frame-Options: DENY`, a Content-Security-Policy, `nosniff` and `no-referrer`.
- **Limits:** plain HTTP, so the password and cookie cross the network readably. For internet
  access put HTTPS in front (a reverse proxy such as Caddy) or use a VPN, and never allowlist the
  proxy: every request would come from its address.

## Signed updates (optional, firmware v11)

Off unless set up. With it, a board installs only images signed with your private key, so a
tampered download, a fake update server or a compromised release page can't put other firmware
on it. Recommended for any board reachable from the internet.
1. `python3 tools/update_key.py new` (from the repo root): makes an ECDSA P-256 key pair. The
   private key goes to `~/.config/diesel-heater/update_signing_key.pem` (or `$UPDATE_SIGNING_KEY`);
   **back it up**. The public key goes to `firmware/heater_link/update_key.h` (gitignored).
2. Flash each board once over USB with a build that has `update_key.h`. From then on it refuses
   unsigned images, and the Firmware line on its page says "only signed updates".
3. `tools/release.sh` and `build.sh --ota` sign for you while `update_key.h` exists, and refuse if
   the private key is missing or doesn't match. `update_key.py status` and `verify FILE` check.

How: `signing.h` installs the ESP32 core's `UpdaterECDSAVerifier` before any update can start
(`build_opt.h` builds the Update library with `UPDATE_SIGN`), for Gitea installs and ArduinoOTA
pushes alike. The image is the core's format (`tools/bin_signing.py`): SHA-256, the DER signature
zero-padded to 512 bytes, appended. If the check can't be installed, every update is refused.
- Lose the private key: boards can only be updated over USB, with a new key.
- Leak it: someone could sign firmware for your boards. Make a new one and reflash over USB.
- Not secure boot: anyone with the board and a USB cable can still flash it.

## Holding a temperature (firmware v5, tap and mitm builds)

Keeps the room in a range by stopping and restarting the heater: the home screen's thermostat
(from v10; before that a "Hold a temperature" card) or part of a schedule (tick "Thermostat:
keep the room at a temperature during this time" on a schedule, e.g. Mondays 06:00 for 8 h,
80 °F ± 5 °F). The display only reports whole °C, so ± 2 °F behaves more like ± 3 °F.
- **Room temperature:** the display's own sensor. The display only sends it in thermostat
  mode (it sends 0 in fixed-power mode), so the display must be in thermostat mode. It keeps
  that mode through a power cut (tested 2026-12-14). The reading is whole °C.
- **Switching the display to thermostat mode:** press **Settings** and **Up** together on the
  display; it then shows a set temperature instead of a power level (Hz), and the same press
  switches it back. This is the only way to use the display's temperature sensor. The web page
  confirms it ("Thermostat mode" under the dial, which then shows the room temperature), and
  from v10 the home screen has these directions under "Thermostat mode on the display".
- **Stop** when the room reaches target + band, once the heater has run 10 min since the board
  started it (sooner if the room is more than 1.5 °C over the top).
- **Restart** when the room is down to target − band, the heater is fully off (state 0, after
  cooldown), it has been off at least 5 min, and at least 10 min of the hold is left.
- **Why these times** (v7; v5 and v6 used 20 / 15 / 20 min): the heater itself won't restart
  until post-glow and cooldown are done (~5 min after a stop), so the 5-minute off time mostly
  matches that. A start takes ~6 min to reach full running, so a 10-minute run is only ~4 min at
  full flame. That's no safety problem, but short cycles wear the glow plug, cost ~1 Ah each, and
  build carbon faster. A wider band means fewer cycles.
- **First start:** at a scheduled hold's start time it starts if the room is below the target;
  if not, it waits until the room drops below the target. "Hold now" works the same, and takes
  over a heater that's already running.
- **The heater's own thermostat:** while holding, the board sends the heater the top of the band
  (rounded up, °C) as its setpoint, so the heater runs hard until the board stops it rather than
  dropping to minimum power at the display's setpoint. The display still shows its own setpoint.
- **No room reading** (display in fixed-power mode, or not heard from): it won't start; a run
  already going carries on until the end of the hold or the run limit.
- **Ending:** at the end of the hold the heater is stopped if it's on. "End hold and stop"
  ends it early. Stopping the heater any other way (Stop button, display, fob) or a fault ends
  the hold too.
- **Run limit:** still applies to each run. A hold may be longer than the limit; if the limit
  stops a run, the hold restarts it when the room is low again.
- **Reboots:** the hold, its end time and whether the board had stopped the heater are kept in
  flash, so it carries on after a restart.
- **API:** `POST /api/hold?tgt=<0.1 °C>&band=<0.1 °C>&dur=<min>`, `POST /api/hold/end`;
  schedules take `hold=1&tgt=...&band=...`. Target 5-33 °C, band 1-6 °C each side, a hold 30 min
  to 24 h.
- **Tests:** `test_schedule` has a simple room model (+0.2 °C/min heating, −0.1 °C/min off) and
  checks the cycling, the minimum times, the window, a warm start, a manual stop, no reading,
  and holds on demand.

## Wi-Fi: fallback network and choosing a network (firmware v5, all builds)

`heater_link/wifi_ap.h`.
- **Fallback network:** if the saved network hasn't been connected for 60 s (from boot, or
  after it drops), the board starts its own network, named like the board (`heater-a1b2c3`
  for the first board), with the page at http://192.168.4.1/.
  - The ESP32's soft AP hands out addresses itself (DHCP). A DNS server answers every name with
    192.168.4.1, and unknown pages redirect there, so phones offer the page as a sign-in page.
  - It's **open by default**: anyone in range can use the page, Start included. Set a password
    (8-63 characters) on the Wi-Fi card; it's stored in flash (NVS `cfg/appass`).
  - The board keeps retrying the saved network every 60 s, **but not while a phone is
    connected to the fallback network**: the ESP32 has one radio, and a retry scans the channels,
    which drops those phones. "Try home Wi-Fi now" forces a retry.
  - It goes off once the saved network has been connected for 30 s with nobody on the fallback
    network.
  - Without the home network there's no Splunk, NTP or Gitea. The heater link, the web page and
    schedules (once the clock was set since boot) keep working.
- **Choosing a network:** "Change network" on the Wi-Fi card scans and lists nearby networks.
  "Connect" tries the name and password for up to 30 s and saves them (NVS `cfg/ssid`, `cfg/pass`)
  only if the board connects; otherwise it goes back to the old network. The password is sent in
  the request body, never returned to the page or logged. A dev build with `home_config.h` writes
  its own Wi-Fi back at every boot (`config.h`); release builds keep the choice.
- **API:** `POST /api/wifi` (body `ssid`, `pass`), `POST /api/wifi/scan` then `GET /api/wifi/scan`,
  `POST /api/wifi/ap` (body `pass`), `POST /api/wifi/retry`; `/api/status` reports `wifi`.
- **Compared with ESPHome** (its `wifi:` `ap:` fallback): it starts the hotspot after `ap_timeout`
  (90 s by default); its docs warn that the AP follows the router's channel and that a roaming
  scan takes the AP down, which is why retries pause while someone is connected here.

## Low-battery cutout (firmware v5, tap and mitm builds)

Like Afterburner's LVC (`lowVolts`, 11.5 V by default there).
- **No start below the limit** (default 11.5 V; Off or 10.5-12.5 V in the Schedules card's
  settings). It applies to every start: web, display, key fob, schedule and hold. The voltage is
  the one the heater reports while it's off (no load). The page greys out Start and says why.
- **A stop is never refused for battery, however low.** Stopping safely (post-glow and cooldown,
  which run the fan on the battery) is worth more than the battery.
- **While running:** if the battery stays more than 0.5 V below the limit for 60 s while heating
  up or running, the board sends a normal stop. The glow-plug phase is left out: it sags the
  battery by itself (14.0 to 12.7 V on 2026-12-11). This stop is a normal one, so a hold ends
  ("stopped by hand or by a fault").
- **Schedules and holds** retry a start refused for battery every 5 minutes instead of every 15 s,
  so the log doesn't fill. A scheduled start still gives up 10 minutes after its time.
- **The reading:** on this heater the reported voltage reads **~0.25 V high** (2026-12-14:
  multimeter 13.05 V at the battery, heater reported 13.3 V), not low as Ray Jones's notes say
  for his. So the 11.5 V limit acts at about 11.25 V real; choose 11.8 V for a real ~11.5 V. One
  reading at rest only; it may differ under load or with wiring losses. The heater's ECU also has
  its own low-voltage shutdown (fault E-01).
- Stored in flash (NVS `sched/lvc`, 0.1 V); `POST /api/schedule/settings?lvc=115&cap=...&tz=...`.

## Event log (firmware v5, all builds)

An Event log panel at the bottom of the web page, like a terminal, showing **events only**, never
the 3-a-second frame traffic:
- **What's logged:** heater state changes, faults (and when they clear), commands (sent,
  confirmed, refused, failed, and from where), schedule actions, level changes, updates, Wi-Fi up
  and down, and the display and heater links going quiet. That's a few lines a minute at most.
- **Kinds:** warnings (a fault, a refused or failed command, a lost link) are marked `!` in
  amber. "Details" adds a once-a-minute line on how many heater replies read cleanly.
- **On the board:** the last 120 lines are kept in RAM (`heater_link/eventlog.h`) and lost on a
  restart. Every line is printed on serial too.
- **On the page:** it fetches only new lines every 2 s and keeps at most 500. It follows the
  newest line unless you've scrolled up. Pause and Clear only affect the page.
- **API:** `GET /api/log?since=<seq>` returns tab-separated lines: seq, kind (`i`/`w`/`d`), epoch
  (0 before the clock is set; the page then shows uptime), uptime, text.

## Schedules and run limit (firmware v4, a list from v5; tap and mitm builds)

A Schedules card on the web page lists up to 8 schedules. Each has a start time, how long to
run, which days, an on/off switch, and Edit and Delete buttons; "Add schedule" adds one. Below
the list are the run limit and time zone, shared by all of them. v4 had a single schedule; v5
moves it into the list as the first entry. The logic is in
`libraries/HeaterProto/src/schedule_logic.h` (tested on the Mac); the board side (flash, time
zone, Splunk) is `heater_link/schedule.h`.

- **Days:** pick any days of the week. With no day picked it runs once, at the next start
  time, then switches itself off (it stays in the list, switched off).
- **Overlaps:** one scheduled run at a time. A schedule that comes due during a scheduled run
  joins it, extending the run to that schedule's end if that's later. So 07:00 for 1 h plus
  08:00 for 1 h is one run, 07:00 to 09:00.
- **Editing, switching off or deleting** a schedule doesn't end a run already in progress: it
  still stops at its end time (or press Stop).
- **Starting:** at the start time the board sends a start, through the same checks as the web
  button. It only starts a heater that is Off.
  - If the heater is already running, the start is skipped.
  - If the start can't be sent yet (no fresh heater report, another command in progress), it
    retries every 15 s.
  - It gives up 10 minutes after the start time. The same 10 minutes let a board that rebooted
    or was slow to get the time still catch the start.
  - Saving the schedule after today's start time means the first run is tomorrow.
- **Stopping:** when the duration is up, the board sends a stop. It repeats the stop every minute
  until the heater reports stopping or off, for up to 15 minutes.
  - **The schedule stops only runs it started.** If the heater is stopped during a scheduled
    run (from the display, the fob or the web page) or faults, the scheduled run is over. A
    later manual start isn't stopped by the schedule.
  - The end time is kept in flash, so a reboot or update mid-run still ends the run on time.
- **Run limit (default 4 h, or Off):** applies to every run, however it was started (display,
  fob, web, schedule). Once the heater has been seen running that long without a break, the
  board stops it.
  - It counts from when this board first saw the heater running, so a reboot restarts the count.
  - It needs no clock. A schedule can't run longer than the limit (the page refuses either
    change).
- **Clock:** the time comes from NTP (`NTP_HOST`) once Wi-Fi is up. The time zone is a POSIX TZ
  string, picked on the page (US zones and UTC; default UTC); daylight saving is handled.
  - Until the board has the time (no Wi-Fi since boot), scheduled starts don't happen and the
    page says "Board clock not set". the first board has no RTC.
- **Updates:** a Gitea update waits while a scheduled run is in progress or a start is due in
  the next 10 minutes.
- **Logged** to Splunk as `diesel_heater:command`:
  - `kind=schedule` events: schedule added, changed or deleted, start sent or skipped, run
    extended, finished or ended early, run limit reached;
  - the commands themselves, with `origin=schedule` or `origin="run limit"`.
- **Settings** are in flash (NVS namespace `sched`: the list as one blob, plus the run limit,
  time zone and any run in progress), set from the web page:
  - `POST /api/schedule?i=-1&en=1&h=7&m=0&dur=60&days=127` adds one (`i=-1`) or replaces
    number `i` (from 0). `days` bit 0 = Sunday; 0 = once.
  - `POST /api/schedule/delete?i=N`
  - `POST /api/schedule/settings?cap=240&tz=...` (run limit in minutes, 0 = off)
  - `/api/status` reports them under `sched` (the list under `sched.list`).

**The display's clock can't be set by the ESP32.** The blue-wire protocol carries no time in
either direction: the display keeps its own clock (32.768 kHz crystal) and only its buttons set
it, so it resets whenever the heater loses power. Ways round it, none done:
- **ESP32 presses the display's buttons** through optocouplers across the button pads, and steps
  through the clock menu after power-up. Needs the display opened and soldered, and a missed
  press leaves it in an unknown menu.
- **Keep the display powered** with a small backup supply. Untested; needs the display's power
  circuit traced.
- **Don't use it:** the web page's schedule and board time replace the display's timer and clock.

**The board's LED** (from v6) shows the heater: half brightness while it's starting or running,
a quarter while it's stopping or cooling down, off when it's off or not reporting. The DevKit's
blue LED (GPIO2) dims by PWM; the Super Mini's RGB LED shows orange. Up to v5 the DevKit's LED
flickered once per frame.

**What's new** (from v7): a button under the firmware line on the web page shows
`CHANGELOG.md`, built into the firmware (`GET /changelog`). It lists the versions up to the one
the board runs; a newer release's changes are in its notes on Gitea.

## A second heater (from v8)

Every heater board runs the same firmware and the same Gitea releases. What differs is kept in
each board's own flash and set on its page ("This heater and Wi-Fi" card):
- **Name** (default "Diesel heater"): the page heading, the browser tab, and a `heater_name`
  field on every Splunk event. NVS `cfg/name`.
- **Web address** (default `heater`, i.e. http://heater.local/): give the second board its own,
  e.g. `heater-2`, or the two clash. It takes effect at once, no restart. Push OTA from the
  Mac uses it too: `./build.sh link --mitm --ota heater-2.local`. NVS `cfg/mdns`.
- Already different per board without setting anything: the Splunk `host`
  (`heater-<last 3 MAC bytes>`) and the fallback network's name.

Setting one up:
1. Flash the board once over USB, on the bench, not wired to anything:
   `./build.sh link --mitm --upload /dev/cu.usbserial-0001` (DevKit) or
   `./build.sh link --mitm --s3 --upload /dev/cu.usbmodem*` (Super Mini). A dev build like this
   also writes `home_config.h`'s Wi-Fi, Splunk token and OTA password into its flash. Without
   it, a release image works too: set the Wi-Fi from the fallback network's page.
2. Open its page (http://heater.local/ while the other board isn't on that name, or its IP,
   which the serial monitor prints) and set its name and web address.
3. Bench test it with `bus_sim --split`, then wire it as in the wiring diagram.
4. From then on it updates from Gitea like the first board (from v5 it asks first).

## Updates: Gitea releases (main way) and push OTA (quick tests)

heater_link uses the `min_spiffs` layout: two 1.9 MB app slots, about 61% used. USB, push-OTA and
release builds all use it (`build.sh` sets it). A board still on the old default layout needs
one USB flash first; the first board was moved on 2026-12-14.

**Settings live in the board, not the firmware.** A build made with `heater_link/home_config.h`
(any USB or `--ota` build from the Mac) writes the Wi-Fi name and password, NTP and Splunk
settings, and OTA password into the board's flash (NVS "cfg") at boot. `--release` builds are
compiled without that file and read the flash, so published images hold no secrets.
`tools/check_no_secrets.py` checks an image; `release.sh` runs it on every image.

### Gitea releases (the board asks first, or updates itself)

The board asks Gitea (`your-user/diesel-heater`, anonymous read) for releases tagged
`heater-v<N>`.
- **When it checks:** 2 minutes after boot, then every 6 hours. Also on demand: "Check for
  update" on the web page, or `U` on serial.
- **When it installs** (from v5): only when asked. A newer release shows on the web page as
  "Update available: vN" with an **Install** button (it asks to confirm). "Check for update"
  only looks.
  - **"Install updates automatically"** (checkbox under the firmware line, off by default,
    kept in flash as NVS `upd/auto`): the 6-hourly check then installs a newer release by itself.
  - Either way, only if N is higher than `FW_VERSION` (`heater_link/version.h`), the heater is
    off, no command is in progress, and no scheduled run is due or running.
  - Serial `U` checks and installs.
  - Up to v4, every check installed straight away.
- **What it installs:** the release's `heater_link_<mode>.bin` for its own mode (listen, tap
  or mitm). It writes it to the other slot and reboots.

To release:
1. Bump `FW_VERSION` in `heater_link/version.h`, and add a `## vN (date)` section to
   `CHANGELOG.md`: one `- ` line per change, in plain words.
2. Build once (`build.sh` regenerates `heater_link/changelog.h` from it), then commit and push.
3. From the repo root, run `tools/release.sh`. It checks the changelog has a section for this
   version, builds the six release images (ESP32 and S3, three modes each), checks them for
   secrets, and creates release `heater-v<N>` with the images attached and that version's
   changelog section as its notes.
   - It logs in with `GITEA_TOKEN` if set, otherwise the Gitea login git already uses
     (keychain). Neither is printed.
   - `DRY_RUN=1 tools/release.sh` builds and checks only.

**Rollback** (the bootloader has app rollback enabled):
- A newly installed image, from Gitea or push OTA, is on probation: the web page says "just
  installed, being checked", with a line explaining it.
- It's kept once it has run 60 s with Wi-Fi up.
- If it crashes or reboots before that, the bootloader goes back to the previous image by
  itself.
- If it runs but gets no Wi-Fi within 5 minutes, it rolls itself back.
- A Gitea release that got rolled back is remembered on the board and **not installed again**.
  To fix it, publish a higher version.
- Each step is logged to Splunk: sourcetype `diesel_heater:command`, `kind=update`.

Tested 2026-12-14:
- **heater-v2 from Gitea:** downloaded, installed and rebooted in about 10 s. But it skipped
  probation: the rollback hook was declared as C++, so the core's C default overrode it. Fixed
  in v3 with `extern "C"`.
- **v3 pushed by OTA:** on probation for 60 s, then confirmed.
- **Crash test:** a `CRASH_TEST` build, which reboots 3 s after starting, was pushed. The
  bootloader marked it ABORTED and went back to v3 by itself.

Check a board's state record with
`esptool read-flash 0xe000 0x2000 otadata.bin`. This resets the board, so only do it with the
heater off.

### Push OTA from the Mac (quick tests)

```bash
./build.sh link --mitm --ota
```

(`--ota 192.168.1.50` if `heater.local` doesn't resolve.)

- **What it sends:** a dev build (with `home_config.h`) over Wi-Fi via ArduinoOTA on port 3232,
  protected by `OTA_PASSWORD` from `home_config.h` (generated 2026-12-14, never printed).
  `tools/splunk_setup.py` keeps that password when it rewrites the file.
- **Probation:** the image goes on probation like a release.

**Both kinds only while the heater is off** (or not reporting at all). Taking an update and
rebooting pauses the link for ~30 s, which a running heater would treat as a lost controller
(E-08). While it runs, push uploads get no answer, and Gitea updates wait.

## bus_sim: bench simulator

Plays the display and the heater on one bus, so `heater_link --tx` can be tested on the desk:
- **As the display:** a frame every 312 ms, with the real display's settings.
- **As the heater:** answers every controller frame ~45 ms later, its own and anyone else's,
  from `heater_model.h`:
  - timings from the 2026-12-11 run (preheat 161 s, heating up 112 s, post glow 150 s, cooldown
    to 64 °C)
  - the 1.7 Hz floor and the level-to-pump mapping
  - thermostat behaviour
  - E-08 and shutdown if no controller frame arrives for 10 s

**Board:** the ESP32-S3 Super Mini (`./build.sh sim`), or any original ESP32 (`./build.sh sim --esp32`).

**Split mode (`--split`)** puts the display and the heater on separate wires, like the cut blue
wire, so `heater_link --mitm` can sit in between:
- The simulated heater answers only what arrives on the heater wire.
- The simulated display reports what it gets back:
  - "display now shows: Running" when it gets an answer
  - "display got no reply" when it doesn't, where a real display would show a link fault

| Sim | Heater wire | Display wire |
|---|---|---|
| S3 | GPIO4 | GPIO5 |
| Original ESP32 | GPIO16 | GPIO17 |

**Bench wiring:** no heater, 3.3 V bus.

```
 bus_sim bus pin (S3: GPIO4) ──┬── heater_link GPIO16
                               │
                              10k ── 3V3 (either board)
 GND ─────────────────────────────── GND
```

Split mode: sim GPIO4 to heater_link GPIO16 and sim GPIO5 to heater_link GPIO4, each wire with
its own 10k pull-up to 3V3, plus GND to GND.

Unplug the first board from the heater's controller first. On the bench both boards can sit on the
Mac's USB, since nothing is connected to the heater.

**Keys** (serial monitor, 115200):

| Key | Action |
|---|---|
| `s` / `x` | the display sends start / stop (like pressing its button) |
| `+` / `-` | level |
| `m` | thermostat / fixed mode |
| `[` / `]` | room temperature |
| `d` | display frames on/off (off: test the E-08 lost-link shutdown) |
| `f` | time x1 / x10, to get through preheat and cooldown quickly |
| `q` | print every reply |
| `?` | status |

Lines like "foreign controller frame: cmd=START" show heater_link's commands arriving.

**Bench test, man in the middle** (`heater_link --mitm`, `bus_sim --split`):
1. Start both boards. Within a second the sim should print "display now shows: Off", and the
   web page should show Off with "Display: connected".
2. `s` on the sim: the display presses start. The sim should log "controller frame from
   heater_link: cmd=START", and the heater preheats. `f` for 10× speed.
3. On the web page, − and + change the level. The sim's heater log shows the new `set=`, and the
   pump rate follows once running.
4. `+` on the sim: the display's own level changes, and the web level is cleared.
5. Stop from the web page: post glow, cooldown, off. The display follows.
6. `d` on the sim: display frames stop. heater_link keeps the heater talking, and the web page
   says "Display: not heard from".
7. Unplug the heater wire (GPIO4 on the sim) while running: heater_link stops answering the
   display ("display got no reply"), and the sim's heater shuts down with E-08 after 10 s.

**Bench test, tap** (`heater_link --tap`, `bus_sim`):
1. Start both boards. heater_link's monitor or web page should show the simulated heater Off.
2. Press Start on the web page. The sim should log the foreign START, and the heater should go
   through preheat. Use `f` on the sim to speed it up.
3. Press Stop. Post glow, then cooldown, then Off.
4. Try Start while it's running, and Stop while it's off: both refused, with the reason.

## Native tests

```bash
cd firmware/test && for t in test_blue_wire test_heater_model test_schedule; do c++ -std=c++17 -Wall -I ../libraries/HeaterProto/src $t.cpp -o /tmp/$t && /tmp/$t | tail -1; done
```

- **`test_blue_wire`:** checks the CRC against all eight distinct frames in Ray Jones's table.
  One row in his doc prints `0D 13` where the CRC is `6D 13`: a typo, since every other row
  matches. It also checks that the stream parser finds frames among noise and a corrupted
  frame.
- **`test_heater_model`:** checks the start and stop frames built from the real display frame,
  and that the model follows a run like the real one:
  - start acknowledged
  - preheat, ignition, running
  - level 8 near 1.7 Hz, level 35 near 5.4 Hz
  - stop goes to post glow, cooldown, off
  - start or stop in the wrong state ignored
  - E-08 when the controller goes quiet
- **`test_schedule`:** start and stop times (days of the week, one-offs, daylight saving), late
  starts after a reboot, a start skipped when the heater is already on, a manual stop or restart
  during a scheduled run, retries, a stop after a reboot mid-run, no clock, and the run limit.
