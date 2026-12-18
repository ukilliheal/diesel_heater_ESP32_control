// Wi-Fi + Splunk HTTP Event Collector output for the blue wire sniffer.
// Events queue in RAM; a background task posts them in batches (plain HTTP).
// Settings come from config.h (cfg::), loaded before begin().
#pragma once

#include <HTTPClient.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <sys/time.h>

#include <deque>

#include <blue_wire.h>

namespace hec {

// The queue is capped by bytes, not just by count: an exchange event is ~860 bytes, and the board
// has ~150 KB free. Oldest events are dropped beyond either limit. (Up to v8 the only limit was
// 600 events, ~500 KB: a Splunk or Wi-Fi outage could use up the board's memory.)
constexpr size_t kQueueMax = 600;
constexpr size_t kQueueMaxBytes = 40000;  // ~45 exchange events
constexpr int kBatchMax = 20;             // one post: up to ~17 KB
constexpr uint32_t kOffEveryMs = 30000;  // heater off and nothing changing: one event per 30 s
constexpr uint32_t kRunEveryMs = 1000;   // heater doing anything: one event per second

bool enabled = false, hecOn = false, fullRate = false, senderStarted = false;  // enabled: Wi-Fi on; hecOn: Splunk on
uint32_t sent = 0, failedPosts = 0, dropped = 0, lastPostMs = 0;
int lastCode = 0;
char host[24] = "heater-sniffer";
std::deque<String> queue;
size_t queueBytes = 0;  // total length of the queued events (guarded by lock, like queue)
SemaphoreHandle_t lock;

bool timeOk() {
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  return tv.tv_sec > 1700000000;
}

// HEC envelope: {"time":..,"host":..,"sourcetype":..,"event":{<fields>}}
String envelope(const char* sourcetype, const String& fields) {
  char head[160];
  struct timeval tv;
  gettimeofday(&tv, nullptr);
  if (timeOk())
    snprintf(head, sizeof head, "{\"time\":%lld.%03ld,\"host\":\"%s\",\"sourcetype\":\"%s\",\"event\":{",
             (long long)tv.tv_sec, (long)(tv.tv_usec / 1000), host, sourcetype);
  else  // no clock yet: Splunk stamps it on arrival
    snprintf(head, sizeof head, "{\"host\":\"%s\",\"sourcetype\":\"%s\",\"event\":{", host, sourcetype);
  return String(head) + "\"heater_name\":\"" + cfg::name + "\"," + fields + "}}";
}

void push(String ev) {
  if (!hecOn) return;
  if (!ev.length()) return;  // out of memory building it: nothing to send
  xSemaphoreTake(lock, portMAX_DELAY);
  while (!queue.empty() && (queue.size() >= kQueueMax || queueBytes + ev.length() > kQueueMaxBytes)) {
    queueBytes -= queue.front().length();
    queue.pop_front();
    dropped++;
  }
  queueBytes += ev.length();
  queue.push_back(std::move(ev));
  xSemaphoreGive(lock);
}

size_t queued() {
  xSemaphoreTake(lock, portMAX_DELAY);
  size_t n = queue.size();
  xSemaphoreGive(lock);
  return n;
}

String exchangeFields(const uint8_t* c, const uint8_t* h, uint32_t seq, const char* origin = "display") {
  char b[1000];
  int w = snprintf(b, sizeof b, "\"kind\":\"exchange\",\"seq\":%lu,\"uptime_ms\":%lu,\"origin\":\"%s\"", seq,
                   millis(), origin);
  char hex[80];
  if (c) {
    const char* cmd = c[2] == 0xA0 ? "start" : c[2] == 0x05 ? "stop" : c[2] == 0 ? "none" : "other";
    const char* mode = c[13] == 0x32 ? "thermostat" : c[13] == 0xCD ? "fixed_hz" : "other";
    bw::hexLine(c, hex, sizeof hex);
    w += snprintf(b + w, sizeof b - w,
                  ",\"ctl_type\":\"%s\",\"cmd\":\"%s\",\"cmd_byte\":%u,\"room_c\":%d,\"set\":%d,"
                  "\"mode\":\"%s\",\"pump_min_hz\":%.1f,\"pump_max_hz\":%.1f,\"fan_min_rpm\":%u,"
                  "\"fan_max_rpm\":%u,\"sys_v\":%.1f,\"fan_sensor\":%u,\"temp_min_c\":%d,"
                  "\"temp_max_c\":%d,\"glow_pf\":%u,\"prime\":%s,\"ctl_b18_19\":%u,\"alt_m\":%u,"
                  "\"ctl_hex\":\"%s\"",
                  c[0] == 0x76 ? "lcd" : c[0] == 0x78 ? "rotary" : "other", cmd, c[2], (int8_t)c[3],
                  (int8_t)c[4], mode, c[5] / 10.0, c[6] / 10.0, bw::u16(c, 7), bw::u16(c, 9),
                  c[11] / 10.0, c[12], (int8_t)c[14], (int8_t)c[15], c[16],
                  c[17] == 0x5A ? "true" : "false", bw::u16(c, 18), bw::u16(c, 20), hex);
  }
  if (h) {
    bw::hexLine(h, hex, sizeof hex);
    w += snprintf(b + w, sizeof b - w,
                  ",\"state\":%u,\"state_name\":\"%s\",\"err_state\":%u,\"err_code\":%u,"
                  "\"err_name\":\"%s\",\"supply_v\":%.1f,\"fan_rpm\":%u,\"fan_v\":%.1f,\"hx_c\":%d,"
                  "\"glow_v\":%.1f,\"glow_a\":%.2f,\"pump_hz\":%.1f,\"fixed_hz\":%.1f,"
                  "\"htr_b18\":%u,\"htr_b20\":%u,\"htr_b21\":%u,\"htr_hex\":\"%s\"",
                  h[2], bw::runStateName(h[2]), h[3], h[17], bw::errorName(h[17]), bw::u16(h, 4) / 10.0,
                  bw::u16(h, 6), bw::u16(h, 8) / 10.0, (int16_t)bw::u16(h, 10), bw::u16(h, 12) / 10.0,
                  bw::u16(h, 14) / 100.0, h[16] / 10.0, h[19] / 10.0, h[18], h[20], h[21], hex);
  }
  return String(b);
}

// Rate limit: anything that matters changing goes out at once; otherwise 1/s while the heater
// is doing something, 1 per 30 s while it's off. fullRate sends every exchange (~3/s).
uint8_t lastKey[16];
bool haveLastKey = false;
uint32_t lastExchangeMs = 0, seq = 0;

// origin: who sent the controller frame ("display", "link" for an injected command, "mitm").
// (Not "source": that name is one of Splunk's own fields.)
// force: send even if rate limiting would skip it (frames carrying a command).
void exchange(const uint8_t* c, const uint8_t* h, const char* origin, bool force) {
  seq++;
  if (!hecOn) return;
  // Wi-Fi down: the once-a-second exchange stream isn't queued (it would only push out the
  // command, schedule and update events, which are). The key isn't updated, so the first exchange
  // after Wi-Fi returns goes out as a change.
  if (WiFi.status() != WL_CONNECTED) return;
  // A missing side (a heater reply that couldn't be read, a controller frame lost to noise) keeps
  // that side's last known values: it is not a change. Up to v8 it counted as one, and with about
  // half the heater's replies unreadable that sent an event on every other exchange.
  uint8_t key[16] = {0};
  if (haveLastKey) memcpy(key, lastKey, sizeof key);
  if (c) {  // command, setpoint, mode, pump/fan limits, prime
    const int idx[] = {2, 4, 13, 5, 6, 7, 8, 9, 10, 17};
    for (int i = 0; i < 10; i++) key[i] = c[idx[i]];
  }
  if (h) {  // run state, error state, error code
    key[10] = h[2];
    key[11] = h[3];
    key[12] = h[17];
  }
  key[13] = force ? 4 : 0;
  uint32_t now = millis();
  bool changed = !haveLastKey || memcmp(key, lastKey, sizeof key) != 0;
  bool active = h && h[2] != 0;
  uint32_t every = active ? kRunEveryMs : kOffEveryMs;
  if (!(fullRate || force || changed || now - lastExchangeMs >= every)) return;
  memcpy(lastKey, key, sizeof key);
  haveLastKey = true;
  lastExchangeMs = now;
  push(envelope("diesel_heater:exchange", exchangeFields(c, h, seq, origin)));
}

void senderTask(void*) {
  WiFiClient client;
  HTTPClient http;
  http.setReuse(true);
  std::vector<String> batch;
  for (;;) {
    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    batch.clear();
    xSemaphoreTake(lock, portMAX_DELAY);
    while (!queue.empty() && (int)batch.size() < kBatchMax) {
      queueBytes -= queue.front().length();
      batch.push_back(std::move(queue.front()));
      queue.pop_front();
    }
    xSemaphoreGive(lock);
    if (batch.empty()) {
      vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    String body;
    for (auto& e : batch) body += e;
    // The page can change the server while this runs (other core): copy it under the lock.
    xSemaphoreTake(lock, portMAX_DELAY);
    String hHost = cfg::hecHost, hToken = cfg::hecToken;
    uint16_t hPort = cfg::hecPort;
    xSemaphoreGive(lock);
    static String lastHost;
    if (hHost != lastHost) {
      http.end();  // don't reuse a keep-alive connection to the old server
      lastHost = hHost;
    }
    if (!hToken.length()) continue;  // logging was turned off meanwhile: drop this batch
    http.begin(client, hHost, hPort, "/services/collector/event");
    http.addHeader("Authorization", String("Splunk ") + hToken);
    http.addHeader("Content-Type", "application/json");
    http.setTimeout(5000);
    int code = http.POST(body);
    if (code != 200) http.end();  // drop a broken keep-alive connection
    lastCode = code;
    lastPostMs = millis();
    if (code == 200) {
      sent += batch.size();
    } else {
      failedPosts++;
      // Put the batch back in front (oldest first), within the queue limit, and back off.
      xSemaphoreTake(lock, portMAX_DELAY);
      for (int i = (int)batch.size() - 1; i >= 0; i--) {
        if (queue.size() >= kQueueMax || queueBytes + batch[i].length() > kQueueMaxBytes) { dropped++; continue; }
        queueBytes += batch[i].length();
        queue.push_front(std::move(batch[i]));
      }
      xSemaphoreGive(lock);
      vTaskDelay(pdMS_TO_TICKS(5000));
    }
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

// The SNTP client keeps a pointer to the server name, not a copy: give it storage that lasts,
// alternating between two buffers so the one in use is never overwritten.
void setNtp(const String& server) {
  static char buf[2][64];
  static int which = 0;
  which ^= 1;
  strlcpy(buf[which], server.c_str(), sizeof buf[which]);
  configTime(0, 0, buf[which]);  // resets TZ to UTC: the caller sets the time zone again
}

void begin() {
  // Wi-Fi is always on: with no saved network (or it's down), wifi_ap.h starts the board's own
  // fallback network, where the page can set one.
  uint8_t mac[6];
  WiFi.mode(WIFI_STA);
  esp_read_mac(mac, ESP_MAC_WIFI_STA);  // WiFi.macAddress() reads zeros before the driver starts
  snprintf(host, sizeof host, "heater-%02x%02x%02x", mac[3], mac[4], mac[5]);
  WiFi.setHostname(host);
  WiFi.setAutoReconnect(true);
  if (cfg::ssid.length()) WiFi.begin(cfg::ssid.c_str(), cfg::pass.c_str());
  else Serial.println("-- no Wi-Fi network saved: the fallback network will start (set one on the page)");
  setNtp(cfg::ntpHost);
  lock = xSemaphoreCreateMutex();
  enabled = true;
  hecOn = cfg::hecToken.length() > 0;
  if (hecOn) {
    xTaskCreatePinnedToCore(senderTask, "hec", 8192, nullptr, 1, nullptr, 0);
    senderStarted = true;
    Serial.printf("-- Wi-Fi/Splunk on: host=%s, HEC %s:%u, index from the token\n", host, cfg::hecHost.c_str(), cfg::hecPort);
  } else {
    Serial.printf("-- Wi-Fi on (host=%s), Splunk off: no HEC token in flash\n", host);
  }
}

// Log server, token and time server from the page. An empty token keeps the saved one unless
// clearToken; with no token, logging is off. Returns an error, or "" if saved and applied.
String setServers(String host, long port, String token, bool clearToken, String ntp) {
  host.trim();
  token.trim();
  ntp.trim();
  if (!cfg::hostOk(host)) return "log server: a host name or IP address";
  if (port < 1 || port > 65535) return "port must be 1 to 65535";
  if (!cfg::hostOk(ntp)) return "time server: a host name or IP address";
  if (token.length() > 64) return "token is too long";
  for (char ch : token)
    if (!isalnum((unsigned char)ch) && ch != '-') return "token: letters, digits and - only";
  if (!lock) return "not ready yet";
  String tok = clearToken ? String("") : token.length() ? token : cfg::hecToken;
  cfg::saveServers(host, (uint16_t)port, tok, ntp);
  xSemaphoreTake(lock, portMAX_DELAY);
  cfg::hecHost = host;
  cfg::hecPort = (uint16_t)port;
  cfg::hecToken = tok;
  hecOn = tok.length() > 0;
  if (!hecOn) {
    queue.clear();
    queueBytes = 0;
  }
  sent = failedPosts = 0;
  lastCode = 0;
  xSemaphoreGive(lock);
  if (hecOn && !senderStarted) {
    xTaskCreatePinnedToCore(senderTask, "hec", 8192, nullptr, 1, nullptr, 0);
    senderStarted = true;
  }
  if (ntp != cfg::ntpHost) {
    cfg::ntpHost = ntp;
    setNtp(ntp);
  }
  return "";
}

// For the web page: never the token itself, only whether one is saved.
String statusFields() {
  char b[300];
  snprintf(b, sizeof b,
           "\"log\":{\"host\":\"%s\",\"port\":%u,\"token\":%s,\"on\":%s,\"ntp\":\"%s\",\"clock\":%s,"
           "\"sent\":%lu,\"failed\":%lu,\"last\":%d,\"queued\":%u}",
           cfg::hecHost.c_str(), cfg::hecPort, cfg::hecToken.length() ? "true" : "false", hecOn ? "true" : "false",
           cfg::ntpHost.c_str(), timeOk() ? "true" : "false", (unsigned long)sent, (unsigned long)failedPosts, lastCode,
           (unsigned)queued());
  return String(b);
}

String statusLine() {
  char b[220];
  snprintf(b, sizeof b,
           "wifi=%s ip=%s rssi=%d clock=%s hec_sent=%lu hec_failed_posts=%lu last_http=%d queued=%u dropped=%lu rate=%s",
           WiFi.status() == WL_CONNECTED ? "up" : "down", WiFi.localIP().toString().c_str(), WiFi.RSSI(),
           timeOk() ? "ntp" : "unset", sent, failedPosts, lastCode, (unsigned)queued(), dropped,
           fullRate ? "full" : "limited");
  return String(b);
}

}  // namespace hec
