// Copy to home_config.h (same folder, gitignored) and fill in, or let tools/splunk_setup.py write
// it. With HOME_SSID or HEC_TOKEN empty the sniffer runs USB-only.
#pragma once
#define HOME_SSID ""             // home Wi-Fi name
#define HOME_PASS ""             // home Wi-Fi password
#define NTP_HOST "pool.ntp.org" // time server (Splunk events get the board's clock)
#define HEC_HOST "splunk.local" // Splunk HTTP Event Collector, plain HTTP
#define HEC_PORT 8088
#define HEC_TOKEN ""             // the diesel_heater HEC token (its default index: diesel_heater)
#define OTA_PASSWORD ""          // over-the-air update password; "" turns OTA off
