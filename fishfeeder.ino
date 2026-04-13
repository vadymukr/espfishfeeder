/**
 * @file fishfeeder.ino
 * @brief Smart Fish Feeder with HTMX Zero-Refresh UI, Structured Storage, and Robust CSRF.
 * @version v3.3.4-htmx
 * 
 * This firmware implements a standalone automatic fish feeder using an ESP8266 and an SG90 servo.
 * Key features include an HTMX-based web interface for seamless updates, NTP time sync,
 * EEPROM persistence with checksums, and multiple security layers.
 */

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266mDNS.h>
#include <WiFiManager.h>
#include <WiFiUdp.h>
#include <Servo.h>
#include <EEPROM.h>
#include <time.h>
#include <ctype.h> 

// Pre-compressed HTMX v1.9.10 (Gzip) to save Flash space
#include "htmx_gz.h"

// --- 1. Configuration & Constants ---
#define FW_VERSION "v3.3.4-htmx"
#define HOSTNAME "fishfeeder"
#define DOMAIN ".local"
#define SERVO_PIN 4            // D2 on Wemos D1 Mini
#define LED_PIN 2              // D4 (Built-in LED)
#define LED_ON LOW             // Active low for built-in LED
#define LED_OFF HIGH
#define DISCOVERY_PORT 8266    // UDP port for device discovery
#define SESSION_TIMEOUT 600000 // 10 minutes session life
#define EEPROM_SIZE 512
#define CONFIG_ADDR 0          // Start of configuration data
#define RESET_COUNT_ADDR 100   // EEPROM address to track rapid reboots for factory reset
#define TZ_COUNT 16
#define SLOT_COUNT 5           // Maximum daily feeding slots
#define NTP_LOG_INTERVAL 60000UL
#define NTP_RETRY_INTERVAL 300000UL
#define PASS_LEN 31

// Feeder Timings (ms) - Adjust these based on your specific feeder hardware
#define STEP_OPEN_TIME 1000    // Time to stay in 'open' position
#define STEP_CLOSE_TIME 500    // Time to stay in 'closed' position

// Logging Macros for formatted serial output
#define LOG_INFO(...)  Serial.printf("[INFO] " __VA_ARGS__)
#define LOG_WARN(...)  Serial.printf("[WARN] " __VA_ARGS__)
#define LOG_DBG(...)   Serial.printf("[DBG ] " __VA_ARGS__)

// POSIX Timezone strings for automatic DST handling
const char* TZ_LIST[TZ_COUNT] = {
  "EET-2EEST,M3.5.0/3,M10.5.0/4", "GMT0BST,M3.5.0/1,M10.5.0/2", "CET-1CEST,M3.5.0,M10.5.0", "IST-2IDT,M3.4.4/2,M10.5.0",
  "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0",
  "GST-4", "IST-5:30", "WIB-7", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "NZST-12NZDT,M9.5.0,M4.1.0/3", "<-03>3"
};

const char* TZ_NAMES[TZ_COUNT] = {
  "Ukraine", "UK", "Europe (CET)", "Israel", "US (East)", "US (Central)", "US (Mountain)", "US (West)", 
  "UAE (Abu Dhabi)", "India", "Indonesia", "China", "Japan", "Australia", "New Zealand", "Brazil"
};

// --- 2. Localization Strings ---
// Supports Ukrainian (0) and English (1)
const char* MSG_TITLE[] = {"Розумна Годівниця", "Smart Fish Feeder"};
const char* MSG_TIME[] = {"Поточний час", "Current Time"};
const char* MSG_SCHED[] = {"Розклад годування", "Feeding Schedule"};
const char* MSG_SLOT[] = {"Запис", "Slot"};
const char* MSG_PORTIONS[] = {"Порції", "Portions"};
const char* MSG_SAVE[] = {"Зберегти все", "Save All"};
const char* MSG_FEEDNOW[] = {"Годувати зараз", "Feed Now"};
const char* MSG_HINT[] = {"Залиште порожнім для вимкнення", "Leave empty to disable slot"};
const char* MSG_LANG[] = {"Мова", "Language"};
const char* MSG_TZ[] = {"Часовий пояс", "Timezone"};
const char* MSG_PASS[] = {"Новий пароль", "New Password"};
const char* MSG_SUCCESS[] = {"✅ Збережено!", "✅ Saved!"};
const char* MSG_YUMMY[] = {"🐟 Смачного!", "🐟 Enjoy!"};
const char* MSG_SYNC[] = {"Синхр...", "Sync..."};
const char* MSG_BACK[] = {"Повернутися назад", "Go Back"};

// --- 3. Data Structures ---

// Individual feeding slot configuration
struct FeedTime {
  int8_t h; int8_t m; uint8_t active;
};

// Runtime configuration state
struct Config {
  int8_t feedCycles;          // Number of times the servo rotates per feeding
  uint8_t lang;               // 0: UA, 1: EN
  int8_t tzIdx;               // Index in TZ_LIST
  FeedTime schedule[SLOT_COUNT];
  char www_pass[32];          // Web interface password
  int lastFedDay[SLOT_COUNT]; // Tracks if a slot was already triggered today
};

// Packed structure for EEPROM storage to ensure consistent layout
struct __attribute__((packed)) PersistedConfig {
  uint8_t version;            // Schema versioning for future-proofing
  int8_t feedCycles;
  uint8_t lang;
  int8_t tzIdx;
  FeedTime schedule[SLOT_COUNT];
  char pass[32];
  uint8_t checksum;           // XOR checksum to detect data corruption
};

// Verify at compile-time that the config doesn't grow into the reset counter area
static_assert(sizeof(PersistedConfig) < RESET_COUNT_ADDR,
  "PersistedConfig too large — overlaps reset counter");

// --- 4. Globals ---
Config config;
ESP8266WebServer server(80);
WiFiUDP udp;                  // For network discovery
Servo feederServo;

bool isFeeding = false;       // Flag to prevent overlapping feeding cycles
bool pendingManualFeed = false;
int feederStep = 0;           // State machine step (0: Idle/Start, 1: Open, 2: Close)
int feederCycleCount = 0;     // Current rotation count in the session
unsigned long feederMillis = 0; // Timing tracker for servo movements
unsigned long feedingStartTime = 0; // Absolute start time for safety timeout
int schedLastKey = -1;        // Tracks the last minute processed to avoid double-triggering
uint32_t csrf_token = 0;      // Session-based anti-forgery token
unsigned long last_activity = 0; // For session timeout tracking
unsigned long last_sec_tick = 0; // One-second interval tracker
unsigned long last_ntp_report = 0;
unsigned long last_ntp_retry = 0;
unsigned long last_discovery_resp = 0;

// --- 5. Utilities ---

// Validates hour (0-23) and minute (0-59)
inline bool isValidTime(int h, int m) {
  return (h >= 0 && h < 24 && m >= 0 && m < 60);
}

// Checks if the system time has been synchronized with NTP (1.6B seconds is approx year 2020)
inline bool isTimeSynced(time_t now) {
  return now > 1600000000;
}

// Parses "HH:MM" string from HTML input
bool parseTimeArg(const String& val, int& h, int& m) {
  if (val.length() != 5 || val[2] != ':') return false;
  if (!isdigit(val[0]) || !isdigit(val[1]) || !isdigit(val[3]) || !isdigit(val[4])) return false;
  h = (val[0] - '0') * 10 + (val[1] - '0');
  m = (val[3] - '0') * 10 + (val[4] - '0');
  return isValidTime(h, m);
}

// Logic to determine if a specific slot should trigger right now
bool shouldFire(int idx, const struct tm* ptm) {
    return config.schedule[idx].active && 
           config.schedule[idx].h == ptm->tm_hour && 
           config.schedule[idx].m == ptm->tm_min && 
           config.lastFedDay[idx] != ptm->tm_mday;
}

// --- 6. Storage Management ---

// Simple XOR checksum for data integrity
uint8_t calculateChecksum(const PersistedConfig& p) {
  uint8_t sum = 0;
  const uint8_t* ptr = (const uint8_t*)&p;
  for (size_t i = 0; i < sizeof(p) - 1; i++) sum ^= ptr[i];
  return sum;
}

// Saves current configuration to EEPROM
void saveConfig() {
  PersistedConfig p;
  p.version = 1;
  p.feedCycles = config.feedCycles;
  p.lang = config.lang;
  p.tzIdx = config.tzIdx;
  memcpy(p.schedule, config.schedule, sizeof(p.schedule));
  strncpy(p.pass, config.www_pass, PASS_LEN);
  p.pass[PASS_LEN] = '\0';
  p.checksum = calculateChecksum(p);

  EEPROM.put(CONFIG_ADDR, p);
  EEPROM.commit();
  LOG_INFO("Config saved to EEPROM (size: %d bytes)\n", sizeof(p));
}

// Loads configuration from EEPROM, falls back to defaults if corrupt
bool loadConfig() {
  PersistedConfig p;
  EEPROM.get(CONFIG_ADDR, p);

  if (p.version != 1 || calculateChecksum(p) != p.checksum) {
    LOG_WARN("EEPROM check failed or version mismatch, using defaults\n");
    config.feedCycles = 1;
    config.lang = 0;
    config.tzIdx = 0;
    strcpy(config.www_pass, "admin");
    for(int i=0; i<SLOT_COUNT; i++) {
      config.schedule[i] = {0, 0, 0};
      config.lastFedDay[i] = -1;
    }
    return false;
  }

  config.feedCycles = constrain(p.feedCycles, (int8_t)1, (int8_t)10);
  config.lang = constrain(p.lang, (uint8_t)0, (uint8_t)1);
  config.tzIdx = constrain(p.tzIdx, (int8_t)0, (int8_t)(TZ_COUNT - 1));
  memcpy(config.schedule, p.schedule, sizeof(p.schedule));
  
  for (int i = 0; i < SLOT_COUNT; i++) {
    config.schedule[i].h = constrain(config.schedule[i].h, (int8_t)0, (int8_t)23);
    config.schedule[i].m = constrain(config.schedule[i].m, (int8_t)0, (int8_t)59);
    config.schedule[i].active = (config.schedule[i].active == 1) ? 1 : 0;
    config.lastFedDay[i] = -1;
  }

  strncpy(config.www_pass, p.pass, PASS_LEN);
  config.www_pass[PASS_LEN] = '\0';
  
  LOG_INFO("Config loaded from EEPROM (v%d)\n", p.version);
  return true;
}

// --- 7. Feeder Logic ---

/**
 * Non-blocking state machine for servo control.
 * This allows the web server to remain responsive even while the motor is moving.
 */
void updateFeeder() {
  if (!isFeeding) return;
  unsigned long now = millis();

  // Safety watchdog: If motor runs for >60s, assume mechanical stall or logic error and stop.
  if (now - feedingStartTime > 60000) {
    LOG_WARN("Feeder safety timeout! Force stopping.\n");
    feederServo.detach();
    digitalWrite(LED_PIN, LED_OFF);
    feederStep = 0;
    feederCycleCount = 0;
    isFeeding = false;
    return;
  }

  switch (feederStep) {
    case 0: // Initialize rotation
      digitalWrite(LED_PIN, LED_ON);
      if (!feederServo.attached()) feederServo.attach(SERVO_PIN, 500, 2400);
      feederServo.write(180); // Full speed CW (or 180 deg for standard servos)
      feederMillis = now;
      feederStep = 1;
      break;
    case 1: // Rotation duration
      if (now - feederMillis >= STEP_OPEN_TIME) {
        feederServo.write(90); // Stop continuous / Home position
        feederMillis = now;
        feederStep = 2;
      }
      break;
    case 2: // Inter-portion delay
      if (now - feederMillis >= STEP_CLOSE_TIME) {
        if (++feederCycleCount < config.feedCycles) {
          feederServo.write(180); // Start next portion
          feederMillis = now;
          feederStep = 1;
        } else {
          // Finished all portions
          feederServo.detach(); // Disable motor to save power and prevent jitter
          digitalWrite(LED_PIN, LED_OFF);
          feederStep = 0;
          feederCycleCount = 0;
          isFeeding = false;
        }
      }
      break;
  }
}

// Starts the feeding process if not already active
void startFeeding() {
  if (isFeeding) return;
  isFeeding = true;
  feederStep = 0;
  feederCycleCount = 0;
  feedingStartTime = millis(); // Initialize safety watchdog
}

// --- 8. Security & Discovery ---

/**
 * Handles Basic Authentication with brute-force protection.
 * Progressively slows down response times after failed attempts.
 */
bool checkAuth() {
  static unsigned long lockedUntil = 0;
  static uint8_t failCount = 0;

  if (millis() < lockedUntil) {
    server.send(429, "text/plain", "Too Many Requests - Slow down");
    return false;
  }

  if (!server.authenticate("admin", config.www_pass)) {
    failCount++;
    // Exponential backoff up to 3 seconds
    lockedUntil = millis() + std::min(500U * failCount, 3000U);
    server.requestAuthentication();
    return false;
  }

  failCount = 0;
  // Rotate CSRF token on long-term session expiry
  if (millis() - last_activity > SESSION_TIMEOUT) csrf_token = os_random();
  last_activity = millis();
  return true;
}

// Validates the anti-forgery token provided in POST requests
bool validateCSRF() {
  if (!server.hasArg("token") || strtoul(server.arg("token").c_str(), nullptr, 10) != csrf_token) {
    server.send(403, "text/html", "<span style='color:#F44336'>Session expired — please reload page.</span>");
    return false;
  }
  return true;
}

/**
 * Responds to UDP broadcast "DISCOVER_V1" messages.
 * Allows tools like debug_feeder.py to find the device on a dynamic IP network.
 */
void handleDiscovery() {
  int packetSize = udp.parsePacket();
  if (packetSize && (millis() - last_discovery_resp > 5000)) {
    char buf[32];
    int len = udp.read(buf, 31);
    if (len > 0) buf[len] = 0;
    if (strcmp(buf, "DISCOVER_V1") == 0) {
      last_discovery_resp = millis();
      udp.beginPacket(udp.remoteIP(), udp.remotePort());
      udp.printf("{\"host\":\"%s\",\"ip\":\"%s\",\"fw\":\"%s\",\"uptime\":%lu,\"feeding\":%s}", HOSTNAME, WiFi.localIP().toString().c_str(), FW_VERSION, millis()/1000, isFeeding?"true":"false");
      udp.endPacket();
    }
  }
}

// --- 9. Web GUI Helpers (HTMX Fragments) ---

// Injects the current CSRF token into a form
void sendCSRF() {
  char tok[12]; snprintf(tok, sizeof(tok), "%u", (unsigned int)csrf_token);
  server.sendContent_P(PSTR("<input type='hidden' name='token' value='"));
  server.sendContent(tok);
  server.sendContent_P(PSTR("'>"));
}

/**
 * Sends real-time status updates via HTMX Out-of-Band (OOB) swaps.
 * Updates the time and feeding indicator without refreshing the rest of the page.
 */
void sendStatusFragment() {
  time_t now = time(nullptr);
  struct tm* ptm = localtime(&now);
  
  // Update time display
  server.sendContent_P(PSTR("<b id='status-time' hx-swap-oob='innerHTML' style='color:#2196F3; font-size:1.2em;'>"));
  if (isTimeSynced(now) && ptm) {
    char tB[16]; snprintf(tB, sizeof(tB), "%02d:%02d:%02d", ptm->tm_hour, ptm->tm_min, ptm->tm_sec);
    server.sendContent(tB);
    server.sendContent_P(PSTR(" <span style='color:#4CAF50;'>✔</span>"));
  } else {
    server.sendContent(MSG_SYNC[config.lang]);
    server.sendContent_P(PSTR(" <span style='color:#F44336;'>⚠</span>"));
  }
  server.sendContent_P(PSTR("</b>"));

  // Update feeding status indicator
  server.sendContent_P(PSTR("<div id='feed-indicator' hx-swap-oob='innerHTML'>"));
  if (isFeeding) {
    char cBuf[128]; snprintf(cBuf, sizeof(cBuf), "<p style='background:#E3F2FD;padding:10px;border-radius:5px;color:#1976D2;font-weight:bold;'>Feeding... (%d/%d)</p>", feederCycleCount + 1, config.feedCycles);
    server.sendContent(cBuf);
  }
  server.sendContent_P(PSTR("</div>"));
}

// Renders the time input rows for the feeding schedule
void sendScheduleRows() {
  for (int i = 0; i < SLOT_COUNT; i++) {
    server.sendContent_P(PSTR("<div class='row'><label>"));
    server.sendContent(MSG_SLOT[config.lang]);
    char sNum[16]; snprintf(sNum, sizeof(sNum), " %d:", i + 1);
    server.sendContent(sNum);
    server.sendContent_P(PSTR("</label><input type='time' name='t"));
    char tIdx[4]; snprintf(tIdx, sizeof(tIdx), "%d", i);
    server.sendContent(tIdx);
    server.sendContent_P(PSTR("' value='"));
    if (config.schedule[i].active) {
      char vB[8]; snprintf(vB, sizeof(vB), "%02d:%02d", config.schedule[i].h, config.schedule[i].m);
      server.sendContent(vB);
    }
    server.sendContent_P(PSTR("'></div>"));
  }
}

// --- 10. Web Handlers ---

// Serves the gzipped HTMX library from Flash
void handleHTMX() {
  server.sendHeader("Content-Encoding", "gzip");
  server.sendHeader("Cache-Control", "public, max-age=31536000, immutable");
  server.send_P(200, "application/javascript", (const char*)HTMX_JS_GZ, HTMX_JS_GZ_LEN);
}

// Periodic endpoint for HTMX polling (every 2s)
void handleStatus() {
  if (!server.authenticate("admin", config.www_pass)) {
    server.send(200, "text/html", ""); // Silently fail for unauthenticated status polls
    return;
  }
  server.sendHeader("Connection", "keep-alive");
  server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  sendStatusFragment();
}

// Serves the main dashboard page
void handleRoot() {
  server.sendHeader("Cache-Control", "no-cache, no-store, must-revalidate");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html; charset=utf-8", "");
  
  // HTML Header & Styling
  server.sendContent_P(PSTR("<html><head><meta charset='UTF-8'><meta name='viewport' content='width=device-width, initial-scale=1'><script src='/htmx.js'></script><style>body{font-family:sans-serif; text-align:center; background:#f4f4f4; margin:0; padding:10px;} .card{background:white; padding:20px; border-radius:10px; display:inline-block; max-width:400px; width:100%; box-shadow:0 4px 8px rgba(0,0,0,0.1);} .btn{display:inline-block; background:#4CAF50; color:white; padding:12px; text-decoration:none; border-radius:5px; margin:5px; border:none; cursor:pointer; font-size:16px;} .row{margin:10px 0; border-bottom:1px solid #eee; padding-bottom:5px; text-align:left;} label{font-weight:bold; display:inline-block; width:120px;} select, input{padding:5px; border-radius:3px; border:1px solid #ccc;} .fade-out{animation:fadeOut 4s forwards;} @keyframes fadeOut{0%{opacity:1;} 80%{opacity:1;} 100%{opacity:0;}}</style></head><body hx-get='/status' hx-trigger='every 2s' hx-swap='none'>"));
  
  server.sendContent_P(PSTR("<div class='card'><h2>"));
  server.sendContent(MSG_TITLE[config.lang]);
  server.sendContent_P(PSTR("</h2><p>"));
  server.sendContent(MSG_TIME[config.lang]);
  server.sendContent_P(PSTR(": <b id='status-time' style='color:#2196F3; font-size:1.2em;'>...</b></p>"));

  server.sendContent_P(PSTR("<div id='feed-indicator'></div>"));

  // Settings Form
  server.sendContent_P(PSTR("<form hx-post='/save' hx-swap='none'>"));
  sendCSRF();
  server.sendContent_P(PSTR("<b>"));
  server.sendContent(MSG_SCHED[config.lang]);
  server.sendContent_P(PSTR(":</b><br>"));
  sendScheduleRows();

  server.sendContent_P(PSTR("<div class='row'><label>"));
  server.sendContent(MSG_PORTIONS[config.lang]);
  server.sendContent_P(PSTR(":</label><input type='number' name='c' min='1' max='10' value='"));
  char cBuf[16]; snprintf(cBuf, sizeof(cBuf), "%d", config.feedCycles);
  server.sendContent(cBuf);
  server.sendContent_P(PSTR("' style='width:60px;'></div>"));

  server.sendContent_P(PSTR("<div class='row'><label>"));
  server.sendContent(MSG_LANG[config.lang]);
  server.sendContent_P(PSTR(":</label><select name='l'><option value='0' "));
  if(config.lang==0) server.sendContent_P(PSTR("selected"));
  server.sendContent_P(PSTR(">UA</option><option value='1' "));
  if(config.lang==1) server.sendContent_P(PSTR("selected"));
  server.sendContent_P(PSTR(">EN</option></select></div><div class='row'><label>"));
  server.sendContent(MSG_TZ[config.lang]);
  server.sendContent_P(PSTR(":</label><select name='z' style='max-width:180px;'>"));
  for (int i = 0; i < TZ_COUNT; i++) {
    char opt[128]; snprintf(opt, sizeof(opt), "<option value='%d' %s>%s</option>", i, (config.tzIdx == i ? "selected" : ""), TZ_NAMES[i]);
    server.sendContent(opt);
  }
  server.sendContent_P(PSTR("</select></div><div class='row'><label>"));
  server.sendContent(MSG_PASS[config.lang]);
  server.sendContent_P(PSTR(":</label><input type='password' name='p' placeholder='********'></div><br><input type='submit' class='btn' value='"));
  server.sendContent(MSG_SAVE[config.lang]);
  server.sendContent_P(PSTR("'></form>"));

  server.sendContent_P(PSTR("<div id='msg-box' style='font-weight:bold; height:20px; color:#4CAF50;'></div><hr>"));

  // Manual Feed Button
  server.sendContent_P(PSTR("<form hx-post='/feed_now' hx-swap='none'>"));
  sendCSRF();
  server.sendContent_P(PSTR("<input type='submit' class='btn' style='background:#2196F3;' value='"));
  server.sendContent(MSG_FEEDNOW[config.lang]);
  server.sendContent_P(PSTR("'></form></div><p style='font-size:0.8em; color:#666;'>"));
  server.sendContent(MSG_HINT[config.lang]);
  server.sendContent_P(PSTR("</p><p style='font-size:0.7em; color:#999; margin-top:20px;'>IP: "));
  server.sendContent(WiFi.localIP().toString());
  server.sendContent_P(PSTR("<br>Version: "));
  server.sendContent(FW_VERSION);
  server.sendContent_P(PSTR("</p></body></html>"));
}

// Processes the configuration save request
void handleSave() {
  static unsigned long lastSaveReq = 0;
  if (millis() - lastSaveReq < 500) { server.send(429, "text/plain", "Too fast"); return; }
  lastSaveReq = millis();

  bool tzChanged = false;

  if (server.hasArg("c")) {
    int c = server.arg("c").toInt();
    if (c >= 1 && c <= 10) config.feedCycles = (int8_t)c;
  }
  
  if (server.hasArg("l")) {
    int l = server.arg("l").toInt();
    if (l >= 0 && l <= 1) config.lang = (uint8_t)l;
  }
  
  if (server.hasArg("z")) {
    int z = server.arg("z").toInt();
    if (z >= 0 && z < TZ_COUNT && z != config.tzIdx) { config.tzIdx = (int8_t)z; tzChanged = true; }
  }
  
  if (server.hasArg("p")) {
    char passBuf[32] = {0};
    server.arg("p").toCharArray(passBuf, sizeof(passBuf));
    size_t passLen = strlen(passBuf);
    if (passLen >= 4 && passLen < 32) {
        memset(config.www_pass, 0, 32);
        memcpy(config.www_pass, passBuf, passLen);
    }
  }

  // Parse all feeding slots
  for (int i = 0; i < SLOT_COUNT; i++) {
    char tN[6]; snprintf(tN, sizeof(tN), "t%d", i);
    int h, m;
    if (server.hasArg(tN) && parseTimeArg(server.arg(tN), h, m)) {
      config.schedule[i] = { (int8_t)h, (int8_t)m, 1 };
    } else {
      config.schedule[i].active = 0;
    }
    config.lastFedDay[i] = -1; // Reset trigger state to catch upcoming minutes
  }

  saveConfig();
  if (tzChanged) configTime(TZ_LIST[config.tzIdx], "pool.ntp.org", "time.nist.gov");
  
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  server.sendContent_P(PSTR("<div id='msg-box' hx-swap-oob='innerHTML' style='font-weight:bold;height:20px;color:#4CAF50;'><span class='fade-out'>"));
  server.sendContent(MSG_SUCCESS[config.lang]);
  server.sendContent_P(PSTR("</span></div>"));
  schedLastKey = -1;
}

// Handles the manual "Feed Now" request
void handleManualFeed() {
  static unsigned long lastFeedReq = 0;
  if (millis() - lastFeedReq < 500) { server.send(429, "text/plain", "Too fast"); return; }
  lastFeedReq = millis();

  if (!isFeeding && !pendingManualFeed) {
    pendingManualFeed = true;
  }
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");
  server.sendContent_P(PSTR("<div id='msg-box' hx-swap-oob='innerHTML' style='font-weight:bold;height:20px;color:#2196F3;'><span class='fade-out'>"));
  server.sendContent(MSG_YUMMY[config.lang]);
  server.sendContent_P(PSTR("</span></div>"));
}

// Ensures the servo starts at a neutral position to prevent unexpected movement on boot
void initServoHome() {
  delay(300);
  feederServo.attach(SERVO_PIN, 500, 2400);
  feederServo.write(90);   // Stop/Home position
  delay(300);
  feederServo.detach();
}

// --- 11. Main Loops ---

/**
 * Checks if any scheduled feeding slots should be triggered.
 * Skips checks if a feeding is already in progress to avoid overlapping.
 */
void checkSchedule(const struct tm* ptm) {
    int curKey = ptm->tm_hour * 60 + ptm->tm_min;
    if (curKey == schedLastKey) return; // Already processed this minute

    bool allSlotsHandled = true;
    for (int i = 0; i < SLOT_COUNT; i++) {
        if (!shouldFire(i, ptm)) continue;
        if (isFeeding) {
            // Busy feeding another slot, try again in next second/minute
            allSlotsHandled = false;
            continue;
        }
        startFeeding();
        config.lastFedDay[i] = ptm->tm_mday;
        LOG_INFO("Triggered slot %d at %02d:%02d\n", i, ptm->tm_hour, ptm->tm_min);
    }
    if (allSlotsHandled) schedLastKey = curKey;
}

void setup() {
  Serial.begin(115200); EEPROM.begin(EEPROM_SIZE);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, LED_OFF);
  initServoHome();
  randomSeed(micros() ^ ESP.getCycleCount());

  /**
   * Factory Reset Logic:
   * Rapidly rebooting the device 3 times within 2 seconds of each boot 
   * will wipe the EEPROM and reset all settings including WiFi.
   */
  int rCnt = EEPROM.read(RESET_COUNT_ADDR); if (rCnt > 10) rCnt = 0;
  if (EEPROM.read(RESET_COUNT_ADDR) != ++rCnt) { EEPROM.write(RESET_COUNT_ADDR, rCnt); EEPROM.commit(); }
  
  if (rCnt >= 3) {
    LOG_WARN("Factory Reset Triggered\n");
    for (int i = 0; i < EEPROM_SIZE; i++) EEPROM.write(i, 0xFF);
    EEPROM.commit(); WiFi.disconnect(true); ESP.eraseConfig(); ESP.restart();
  }
  delay(2000); if(EEPROM.read(RESET_COUNT_ADDR) != 0) { EEPROM.write(RESET_COUNT_ADDR, 0); EEPROM.commit(); }

  loadConfig();
  
  // Connect to WiFi or start setup portal
  WiFi.mode(WIFI_STA);
  WiFi.hostname(HOSTNAME);
  WiFiManager wm; wm.setConfigPortalTimeout(180); 
  if (!wm.autoConnect("FishFeeder_AP")) ESP.restart();

  // Initialize Network Services
  if (MDNS.begin(HOSTNAME)) { MDNS.addService("http", "tcp", 80); LOG_INFO("mDNS: %s%s\n", HOSTNAME, DOMAIN); }
  configTime(TZ_LIST[config.tzIdx], "pool.ntp.org", "time.nist.gov");
  udp.begin(DISCOVERY_PORT); 
  csrf_token = os_random(); 
  last_activity = millis();

  // Web Server Routes
  server.on("/htmx.js", HTTP_GET, handleHTMX);
  server.on("/status", HTTP_GET, handleStatus);
  server.on("/", HTTP_GET, [](){ if(checkAuth()) handleRoot(); });
  server.on("/save", HTTP_POST, [](){ if(checkAuth() && validateCSRF()) handleSave(); });
  server.on("/feed_now", HTTP_POST, [](){ if(checkAuth() && validateCSRF()) handleManualFeed(); });
  server.begin();
  
  LOG_INFO("Feeder v%s Ready. IP: %s\n", FW_VERSION, WiFi.localIP().toString().c_str());
}

void loop() {
  server.handleClient(); 
  MDNS.update(); 
  updateFeeder(); // Run non-blocking servo state machine
  handleDiscovery();
  yield();

  // Handle manual feed request triggered from web UI
  if (!isFeeding && pendingManualFeed) {
    pendingManualFeed = false;
    startFeeding();
  }

  // Background time-based tasks (1 second interval)
  if (millis() - last_sec_tick >= 1000) {
    last_sec_tick = millis();
    time_t now = time(nullptr);
    
    // Ensure time is synced before attempting scheduled tasks
    if (!isTimeSynced(now)) {
      if (millis() - last_ntp_retry > NTP_RETRY_INTERVAL) {
        configTime(TZ_LIST[config.tzIdx], "pool.ntp.org", "time.nist.gov");
        last_ntp_retry = millis();
      }
      if (millis() - last_ntp_report > NTP_LOG_INTERVAL) { LOG_WARN("NTP Not Synced\n"); last_ntp_report = millis(); }
      return;
    }
    
    struct tm* ptm = localtime(&now);
    if (ptm) checkSchedule(ptm);
  }
}
