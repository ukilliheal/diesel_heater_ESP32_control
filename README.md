# Diesel heater: ESP32 control

An ESP32 sits between a Chinese diesel air heater (HCALORY 8 kW) and its LCD display, on the
heater's "blue wire". The display and its key fob keep working as before, and the ESP32 adds a
web page that works like a home thermostat, plus schedules, graphs and logging, and updates
itself over Wi-Fi.

<p align="center"><img src="docs/web-mobile-dark.png" width="320" alt="The heater's web page on a phone in dark mode: room temperature 70 degrees on a dial, keep the room at 72 plus or minus 2 with minus and plus buttons, Running, heating to 74 until 21:30, a Turn off button, and chips for battery, fuel pump, fan and heat exchanger"></p>

**Status:** in daily use on one heater (an ESP32 DevKit V1 as the man in the middle) since
December 2026; an ESP32-S3 Super Mini build is in progress. Notes below are the original
research and bench log, kept as written.

## How it's wired

![Man-in-the-middle wiring: display, heater, BSS138 level converter, ESP32](docs/wiring-mitm.svg)

- **The blue (data) wire is cut** at the display end, and the ESP32 sits in the middle: to the
  heater it is the controller, to the display it is the heater. Red (+5 V) and black (ground)
  stay joined.
- **A BSS138 level converter** sits between the 5 V blue wire and the 3.3 V ESP32: channel 1 to
  the heater side, channel 2 to the display side.
- **Pins:** DevKit V1 GPIO16 (heater) and GPIO4 (display); ESP32-S3 Super Mini GPIO4 and GPIO5.
- **Power the ESP32 from USB:** a phone charger or a 12 V USB adapter. Never from the Mac while
  it's wired to the heater (ground loop), and never from the heater's red 5 V.
- More: the wiring table, bring-up order and how to make the cut reversible are in
  [firmware/README.md](firmware/README.md) ("heater_link: man in the middle").

## What it does

On the heater's web page (http://heater.local/ for the first board, or its IP; each board can have its
own name and address):
- **Status:** run state, faults, heat exchanger, battery, fuel pump, fan, glow plug.
- **Start and stop**, and the level in fixed-power mode. The display's and the key fob's own
  start and stop still work: the ESP32 passes them on.
- **Schedules:** up to 8, each with a start time, duration and days (or once).
- **Hold a temperature,** on a schedule or right now: it stops the heater at the top of a range
  and restarts it at the bottom, using the display's own temperature sensor (display in
  thermostat mode).
- **Safety limits:** a run limit for any run (4 h by default) and a low-battery cutout for starts
  (11.5 V by default). A stop is never refused.
- **History graphs** (24 h) and an **event log.**
- **Wi-Fi:** if home Wi-Fi is gone for a minute, the board starts its own network (page at
  http://192.168.4.1/). The network can be changed from the page.
- **Updates** from Gitea releases, installed only while the heater is off, after asking (or
  automatically, if ticked). A firmware that fails is rolled back by itself.
- **"What's new":** the [changelog](CHANGELOG.md), on the page.

Everything is also logged to Splunk (index `diesel_heater`, dashboard "Diesel Heater Live").

## Where things are

| | |
|---|---|
| [firmware/README.md](firmware/README.md) | Wiring, building and flashing, every feature in detail, updates, bench test, a second heater |
| [CHANGELOG.md](CHANGELOG.md) | What changed in each firmware version |
| [docs/wiring-mitm.svg](docs/wiring-mitm.svg) | The wiring diagram above |
| `firmware/heater_link/` | The firmware |
| `firmware/bus_sim/` | Bench simulator of the display and the heater |
| `firmware/libraries/HeaterProto/`, `firmware/test/` | Protocol and schedule code, with tests that run on the Mac |
| `tools/` | Release script, capture and analysis tools, Splunk setup |

**Safety, in short:** the heater's own control board does all the safety shutdowns. Never cut the
heater's 12 V while it runs or cools down; update or reflash the ESP32 only while the heater is
off; and keep the settings bytes the display sends (they end up in the heater's memory). Details
in [firmware/README.md](firmware/README.md).

# Research and findings

What follows is the research done before and while building this (2026-12-10 to 12-14): the
heater, the protocol, measurements from the first runs, and the original plans. Some of it is
superseded by what was built; the sections say so.

## The heater

HCALORY 12V 8 kW all-in-one, "Remote Control Digital Monitor", sold on Amazon. It comes with a wired LCD controller and a 433 MHz key-fob remote, and
the listing doesn't mention Bluetooth.

**Controller teardown (photo, 2026-12-10):**
- **Wiring:** 3 wires (red, blue, black) to 3 pads at the board's lower right edge.
- **Transistors:** two SOT-23 parts by the cable, marked `1P` and `2F`. These are likely an
  MMBT2222A NPN and an MMBT2907A PNP: the NPN/PNP half-duplex circuit Ray Jones described,
  which strongly suggests the classic blue-wire protocol. **Not yet confirmed on the wire.**
- **Main chip:** an LQFP-64 microcontroller (markings not readable), next to a crystal that is
  probably a 32.768 kHz clock crystal.
- **433 MHz receiver:** an SOP-8 chip marked `590R` with its own crystal. This is likely a
  SYN590R OOK receiver, so **the key fob is received by the LCD controller, not the heater.**
  Replacing the LCD loses the fob unless the ESP32 gets its own 433 MHz receiver module.
- **Display:** a segment LCD.

**Protocol confirmed (2026-12-11): classic blue wire.** Frames start `76 16` (LCD controller),
24 + 24 bytes, CRC-16/MODBUS, 25000 baud. Captured with the sniffer and logged to Splunk (index
`diesel_heater`, dashboard "Diesel Heater Live").

Still unknown:
- Which ECU board is inside the heater: chip markings, and whether it has a large inductor.

## Findings from the first runs (2026-12-11)

Two runs:
- **Run 1** (15:25): over USB. Only the start was recorded, because the USB link died
  (see the ground loop note in firmware/README.md).
- **Run 2** (16:15 to 16:38): over Wi-Fi to Splunk. A full run from cold:
  - level 8, then up to 35
  - back down to 8
  - thermostat mode, with set temperatures from 8 to 30 °C
  - stop and cooldown

  No faults.

**Controller settings** (sent in every frame, unchanged throughout):

| Setting | Value |
|---|---|
| Pump | 1.0-5.4 Hz |
| Fan | 1350-4300 rpm |
| System | 12.0 V |
| Fan sensor | SN-1 |
| Temperature limits | 8-35 °C |
| Glow plug power | PF-5 |
| Altitude | 200 m (barometric) |

Bytes 18-19 are `EB 47`, the "new blue LCD" value in Ray's doc.

**Timing:**
- The controller sends every **~312 ms** (Ray's LCD: ~800 ms).
- The heater replies **~45 ms** after the controller's frame ends (Ray: ~5 ms).

**Start sequence, from cold (hx 32 °C):**

| t | Event |
|---|---|
| 0 | START (`A0`) sent once. The heater acknowledges in the same exchange (state 1). |
| +5 s | Glow preheat (state 2). The fan kicks to ~2700 rpm, then holds ~1330. Glow plug voltage ramps 0.3 to ~6.7 V while current climbs to ~7.1 A. The battery sags 14.0 to 12.7 V. |
| ~+80 s | The fuel pump starts at about 1.0-1.2 Hz, still in state 2. |
| +2:46 | Ignited (state 4) at hx 51 °C. Full power (5.3 Hz / 4300 rpm) whatever the level setting. |
| +4:38 | Running (state 5) at hx 133 °C. Glow plug off. The level setting now applies. |

**Stop sequence:**

| t | Event |
|---|---|
| 0 | STOP (`05`) sent once, at hx 228 °C. Straight to state 7: the pump stops, and the glow plug gets ~0.3 V / 0.95 A (post-glow to burn off residue). |
| +2:30 | Cooldown (state 8). The fan runs up to ~2900 rpm, hx 130 °C. |
| +4:46 | Off (state 0) at hx 64 °C. The fan is still spinning down at that point. |

**Level to pump rate (fixed-Hz mode).** The heater reports its target in Rx byte 19:

| Level | 8 | 10 | 15 | 20 | 25 | 30 | 35 |
|---|---|---|---|---|---|---|---|
| Target Hz | 1.7 | 1.9 | 2.6 | 3.3 | 4.0 | 4.7 | 5.4 |

- **Target = 1.7 + (level - 8) / 27 × (5.4 - 1.7).** Ray's formula has the controller's pump
  minimum (1.0 Hz) in place of 1.7, so this heater's ECU uses **1.7 Hz as its floor**.
- **The lowest pump rate seen while running was 1.7 Hz** (~1920 rpm fan), never the 1.0 Hz the
  controller sends. So the low-heat goal needs the ECU's own floor lowered (perhaps via the 1688
  menu's save, which writes EEPROM), or stop/start cycling. Test before relying on it.
- **The pump slews about 0.1 Hz per second toward the target.** Level changes take ~30-40 s to
  settle.
- **Fan tracks pump** (while running), roughly linearly: 1.7 Hz ≈ 1920 rpm, 3.0 ≈ 2600-2900,
  5.4 ≈ 4300.

**Thermostat mode (Tx byte 13 = `32`):**
- The controller sends its own room temperature in Tx byte 3 (23 °C here) and the setpoint in
  byte 4.
- In this mode, Rx byte 19 echoes the setpoint (×0.1) instead of a pump rate.
- Behaviour matched Ray's description: room below setpoint means full power (5.4 Hz), room
  above means minimum (1.7 Hz).
- In fixed-Hz mode, Tx byte 3 is sent as 0.

**Other bytes:**
- Rx byte 18 = `C8` (200) throughout. It equals the altitude's low byte, so it's probably an
  echo (Ray saw 00).
- Rx bytes 20-21 = `64 00` always. Used to tell heater frames from controller frames.

**Peak values:**

| Measurement | Value |
|---|---|
| Heat exchanger, at level 35 | 243 °C (469 °F) |
| Supply under glow | 12.7 V |
| Supply when running | 13.5-13.9 V (battery on a charger) |

**Signal quality:**
- During glow preheat and ignition, ~1 in 5 heater replies reached the sniffer corrupted. That's
  noise from the glow plug's switching, picked up by the 100k tap. Running: ~1 in 40. Idle:
  ~0.
- Harmless for logging. The sniffer now classifies frames by content, after timing misfiled
  replies (fixed 2026-12-11).
- Before the ESP32 transmits, make the tap stiffer: lower-value divider, or a small capacitor.

## How these heaters work

- **The heater's own board (the ECU) does all the real work.** It runs the glow plug, fuel
  pump and fan, the start and stop sequence, and the safety cut-outs: overheat, flame-out,
  low voltage.
- **The controller only sets things.** It sends commands and settings and shows status. An
  ESP32 in the controller's place never drives the burner directly, so the heater's own
  safety logic stays in charge.
- **The original (2018) design** wires the controller with three wires: red +5 V (from the
  heater), black 0 V and blue data. The 5 V comes from the heater. **12 V on those pins
  destroys the controller.**
- **Each exchange:** the controller sends a 24-byte frame every ~300 ms (rotary) or ~800 ms
  (LCD), and the heater answers with 24 bytes about 5 ms later. The heater never transmits
  on its own.

## Protocol families (the first thing to establish)

The plugs look alike across brands, but the protocols differ:

| Family | Physical | How to recognise it | ESP32 support |
|---|---|---|---|
| **Classic "blue wire"** (Ray Jones) | 5 V, 25000 baud 8N1, single wire, half duplex | 24-byte frames starting `76 16` (LCD) or `78 16` (rotary), CRC-16/MODBUS | Well documented: Afterburner, OpenBurner, ESPHome component |
| Vevor UART | ~5 V, 4800 baud, inverted, frames start `AA` | logic analyser | zatakon/esphome-vevor-heater |
| Vevor 2400 baud | 2400 baud, frames start `A8` | logic analyser | partial |
| "PWM" pulse code | slow pulse code, ~12 ms bits | logic analyser; reported on an 8 kW unit with a blue LCD, ZM8001, Sunster 8 kW | kellerman (not published) |
| Hcalory / AirHeater BLE | Bluetooth LE, service FFF0 or BD39 | only on models with an app | AirHeater-BLE, hcalory-ble |

Afterburner's compatibility guide gives these **bad signs**:
- aqua-blue digits
- a controller that beeps or talks
- always starts at H3
- only H1-H5
- no timer
- more than 3 wires
- an ECU marked STM32 or CCFN
- the HCALORY/Maxpeedingrods *Bluetooth* models

It gives these **good signs**:
- red digits
- the 1688 PIN menu
- a clock that starts at 00:00
- a round connector
- a large inductor on the ECU

"The ultimate proof is always the ECU." HCALORY isn't listed either way for non-Bluetooth units.

## Classic blue-wire protocol (from Ray Jones, Rev 9)

Physical layer:
- 25000 baud, 8N1, LSB first, 5 V logic.
- The controller drives the line through an NPN and listens through a PNP, gated by a TX-enable
  pin. The heater only answers.
- A gap over 100 ms marks the start of a new exchange: 24 bytes out, then 24 bytes back.
- CRC is CRC-16/MODBUS (init 0xFFFF, poly 0xA001 reflected) over bytes 0-21, stored
  big-endian in bytes 22-23.

**Controller to heater:**

| Byte | Meaning |
|---|---|
| 0 | `76` LCD/LED, `78` rotary (with `78` the heater ignores bytes 5-11) |
| 1 | `16` (length 22) |
| 2 | command: `00` none, `A0` start, `05` stop (one frame only) |
| 3 | measured room temperature, °C (the controller's own thermistor) |
| 4 | set temperature, °C (8-35); 0 in fixed-Hz mode |
| 5 / 6 | pump min / max, 0.1 Hz |
| 7-8 / 9-10 | fan min / max RPM (16-bit) |
| 11 | operating voltage, 0.1 V (`78` = 12 V, `F0` = 24 V) |
| 12 | fan sensor count (1 or 2) |
| 13 | `32` thermostat, `CD` fixed Hz |
| 14 / 15 | temperature limits (`08` / `23`) |
| 16 | glow plug power (1-6) |
| 17 | `5A` = prime pump |
| 18-19 | unknown |
| 20-21 | altitude, m |
| 22-23 | CRC |

**Heater to controller:**

| Byte | Meaning |
|---|---|
| 0-1 | `76 16` |
| 2 | run state: 0 off, 1 start ack, 2 glow pre-heat, 3 failed ignition retry, 4 ignited/heating up, 5 running, 6 stop ack, 7 stopping (post glow), 8 cooldown |
| 3 | 0 idle, 1 running, 2+ = error (display code + 1) |
| 4-5 | supply voltage, 0.1 V (Ray: reads ~0.6 V low; this heater reads ~0.25 V **high**: 13.3 V reported, 13.05 V on a multimeter, 2026-12-14) |
| 6-7 | fan RPM |
| 8-9 | fan voltage, 0.1 V |
| 10-11 | heat exchanger temperature, °C |
| 12-13 | glow plug voltage, 0.1 V |
| 14-15 | glow plug current, 10 mA |
| 16 | actual pump frequency, 0.1 Hz |
| 17 | error: 0 none, 1 started OK, 2 low V, 3 high V, 4 glow plug, 5 pump, 6 overheat, 7 motor, 8 comms lost, 9 flame out, 10 temp sensor (+ 11-13 per ESPHome: ignition failed, first attempt failed, excess fuel) |
| 19 | fixed-mode pump frequency, 0.1 Hz |
| 20 | `64` (100 °C run threshold?) |
| 22-23 | CRC |

Notes from the doc:
- In thermostat mode the heater runs at max until room temperature is set+1 °C, then drops to
  min until set-1 °C.
- The heater stores the min/max mixture and voltage settings in EEPROM, taken from whatever an
  LCD controller sends. **A custom controller must send sane values in bytes 5-11, or it
  re-tunes the heater.**

## Ways in

| | How | Effort | What it gets | Risk |
|---|---|---|---|---|
| **A. 433 MHz remote** | ESP32 + CC1101 pretending to be the key fob | low, no wiring into the heater | on/off, up/down, mode; status only on some 2-way remotes | works only if our fob's protocol is known; DieselHeaterRF has many "never paired" reports; simple fobs can be cloned for on/off (Sonoff RF Bridge-style) |
| **B. Blue wire, alongside the stock controller** | ESP32 listens on the blue wire and injects start/stop frames; stock LCD stays | medium | full telemetry (voltages, temps, glow plug, pump Hz, fan, errors), on/off, set temp, logging to Splunk, Wi-Fi/Home Assistant | needs the classic protocol; bus collisions must be avoided |
| **C. Replace the controller** | ESP32 + display becomes the controller (Afterburner-style) | medium-high | everything in B plus our own UI, timers, remote temperature sensor, mixture tuning | as B; must send correct settings bytes (see EEPROM note) |
| **D. Unknown protocol** | capture with a logic analyser or an ESP32 sniffer, then reverse-engineer | high | depends | open-ended |

**Recommended path:**

1. Identify: photos of the controller (front, back, connector), the wire count, and ideally
   the ECU board.
2. **Sniff, read-only**, with a spare DevKit V1 (built: see [firmware/README.md](firmware/README.md)). This is harmless to the heater:
   - Tap the blue wire through a divider (e.g. 10 kΩ series, 20 kΩ to GND, giving ~3.3 V) into
     a UART RX pin at 25000 baud, ground shared with the heater's black wire.
   - Also time the raw edges (RMT or a pulse-timing capture), so a non-25000 protocol still
     shows its bit timing.
   - Log the exchanges over USB.
3. If it's the classic protocol, go to B: read-only telemetry first, then injected on/off. Add
   a web UI, Home Assistant/MQTT and Splunk logging, then decide whether to go on to C (our
   own display).
4. If it isn't, the sniffer capture tells us which family it is: Vevor UART, PWM, or
   something new.

## Wanted features (2026-12-10)

*Original wish list. Built so far: scheduled on/off, temperature control (on/off holds with the
display's sensor), the web page, by man in the middle rather than replacing the controller.*

What each way in can do, assuming the classic blue-wire protocol:

| Feature | A. 433 MHz | B. Alongside stock LCD | C. Replace controller |
|---|---|---|---|
| Scheduled on/off | yes | yes | yes |
| Temperature control with our own sensor | crude: on/off only | weak: the stock LCD owns the room temperature and setpoint bytes | **yes**: we send our sensor's reading in Tx byte 3, or run our own power curve |
| Wi-Fi HTML page | control only, no status | yes, with full status | yes, with full status |
| Wi-Fi remote (second ESP) | yes | yes | yes |
| Fan-only mode | no | no | **not in the protocol** (see below) |
| Lower heat than stock | no | only via the stock 1688 menu | **yes** (see below) |

**Option C is the one that covers the list.** A and B fall short on temperature control and
low heat.

**Temperature control.** The heater's own thermostat is crude:
- It runs at max power until room temperature reaches setpoint + 1 °C, then at min power until
  setpoint - 1 °C.
- The room temperature it uses is the one the controller sends.

As the controller, we can either feed it a better sensor (placed where you sit), or switch the
heater to fixed-Hz mode and command power ourselves. In fixed-Hz mode the setpoint byte maps
linearly onto pump Hz between min and max; this is how Afterburner does it. Afterburner's
thermostat modes are worth copying:
- standard
- dead-band (adjustable hysteresis)
- linear Hz (power tapers off near the setpoint)
- stop/start
- frost mode (start below a threshold)
- cyclic (shut down if it overshoots even at minimum)

**Lower heat.** Minimum heat is set by min pump Hz (Tx byte 5) and min fan RPM (Tx bytes
7-8), which the heater stores. Ray's stock values were 1.6 Hz / 1680 RPM.
- **Going lower is possible, but with risk.** Too lean or too low gives carbon build-up,
  smoky exhaust and flame-outs (error 9).
- **Change it in 0.1 Hz steps, with the fan lowered to match,** and watch exhaust and
  heat-exchanger temperature at each step.
- **Below the stable minimum, the remaining option is stop/start cycling.** Each cycle costs
  glow plug wear and about 1 Ah of battery (Afterburner's rule of thumb), so it's for long
  gaps, not short ones.

**Fan-only mode.** The classic protocol has no ventilation command. Afterburner does it with a
hardware mod inside the heater: a relay that swaps the ECU's fan drive for a MOSFET driven by
the controller's PWM output. That's a later, optional step.

HCALORY's Bluetooth heaters do have a native ventilation mode (status `0x04`, command `A4`). So
if this heater turns out to use an HCALORY protocol rather than the classic one, fan-only may
come free. If the stock controller has a fan or ventilation mode, that's a strong hint.

## Proposed design (if the protocol is classic blue-wire)

*Original plan (2026-12-10), superseded: the ESP32 ended up between the display and the heater
(see "How it's wired" above), keeping the stock display and fob. The remote, room sensor and
RTC ideas are still open.*

```
             blue wire (5 V, 25000 baud)
 Heater ECU ─────────────────────────── Base ESP32 (replaces LCD)
   red 5V / black 0V                     ├─ 12V→5V buck from heater supply (not the red 5 V)
                                         ├─ RX: divider 5 V→3.3 V; TX: open-drain transistor
                                         ├─ room temperature sensor (DS18B20 on a lead)
                                         ├─ DS3231 RTC (schedules without Wi-Fi), NTP when online
                                         ├─ optional 0.91" OLED + buttons (local control)
                                         ├─ Wi-Fi: HTML page (home network, AP fallback)
                                         └─ ESP-NOW ──── Remote ESP32 (OLED, 3 buttons, LiPo,
                                                         optional own temperature sensor)
```

- **Base:** a spare DevKit V1 is enough; Bluetooth isn't needed.
- **ESP-NOW for the remote.** It needs no router. It does have to share the Wi-Fi channel when
  the base is also on home Wi-Fi.
- **The remote's sensor can be the thermostat sensor**, so the heater regulates the
  temperature where you are.
- **The firmware is a state machine that mirrors the heater's run state.** Every command
  checks the run state first: no start during cooldown, and the stop command always wins.
- **Develop on the bench with a heater simulator first.** One ESP32 answers on a fake blue wire
  the way the ECU does, so the web page, remote and thermostat logic can be built and tested
  before anything touches the heater.

## Safety

- The heater's ECU stays the safety authority. Never cut the heater's 12 V while it's running
  or cooling down (no relay on the supply); always stop it with the stop command and let it
  finish cooldown (run state 8 back to 0).
- Remote start means nobody is watching: a CO alarm where it's used, the exhaust routed
  outside, and a sensible run-time limit in our firmware.
- Don't power the ESP32 from the controller's 5 V line; the heater's logic supply isn't sized
  for Wi-Fi bursts. Use a separate 12 V to 5 V buck with a common ground.
- The ESP32 isn't 5 V tolerant: always use a divider or level shifter on the blue wire.
- Tuning bytes (pump Hz, fan RPM, voltage) end up in the heater's EEPROM. Copy the stock
  controller's values; don't invent them.

## Sources

- Ray Jones, *Hacking the Chinese Diesel Heater Communications Protocol*, Rev 9 (2018):
  https://gitlab.com/mrjones.id.au/bluetoothheater (Documentation/)
- Afterburner user manual and compatibility guide: http://mrjones.id.au/afterburner/
- https://www.experimental-engineering.co.uk/2019/07/20/afterburner-aftermarket-diesel-heater-controller-build/
- ESPHome blue-wire component: https://github.com/timmchugh11/Chinese-Diesel-Heater---ESPHome
- OpenBurner (TTGO T-Display controller): https://github.com/m0ivq/OpenBurner
- Vevor wired protocols: https://github.com/zatakon/esphome-vevor-heater
- Hcalory/AirHeater BLE: https://github.com/mSoftMS/AirHeater-BLE, https://github.com/evanfoster/hcalory-ble,
  https://github.com/Spettacolo83/homeassistant-diesel-heater
- 433 MHz (CC1101): https://github.com/jakkik/DieselHeaterRF
- HA forum threads: https://community.home-assistant.io/t/diesel-heater-control-in-home-assistant/644479,
  https://community.home-assistant.io/t/vevor-diesel-heater-control-development-in-progress/832159
