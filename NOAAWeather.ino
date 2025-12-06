#include "M5Cardputer.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <Preferences.h>

Preferences prefs;

// ================== WIFI CONFIG ==================
const char* ssid     = "SSID NAME";
const char* password = "SSID PASSWORD";

// ================== NWS CONFIG ===================
const char* host      = "api.weather.gov";
const int   httpsPort = 443;

char stationId[12] = "SISW1";  // default

// ================== UPDATE & ALARM CONFIG ========
const unsigned long UPDATE_INTERVAL = 10UL * 60UL * 1000UL;
const float WIND_ALARM_THRESHOLD_MPH = 20.0;

unsigned long lastUpdate = 0;

// ================== DATA STRUCT ==================
struct WindData {
  double speedMps   = NAN;
  double gustMps    = NAN;
  double direction  = NAN;
  bool   valid      = false;
};

// ================== HELPERS ======================
String degToCompass(double deg) {
  if (isnan(deg)) return "N/A";
  const char* dirs[] = {"N","NNE","NE","ENE","E","ESE","SE","SSE",
                        "S","SSW","SW","WSW","W","WNW","NW","NNW"};
  int idx = (int)((deg + 11.25) / 22.5) % 16;
  return String(dirs[idx]);
}

double mpsToMph(double mps) {
  return isnan(mps) ? NAN : mps * 2.23694;
}

// ================== DISPLAY ======================
void drawHeader(const char* status) {
  M5Cardputer.Display.clear();
  M5Cardputer.Display.setCursor(0, 0);
  M5Cardputer.Display.setTextSize(1);
  M5Cardputer.Display.setTextColor(GREEN);
  M5Cardputer.Display.println("NOAA Wind Monitor");
  M5Cardputer.Display.setTextColor(WHITE);
  M5Cardputer.Display.print("Station: "); M5Cardputer.Display.println(stationId);
  M5Cardputer.Display.println("---------------------------");
  M5Cardputer.Display.println(status);
  M5Cardputer.Display.println();
}

void drawWindData(const WindData& wd) {
  M5Cardputer.Display.setTextSize(2);
  M5Cardputer.Display.setTextColor(WHITE);

  M5Cardputer.Display.print("Speed: ");
  isnan(wd.speedMps) ? M5Cardputer.Display.println("N/A") : 
    M5Cardputer.Display.println(String(mpsToMph(wd.speedMps), 1) + " mph");

  M5Cardputer.Display.print("Gust : ");
  isnan(wd.gustMps) ? M5Cardputer.Display.println("N/A") : 
    M5Cardputer.Display.println(String(mpsToMph(wd.gustMps), 1) + " mph");

  M5Cardputer.Display.print("Dir  : ");
  if (isnan(wd.direction)) M5Cardputer.Display.println("N/A");
  else {
    M5Cardputer.Display.print((int)wd.direction);
    M5Cardputer.Display.print((char)247);
    M5Cardputer.Display.print(" ");
    M5Cardputer.Display.println(degToCompass(wd.direction));
  }
}

// ================== KEYBOARD INPUT (FIXED!) ======
void enterStationId() {
  M5Cardputer.Display.clear();
  M5Cardputer.Display.setTextSize(1);
  M5Cardputer.Display.setCursor(0, 10);
  M5Cardputer.Display.println("Enter NOAA Station ID");
  M5Cardputer.Display.println("(e.g. SISW1, 41002, KSEA)");
  M5Cardputer.Display.println();
  M5Cardputer.Display.print("> ");

  String input = "";

  while (true) {
    M5Cardputer.update();
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed()) {
      auto keys = M5Cardputer.Keyboard.keysState();

      // === ENTER key pressed ===
      if (keys.enter) {
        if (input.length() > 0) {
          input.toUpperCase();
          input.toCharArray(stationId, sizeof(stationId));
          prefs.putString("stationId", input);
          M5Cardputer.Display.clear();
          M5Cardputer.Display.setCursor(20, 60);
          M5Cardputer.Display.println("Saved: " + input);
          delay(1500);
          return;
        }
      }

      // === BACKSPACE ===
      if (keys.del && input.length() > 0) {
        input.remove(input.length() - 1);
      }

      // === REGULAR CHARACTERS (this is the fix!) ===
      for (char c : keys.word) {           // <-- iterate over vector<char>
        if (isAlphaNumeric(c) || c == '_') // allow only valid chars
          input += c;
      }

      // Redraw input line
      M5Cardputer.Display.fillRect(0, 70, 240, 30, BLACK);
      M5Cardputer.Display.setCursor(10, 80);
      M5Cardputer.Display.print(input);
      M5Cardputer.Display.print("_");
    }
    delay(10);
  }
}

// ================== ALARM ========================
void playWindAlarm() {
  for (int i = 0; i < 8; i++) {
    M5Cardputer.Speaker.tone(2200, 200); delay(250);
    M5Cardputer.Speaker.tone(900, 200);  delay(250);
  }
}

void checkAndAlarm(const WindData& wd) {
  double speedMph = mpsToMph(wd.speedMps);
  if (!isnan(speedMph) && speedMph >= WIND_ALARM_THRESHOLD_MPH)
    playWindAlarm();
}

// ================== NWS FETCH ====================
bool fetchWindData(WindData& out) {
  WiFiClientSecure client;
  client.setInsecure();

  String url = "/stations/" + String(stationId) + "/observations/latest";

  if (!client.connect(host, httpsPort)) return false;

  client.print(String("GET ") + url + " HTTP/1.1\r\n" +
               "Host: " + host + "\r\n" +
               "User-Agent: Cardputer-WindMonitor (you@example.com)\r\n" +
               "Accept: application/geo+json\r\n" +
               "Accept-Encoding: identity\r\n" +
               "Connection: close\r\n\r\n");

  unsigned long timeout = millis();
  while (!client.available() && millis() - timeout < 8000) delay(10);
  if (!client.available()) { client.stop(); return false; }

  while (client.connected()) {
    String line = client.readStringUntil('\n');
    if (line == "\r") break;
  }

  String payload;
  while (client.available()) payload += client.readString();
  client.stop();

  StaticJsonDocument<16384> doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok) return false;

  JsonObject p = doc["properties"];
  out.speedMps  = p["windSpeed"]["value"]   | NAN;
  out.gustMps   = p["windGust"]["value"]    | NAN;
  out.direction = p["windDirection"]["value"] | NAN;
  out.valid = true;
  return true;
}

// ================== WIFI CONNECT =================
void connectWiFi() {
  drawHeader("Connecting WiFi...");
  WiFi.begin(ssid, password);
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts++ < 40) delay(500);
  drawHeader(WiFi.status() == WL_CONNECTED ? "WiFi Connected" : "WiFi FAILED");
}

// ================== SETUP / LOOP =================
void setup() {
  auto cfg = M5.config();
  M5Cardputer.begin(cfg);
  M5Cardputer.Display.setRotation(1);
  Serial.begin(115200);

  prefs.begin("windmon", false);
  String saved = prefs.getString("stationId", "");
  if (saved.length() > 0) {
    saved.toUpperCase();
    saved.toCharArray(stationId, sizeof(stationId));
  } else {
    enterStationId();
  }

  drawHeader("Booting...");
  connectWiFi();

  if (WiFi.status() == WL_CONNECTED) {
    WindData wd;
    if (fetchWindData(wd)) {
      drawHeader("Latest observation:");
      drawWindData(wd);
      checkAndAlarm(wd);
    }
  }
  lastUpdate = millis();
}

void loop() {
  M5Cardputer.update();

  // Long-press Fn key (>3 sec) to change station
  static bool holding = false;
  static unsigned long pressTime = 0;
  bool fnPressed = M5Cardputer.Keyboard.isKeyPressed(KEY_FN) || 
                   M5Cardputer.Keyboard.isKeyPressed(',');

  if (fnPressed && !holding) {
    holding = true;
    pressTime = millis();
  } else if (!fnPressed && holding) {
    holding = false;
  } else if (holding && millis() - pressTime > 3000) {
    enterStationId();
    holding = false;
    delay(500);
  }

  if (millis() - lastUpdate >= UPDATE_INTERVAL) {
    lastUpdate = millis();
    if (WiFi.status() != WL_CONNECTED) connectWiFi();
    if (WiFi.status() == WL_CONNECTED) {
      WindData wd;
      if (fetchWindData(wd)) {
        drawHeader("Latest observation:");
        drawWindData(wd);
        checkAndAlarm(wd);
      } else {
        drawHeader("Fetch failed");
      }
    }
  }
  delay(50);
}