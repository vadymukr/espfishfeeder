#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WiFiManager.h>
#include <Servo.h>
#include <EEPROM.h>
#include <time.h>

Servo feederServo;
ESP8266WebServer server(80);

struct FeedTime {
  int h; int m; bool active; bool fedToday;
};

FeedTime schedule[5];
int feedCycles = 1;
int lang = 0; // 0: UA, 1: EN
int tzIdx = 0;
char www_pass[32] = "admin"; // Default password

// Factory Reset Logic (Multi-reset detection)
int resetCounter = 0;

const int TZ_COUNT = 16;
const char* tzList[TZ_COUNT] = {
  "EET-2EEST,M3.5.0/3,M10.5.0/4", "GMT0BST,M3.5.0/1,M10.5.0/2", "CET-1CEST,M3.5.0,M10.5.0", "IST-2IDT,M3.4.4/2,M10.5.0",
  "EST5EDT,M3.2.0,M11.1.0", "CST6CDT,M3.2.0,M11.1.0", "MST7MDT,M3.2.0,M11.1.0", "PST8PDT,M3.2.0,M11.1.0",
  "GST-4", "IST-5:30", "WIB-7", "CST-8", "JST-9", "AEST-10AEDT,M10.1.0,M4.1.0/3", "NZST-12NZDT,M9.5.0,M4.1.0/3", "<-03>3"
};
const char* tzNames[TZ_COUNT] = {
  "Ukraine", "UK (London)", "Europe (CET)", "Israel", "US (East)", "US (Central)", "US (Mountain)", "US (West)", 
  "UAE (Abu Dhabi)", "India", "Indonesia", "China", "Japan", "Australia", "New Zealand", "Brazil"
};

// Translation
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
const char* msg_pass[] = {"Пароль входу", "Admin Password"};
const char* msg_success[] = {"✅ Налаштування збережено!", "✅ Settings Saved!"};
const char* msg_back[] = {"Повернутися назад", "Go Back"};
const char* msg_yummy[] = {"🐟 Смачного рибкам!", "🐟 Enjoy your meal!"};
const char* msg_sync[] = {"Синхронізація...", "Syncing..."};

void handleFactoryReset() {
  Serial.println("!!! FACTORY RESET TRIGGERED !!!");
  for (int i = 0; i < 512; i++) EEPROM.write(i, 0xFF);
  EEPROM.commit();
  WiFi.disconnect(true);
  ESP.eraseConfig();
  for(int i=0; i<10; i++){ digitalWrite(2, LOW); delay(100); digitalWrite(2, HIGH); delay(100); }
  ESP.restart();
}

void setup() {
  Serial.begin(115200);
  EEPROM.begin(512);
  pinMode(2, OUTPUT); // Onboard LED

  // Detect Triple-Reset for Factory Reset
  resetCounter = EEPROM.read(100);
  if (resetCounter > 10) resetCounter = 0; // Sanity check
  resetCounter++;
  EEPROM.write(100, resetCounter);
  EEPROM.commit();
  
  Serial.printf("Boot count: %d\n", resetCounter);
  if (resetCounter >= 3) {
    EEPROM.write(100, 0); EEPROM.commit();
    handleFactoryReset();
  }
  
  // Wait 2 seconds. If we survive this, reset the boot counter to 0
  // This means the user didn't press RESET again immediately.
  delay(2000); 
  EEPROM.write(100, 0);
  EEPROM.commit();

  // Load Settings
  feedCycles = EEPROM.read(0); if (feedCycles == 0 || feedCycles > 10) feedCycles = 1;
  for (int i = 0; i < 5; i++) {
    int addr = 1 + (i * 3);
    schedule[i].h = EEPROM.read(addr); schedule[i].m = EEPROM.read(addr + 1);
    schedule[i].active = (EEPROM.read(addr + 2) == 1); schedule[i].fedToday = false;
  }
  lang = EEPROM.read(16); if (lang > 1) lang = 0;
  tzIdx = EEPROM.read(17); if (tzIdx >= TZ_COUNT) tzIdx = 0;
  
  // Load password from EEPROM (starting at 20)
  if (EEPROM.read(20) != 0xFF) {
    for (int i = 0; i < 31; i++) {
      www_pass[i] = EEPROM.read(20 + i);
      if (www_pass[i] == 0) break;
    }
  }

  WiFiManager wifiManager;
  wifiManager.setConfigPortalTimeout(180);
  wifiManager.autoConnect("FishFeeder_AP");

  configTime(tzList[tzIdx], "pool.ntp.org", "time.nist.gov");
  feederServo.attach(2); stopServo();

  server.on("/", []() {
    if (!server.authenticate("admin", www_pass)) return server.requestAuthentication();
    handleRoot();
  });
  server.on("/save", []() {
    if (!server.authenticate("admin", www_pass)) return server.requestAuthentication();
    handleSave();
  });
  server.on("/feed_now", []() {
    if (!server.authenticate("admin", www_pass)) return server.requestAuthentication();
    handleManualFeed();
  });
  server.begin();
}

void loop() {
  server.handleClient();
  time_t now = time(nullptr);
  struct tm* ptm = localtime(&now);
  if (ptm->tm_year > 70) {
    for (int i = 0; i < 5; i++) {
      if (schedule[i].active) {
        if (ptm->tm_hour == schedule[i].h && ptm->tm_min == schedule[i].m) {
          if (!schedule[i].fedToday) { runFeeder(); schedule[i].fedToday = true; }
        } else if (schedule[i].fedToday && ptm->tm_min != schedule[i].m) { schedule[i].fedToday = false; }
      }
    }
  }
}

void stopServo() { feederServo.write(90); }
void runFeeder() {
  for (int i = 0; i < feedCycles; i++) {
    feederServo.write(180); delay(1000); stopServo(); delay(500);
  }
}

String getTimeString() {
  time_t now = time(nullptr);
  struct tm* ptm = localtime(&now);
  if (ptm->tm_year <= 70) return msg_sync[lang];
  char buf[20]; sprintf(buf, "%02d:%02d:%02d", ptm->tm_hour, ptm->tm_min, ptm->tm_sec);
  return String(buf);
}

void handleRoot() {
  String s = "<html><head><meta charset='UTF-8'><meta name='viewport' content='width=device-width, initial-scale=1'><style>body{font-family:sans-serif; text-align:center; background:#f4f4f4; margin:0; padding:10px;} .card{background:white; padding:20px; border-radius:10px; display:inline-block; max-width:400px; width:100%; box-shadow:0 4px 8px rgba(0,0,0,0.1);} .btn{display:inline-block; background:#4CAF50; color:white; padding:12px; text-decoration:none; border-radius:5px; margin:5px; border:none; cursor:pointer; font-size:16px;} .row{margin:10px 0; border-bottom:1px solid #eee; padding-bottom:5px; text-align:left;} label{font-weight:bold; display:inline-block; width:120px;} select, input{padding:5px; border-radius:3px; border:1px solid #ccc;}</style></head><body><div class='card'><h2>" + String(msg_title[lang]) + "</h2><p>" + String(msg_time[lang]) + ": <b style='color:#2196F3; font-size:1.2em;'>" + getTimeString() + "</b></p><form action='/save'><b>" + String(msg_sched[lang]) + ":</b><br>";
  for (int i = 0; i < 5; i++) {
    String val = schedule[i].active ? (schedule[i].h < 10 ? "0" + String(schedule[i].h) : String(schedule[i].h)) + ":" + (schedule[i].m < 10 ? "0" + String(schedule[i].m) : String(schedule[i].m)) : "";
    s += "<div class='row'><label>" + String(msg_slot[lang]) + " " + String(i+1) + ":</label><input type='time' name='t" + String(i) + "' value='" + val + "'></div>";
  }
  s += "<div class='row'><label>" + String(msg_portions[lang]) + ":</label><input type='number' name='c' min='1' max='10' value='"+String(feedCycles)+"' style='width:60px;'></div>";
  s += "<div class='row'><label>" + String(msg_lang[lang]) + ":</label><select name='l'><option value='0' "+String(lang==0?"selected":"")+">UA</option><option value='1' "+String(lang==1?"selected":"")+">EN</option></select></div>";
  s += "<div class='row'><label>" + String(msg_tz[lang]) + ":</label><select name='z' style='max-width:180px;'>";
  for(int i=0; i<TZ_COUNT; i++) s += "<option value='"+String(i)+"' "+String(tzIdx==i?"selected":"")+">"+String(tzNames[i])+"</option>";
  s += "</select></div>";
  s += "<div class='row'><label>" + String(msg_pass[lang]) + ":</label><input type='password' name='p' value='" + String(www_pass) + "'></div>";
  s += "<br><input type='submit' class='btn' value='" + String(msg_save[lang]) + "'></form><hr><a href='/feed_now' class='btn' style='background:#2196F3;'>" + String(msg_feednow[lang]) + "</a></div><p style='font-size:0.8em; color:#666;'>" + String(msg_hint[lang]) + "</p></body></html>";
  server.send(200, "text/html; charset=utf-8", s);
}

void handleSave() {
  feedCycles = server.arg("c").toInt(); lang = server.arg("l").toInt(); tzIdx = server.arg("z").toInt();
  String newPass = server.arg("p");
  if (newPass.length() > 0 && newPass.length() < 32) newPass.toCharArray(www_pass, 32);

  EEPROM.write(0, feedCycles); EEPROM.write(16, lang); EEPROM.write(17, tzIdx);
  for (int i = 0; i < 32; i++) EEPROM.write(20 + i, (i < newPass.length()) ? www_pass[i] : 0);

  for (int i = 0; i < 5; i++) {
    String t = server.arg("t" + String(i)); int addr = 1 + (i * 3);
    if (t.length() == 5) {
      schedule[i].h = t.substring(0, 2).toInt(); schedule[i].m = t.substring(3, 5).toInt(); schedule[i].active = true;
      EEPROM.write(addr, schedule[i].h); EEPROM.write(addr+1, schedule[i].m); EEPROM.write(addr+2, 1);
    } else {
      schedule[i].active = false; EEPROM.write(addr+2, 0);
    }
    schedule[i].fedToday = false;
  }
  EEPROM.commit();
  configTime(tzList[tzIdx], "pool.ntp.org", "time.nist.gov");
  String msg = "<html><head><meta charset='UTF-8'></head><body style='text-align:center; font-family:sans-serif;'><h3>" + String(msg_success[lang]) + "</h3><a href='/' style='text-decoration:none; color:#2196F3;'>" + String(msg_back[lang]) + "</a></body></html>";
  server.send(200, "text/html; charset=utf-8", msg);
}

void handleManualFeed() {
  runFeeder();
  String msg = "<html><head><meta charset='UTF-8'></head><body style='text-align:center; font-family:sans-serif;'><h3>" + String(msg_yummy[lang]) + "</h3><a href='/' style='text-decoration:none; color:#2196F3;'>" + String(msg_back[lang]) + "</a></body></html>";
  server.send(200, "text/html; charset=utf-8", msg);
}
