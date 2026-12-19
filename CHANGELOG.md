# Heater firmware changes

What changed in each firmware version, newest first. The board's web page shows this list
("What's new"), and each Gitea release's notes carry its own section.

Format, kept simple so the firmware can show it: a `## vN (date)` line per version, then one
`- ` line per change. `tools/gen_changelog.py` turns it into `firmware/heater_link/changelog.h`
(build.sh runs it).

## v11 (2026-12-18)
- Logging and time server can be set on the page (More, "Logging and time"): the Splunk HTTP Event Collector's address, port and token, and the time server. Before, only a build with home_config.h could set them, so a board on a published release had no way to turn logging on. The token is never shown back; "Turn logging off" removes it.
- Optional password for the controls (More, "Password for the controls"), off to start with. With it on, anything that changes the heater or the board needs a login on the page; readings stay visible to everyone. A login lasts until 15 minutes after the last control used. Devices on an allowlist (by IP address, e.g. a wall tablet) don't need it. The heater's own display and remote always work.
- Forgot the password? Hold the board's BOOT button for 5 seconds (or key P on USB serial) to turn it off.
- Wrong passwords: after 5 in a row, logins wait 30 seconds, doubling up to 15 minutes.
- The board refuses control requests sent from other websites through your browser, and the page tells browsers not to show it inside other sites.
- Optional signed updates: make a key with tools/update_key.py and build with it, and the board installs only updates signed with your key (releases and pushes from your computer alike). Off unless you set it up.

## v10 (2026-12-18)
- Updates: the board missed the newest release once Gitea's list got long (v8 said "latest heater-v7" when v8 was out). It now reads the list a piece at a time, so the number of releases doesn't matter.
- Updates: the board only checks Gitea while the heater is off, so a slow Gitea can't pause the link to a running heater.
- New page layout, like a home thermostat: the room temperature on a dial, + and − to set the temperature to keep (72 °F ± 2 °F to start with), and one Turn on / Turn off button with how long to run (12 hours to start with, up to 3 days).
- "Just run": turns the heater on for a set time (2 hours to start with, up to 12) without the thermostat. It's the only choice when the display is in power-level mode.
- The separate "Hold a temperature" card is gone: the home screen's thermostat does that job. Schedules can still keep a temperature.
- Schedule, History and More are tabs at the bottom. More has the heater details (and the power level, for power-level mode), settings (including the thermostat's range), firmware, Wi-Fi, restart and the event log.
- Restart the board from the page (More), only while the heater is off.
- Directions for putting the display in thermostat mode (press Settings and Up together), which the thermostat needs: it's the only way the display sends its room temperature.
- Schedules: a plain schedule that comes due while the thermostat has the heater off now starts the heater (before, it ended the session without starting).
- A display setting changed within 10 s of the last one is now saved too (before, it could be lost at the next power cut).
- Fixed a spurious "no report from the heater" line in the event log after loading the History graphs.
- ESP32-S3: the boot message names the right display-side pin (GPIO5).

## v9 (2026-12-15)
- Stop on the web page can always be pressed unless the heater reports it is already off or stopping. Before, it was greyed out when heater reports were stale or another command was in progress.
- Changing the Wi-Fi network from the page no longer leaves the page stuck on "Board not reachable".
- Splunk: a heater reply that can't be read no longer counts as a change, so the board sends far fewer events (it was sending one on about every other exchange).
- Splunk: events waiting to be sent are limited to 40 KB, and the once-a-second readings aren't kept while Wi-Fi is down, so a Splunk or Wi-Fi outage can't use up the board's memory.
- Updates: a download that fails no longer makes the board refuse that version after its next restart.

## v8 (2026-12-15)
- Each heater has its own name (shown at the top of the page and in the browser tab) and its own web address (name.local), set on the page under Wi-Fi. Same firmware for every heater.
- Splunk events carry the heater's name.

## v7 (2026-12-15)
- Hold a temperature: runs at least 10 minutes each time (was 20) and stays off at least 5 minutes (was 15). The heater still finishes its own cooldown before it can restart.
- Hold a temperature: restarts with as little as 10 minutes of the hold left (was 20).
- "What's new": this list, on the web page.
- Release notes on Gitea now list each version's changes.

## v6 (2026-12-15)
- Runs on an ESP32-S3 Super Mini as well as the ESP32 DevKit (heater side GPIO4, display side GPIO5).
- The board's LED shows the heater: half brightness while starting or running, a quarter while cooling down, off when off.
- Wiring diagram in the docs.

## v5 (2026-12-14)
- Schedules are a list (up to 8), each with Edit, Delete and an on/off switch.
- Hold a temperature, on a schedule or right now, using the display's own sensor (display in thermostat mode).
- Low-battery cutout: no start below a set voltage (11.5 V by default). Stopping is always allowed.
- History graphs: the last 24 hours of temperatures, fan, pump and battery.
- Event log at the bottom of the page.
- Fallback Wi-Fi: if home Wi-Fi is gone for a minute, the board starts its own network (page at 192.168.4.1). The Wi-Fi network can be changed from the page.
- Updates ask before installing, with an optional "install automatically".
- Fix: a level set on the page is no longer sent as the thermostat setpoint after the display switches to thermostat mode.

## v4 (2026-12-14)
- Schedule: start time, how long, which days.
- Run limit: any run is stopped after 4 hours (adjustable, or off).

## v3 (2026-12-14)
- Fix: a new firmware that crashes is now rolled back automatically, and not installed again.

## v2 (2026-12-14)
- First update delivered from Gitea.

## v1 (2026-12-14)
- Man in the middle between the display and the heater: start, stop and level from the web page, Splunk logging, updates over Wi-Fi.
