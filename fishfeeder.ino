#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WiFiManager.h>
#include <Servo.h>
#include <EEPROM.h>
#include <time.h>

#define SERVO_PIN 4  // D2
#define LED_PIN 2    // D4
#define SESSION_TIMEOUT 600000 // 10 min

Servo feederServo;
ESP8266WebServer server(80);

struct FeedTime {
  int h; int m; bool active; int lastFedDay;
};

FeedTime schedule[5];
int feedCycles = 1;
int lang = 0; 
int tzIdx = 0;
char www_pass[32] = "admin";
uint32_t csrf_token = 0;
unsigned long last_activity = 0;
unsigned long last_sec_tick = 0;
unsigned long last_ntp_report = 0;

const int TZ_COUNT = 16;
const char* tzList[TZ_COUNT] = {
  "EET-2EEST,M3.5.0/3,M10.5.0/4", "GMT0BST,M3.5.0/1,M10.5.0/2", "CET-1CEST,M3.5.0,M10.5.0", "IST-2IDT,M3.4.4/2,M10.5.0",
  "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0",
  "GST-4", "IST-5:30", "WIB-7", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "NZST-12NZDT,M9.5.0,M4.1.0/3", "<-03>3"
};
const char* tzNames[TZ_COUNT] = {
  "Ukraine", "UK", "Europe (CET)", "Israel", "US (East)", "US (Central)", "US (Mountain)", "US (West)", 
  "UAE (Abu Dhabi)", "India", "Indonesia", "China", "Japan", "Australia", "New Zealand", "Brazil"
};

const char* msg_title[] = {"Розумна Годівниця", "Smart Fish Feeder"};
const char* msg_time[] = {"Поточний час", "Current Time"};
const char* msg_sched[] = {"Розклад годування", "Feeding Schedule"};
const char* msg_slot[] = {"Запис", "Slot"};
const char* msg_portions[] = {"Порції", "Portions"};
const char* msg_save[] = {"Зберегти все", "Save All"};
const char* msg_feednow[] = {"Годувати зараз", "Feed Now"};
const char* msg_hint[] = {"Залиште порожнім для вимкнення", "Leave empty to disable slot"};
const char* msg_lang[] = {"Мова", "Language"};
const char* msg_tz[] = {"Часовий пояс", "Timezone"};
const char* msg_pass[] = {"Новий пароль", "New Password"};
const char* msg_success[] = {"✅ Налаштування збережено!", "✅ Settings Saved!"};
const char* msg_back[] = {"Повернутися назад", "Go Back"};
const char* msg_yummy[] = {"🐟 Смачного рибкам!", "🐟 Enjoy your meal!"};
const char* msg_sync[] = {"Синхронізація...", "Syncing..."};

void runFeeder() {
  feederServo.attach(SERVO_PIN);
  for (int i = 0; i < feedCycles; i++) {
    feederServo.write(180); delay(1000); feederServo.write(90); delay(500); yield();
  }
  feederServo.detach();
}

bool checkAuth() {
  if (millis() - last_activity > SESSION_TIMEOUT) csrf_token = ESP.random();
  if (!server.authenticate("admin", www_pass)) {
    server.requestAuthentication();
    return false;
  }
  last_activity = millis();
  return true;
}

bool validateCSRF() {
  if (strtoul(server.arg("token").c_str(), nullptr, 10) != csrf_token) {
    server.send(403, "text/plain", "CSRF Token Invalid/Expired");
    return false;
  }
  return true;
}

void setup() {
  Serial.begin(115200);
  EEPROM.begin(512);
  pinMode(LED_PIN, OUTPUT); digitalWrite(LED_PIN, HIGH);

  int rCnt = EEPROM.read(100);
  if (rCnt > 10) rCnt = 0;
  EEPROM.write(100, ++rCnt); EEPROM.commit();
  if (rCnt >= 3) {
    for (int i = 0; i < 512; i++) EEPROM.write(i, 0xFF);
    EEPROM.commit(); WiFi.disconnect(true); ESP.eraseConfig(); ESP.restart();
  }
  delay(2000); EEPROM.write(100, 0); EEPROM.commit();

  feedCycles = EEPROM.read(0); if (feedCycles < 1 || feedCycles > 10) feedCycles = 1;
  for (int i = 0; i < 5; i++) {
    int a = 1 + (i * 3);
    schedule[i].h = EEPROM.read(a); schedule[i].m = EEPROM.read(a+1);
    schedule[i].active = (EEPROM.read(a+2) == 1 && schedule[i].h < 24 && schedule[i].m < 60);
    schedule[i].lastFedDay = -1;
  }
  lang = EEPROM.read(16); if (lang > 1) lang = 0;
  tzIdx = EEPROM.read(17); if (tzIdx >= TZ_COUNT) tzIdx = 0;
  if (EEPROM.read(19) == 0xAA) {
    for (int i = 0; i < 31; i++) {
      char c = EEPROM.read(20 + i);
      if (c == 0 || c == 0xFF) { www_pass[i] = 0; break; }
      www_pass[i] = c;
    }
  }

  WiFiManager wm;
  wm.setConfigPortalTimeout(180);
  wm.autoConnect("FishFeeder_AP");

  configTime(tzList[tzIdx], "pool.ntp.org", "time.nist.gov");
  csrf_token = ESP.random();
  last_activity = millis();

  server.on("/", HTTP_GET, [](){ if(checkAuth()) handleRoot(); });
  server.on("/save", HTTP_POST, [](){ if(checkAuth() && validateCSRF()) handleSave(); });
  server.on("/feed_now", HTTP_POST, [](){ if(checkAuth() && validateCSRF()) handleManualFeed(); });
  server.begin();
}

void loop() {
  server.handleClient();
  if (millis() - last_sec_tick >= 1000) {
    last_sec_tick = millis();
    time_t now = time(nullptr);
    struct tm* ptm = localtime(&now);
    if (ptm->tm_year > 70) {
      for (int i = 0; i < 5; i++) {
        if (schedule[i].active && ptm->tm_hour == schedule[i].h && ptm->tm_min == schedule[i].m) {
          if (schedule[i].lastFedDay != ptm->tm_mday) {
            runFeeder(); schedule[i].lastFedDay = ptm->tm_mday;
          }
        }
      }
    } else if (millis() - last_ntp_report > 60000) {
      Serial.println(F("[WARN] NTP Not Synced")); last_ntp_report = millis();
    }
  }
}

void handleRoot() {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html; charset=utf-8", "");
  server.sendContent_P(PSTR("<html><head><meta charset='UTF-8'><meta name='viewport' content='width=device-width, initial-scale=1'><style>body{font-family:sans-serif; text-align:center; background:#f4f4f4; margin:0; padding:10px;} .card{background:white; padding:20px; border-radius:10px; display:inline-block; max-width:400px; width:100%; box-shadow:0 4px 8px rgba(0,0,0,0.1);} .btn{display:inline-block; background:#4CAF50; color:white; padding:12px; text-decoration:none; border-radius:5px; margin:5px; border:none; cursor:pointer; font-size:16px;} .row{margin:10px 0; border-bottom:1px solid #eee; padding-bottom:5px; text-align:left;} label{font-weight:bold; display:inline-block; width:120px;} select, input{padding:5px; border-radius:3px; border:1px solid #ccc;}</style></head><body><div class='card'><h2>"));
  server.sendContent(msg_title[lang]);
  server.sendContent_P(PSTR("</h2><p>"));
  server.sendContent(msg_time[lang]);
  server.sendContent_P(PSTR(": <b style='color:#2196F3; font-size:1.2em;'>"));
  
  time_t now = time(nullptr); struct tm* ptm = localtime(&now);
  if (ptm->tm_year > 70) {
    char tB[16]; snprintf(tB, sizeof(tB), "%02d:%02d:%02d", ptm->tm_hour, ptm->tm_min, ptm->tm_sec);
    server.sendContent(tB);
  } else server.sendContent(msg_sync[lang]);

  server.sendContent_P(PSTR("</b></p><form action='/save' method='POST'><input type='hidden' name='token' value='"));
  server.sendContent(String(csrf_token));
  server.sendContent_P(PSTR("'><b>"));
  server.sendContent(msg_sched[lang]);
  server.sendContent_P(PSTR(":</b><br>"));

  for (int i = 0; i < 5; i++) {
    server.sendContent_P(PSTR("<div class='row'><label>"));
    server.sendContent(msg_slot[lang]);
    server.sendContent(" " + String(i+1) + ":</label><input type='time' name='t" + String(i) + "' value='");
    if (schedule[i].active) {
      char vB[8]; snprintf(vB, sizeof(vB), "%02d:%02d", schedule[i].h, schedule[i].m);
      server.sendContent(vB);
    }
    server.sendContent_P(PSTR("'></div>"));
  }

  server.sendContent_P(PSTR("<div class='row'><label>"));
  server.sendContent(msg_portions[lang]);
  server.sendContent_P(PSTR(":</label><input type='number' name='c' min='1' max='10' value='"));
  server.sendContent(String(feedCycles));
  server.sendContent_P(PSTR("' style='width:60px;'></div><div class='row'><label>"));
  server.sendContent(msg_lang[lang]);
  server.sendContent_P(PSTR(":</label><select name='l'><option value='0' "));
  if(lang==0) server.sendContent_P(PSTR("selected"));
  server.sendContent_P(PSTR(">UA</option><option value='1' "));
  if(lang==1) server.sendContent_P(PSTR("selected"));
  server.sendContent_P(PSTR(">EN</option></select></div><div class='row'><label>"));
  server.sendContent(msg_tz[lang]);
  server.sendContent_P(PSTR(":</label><select name='z' style='max-width:180px;'>"));
  for(int i=0; i<TZ_COUNT; i++) {
    server.sendContent("<option value='" + String(i) + "' " + String(tzIdx==i?"selected":"") + ">" + String(tzNames[i]) + "</option>");
  }
  server.sendContent_P(PSTR("</select></div><div class='row'><label>"));
  server.sendContent(msg_pass[lang]);
  server.sendContent_P(PSTR(":</label><input type='password' name='p' placeholder='********'></div><br><input type='submit' class='btn' value='"));
  server.sendContent(msg_save[lang]);
  server.sendContent_P(PSTR("'></form><hr><form action='/feed_now' method='POST'><input type='hidden' name='token' value='"));
  server.sendContent(String(csrf_token));
  server.sendContent_P(PSTR("'><input type='submit' class='btn' style='background:#2196F3;' value='"));
  server.sendContent(msg_feednow[lang]);
  server.sendContent_P(PSTR("'></form></div><p style='font-size:0.8em; color:#666;'>"));
  server.sendContent(msg_hint[lang]);
  server.sendContent_P(PSTR("</p></body></html>"));
}

void handleSave() {
  int c = server.arg("c").toInt(); if (c >= 1 && c <= 10) feedCycles = c;
  int l = server.arg("l").toInt(); if (l >= 0 && l <= 1) lang = l;
  int z = server.arg("z").toInt(); if (z >= 0 && z < TZ_COUNT) tzIdx = z;
  
  const char* p = server.arg("p").c_str();
  if (strlen(p) >= 4 && strlen(p) < 32) {
    strcpy(www_pass, p); EEPROM.write(19, 0xAA);
    for (int i = 0; i < 32; i++) EEPROM.write(20 + i, (i < strlen(p)) ? www_pass[i] : 0);
  }
  EEPROM.write(0, feedCycles); EEPROM.write(16, lang); EEPROM.write(17, tzIdx);
  for (int i = 0; i < 5; i++) {
    String t = server.arg("t" + String(i)); int addr = 1 + (i * 3);
    if (t.length() == 5) {
      schedule[i].h = t.substring(0, 2).toInt(); schedule[i].m = t.substring(3, 5).toInt(); schedule[i].active = true;
      EEPROM.write(addr, schedule[i].h); EEPROM.write(addr+1, schedule[i].m); EEPROM.write(addr+2, 1);
    } else {
      schedule[i].active = false; EEPROM.write(addr+2, 0);
    }
    schedule[i].lastFedDay = -1;
  }
  EEPROM.commit(); configTime(tzList[tzIdx], "pool.ntp.org", "time.nist.gov");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN); server.send(200, "text/html", "");
  server.sendContent_P(PSTR("<html><head><meta charset='UTF-8'></head><body style='text-align:center;font-family:sans-serif;'><h3>"));
  server.sendContent(msg_success[lang]);
  server.sendContent_P(PSTR("</h3><a href='/' style='color:#2196F3;'>"));
  server.sendContent(msg_back[lang]);
  server.sendContent_P(PSTR("</a></body></html>"));
}

void handleManualFeed() {
  runFeeder();
  server.setContentLength(CONTENT_LENGTH_UNKNOWN); server.send(200, "text/html", "");
  server.sendContent_P(PSTR("<html><head><meta charset='UTF-8'></head><body style='text-align:center;font-family:sans-serif;'><h3>"));
  server.sendContent(msg_yummy[lang]);
  server.sendContent_P(PSTR("</h3><a href='/' style='color:#2196F3;'>"));
  server.sendContent(msg_back[lang]);
  server.sendContent_P(PSTR("</a></body></html>"));
}
