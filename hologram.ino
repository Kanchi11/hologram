/*
  HOLOGRAM DISPLAY - STEP 3: Clock + Room temp + Flight radar + Flight card + US (hologram photo) + framed photo
  Board: ELEGOO ESP-32 kit  ->  Arduino IDE: Tools > Board > esp32 > "ESP32 Dev Module"

  ---------------- WIRING (same as step 1) ----------------
  OLED   GND -> - rail, VCC -> + rail, SCL -> D22, SDA -> D21
  DHT11  S -> D4, middle (+) -> + rail, - -> - rail      (optional)
  Rails  ESP32 3V3 -> + rail, ESP32 GND -> - rail
  Button D32 + GND                                       (optional)

  ---------------- LIBRARIES ----------------
  Already installed:  Adafruit SSD1306, Adafruit GFX, DHT sensor library, Adafruit Unified Sensor
  NEW - install this one:  "ArduinoJson" by Benoit Blanchon (version 7.x)

  ---------------- FLIGHT DATA ----------------
  Live aircraft positions come from free community services (adsb.lol, adsb.fi, airplanes.live).
  Routes come from adsb.lol's free route service, which checks each route is plausible.
  The radar is centred on central Cary, NC. Planes keep moving smoothly between
  updates using their speed and heading.
*/

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <DHT.h>
#include <Preferences.h>

// ================= YOUR SETTINGS =================
// Wi-Fi name/password live in secrets.h (private, not uploaded). Copy secrets.example.h to start.
#if __has_include("secrets.h")
  #include "secrets.h"
#else
  #include "secrets.example.h"
#endif
const char* TIMEZONE       = "EST5EDT,M3.2.0,M11.1.0";  // US Eastern, handles daylight saving
const char* CITY_NAME      = "CARY";
const bool  USE_FAHRENHEIT = true;

const float HOME_LAT       = 35.79;    // central Cary, NC
const float HOME_LON       = -78.78;
const int   RADAR_RANGE_NM = 25;       // radar radius in nautical miles (try 10-25)
const uint32_t FLIGHT_REFRESH_MS = 60000;  // ask for new flight data every 60 s

// Screen direction for the hologram: 0 = normal, 1 = mirror (left-right),
// 2 = flip (top-bottom), 3 = rotate 180, -1 = use whatever the button last chose
const int   SCREEN_ORIENTATION = 1;

const char* US_TEXT       = "US";    // text under the heart (max 4 letters fits)

// how long each screen stays up (ms): clock, room, radar, flight card, us (hologram), photo (normal)
const uint32_t SCREEN_TIMES[] = { 6000, 6000, 12000, 10000, 8000, 8000 };
// =================================================

const int PIN_DHT    = 4;
const int PIN_BUTTON = 32;

Adafruit_SSD1306 display(128, 64, &Wire, -1);
DHT dht(PIN_DHT, DHT11);
Preferences prefs;

enum Screen { SCREEN_CLOCK, SCREEN_ROOM, SCREEN_RADAR, SCREEN_FLIGHT, SCREEN_US, SCREEN_PHOTO, SCREEN_COUNT };

// Pictures: your own photos.h if present (private), otherwise the placeholders
#if __has_include("photos.h")
  #include "photos.h"
#else
  #include "photos.example.h"
#endif
int currentScreen = SCREEN_CLOCK;
uint32_t screenStart = 0;

// 0 = normal, 1 = mirror left-right, 2 = flip top-bottom, 3 = rotate 180
int orientation = 0;
uint32_t popupUntil = 0;

float tempC = NAN, humidity = NAN;
uint32_t lastDhtRead = 0;

// ---------- flight data ----------
struct Plane {
  char  flight[9];   // callsign, e.g. DAL1234
  float dx, dy;      // nautical miles east / north of home at fetch time
  int   alt;         // feet (0 = on the ground)
  int   spd;         // ground speed, knots
  int   track;       // heading over ground, degrees
  char  type[5];     // ICAO aircraft type, e.g. B738
  char  desc[22];    // aircraft description, e.g. BOEING 737-800 (if the service sends it)
  bool  known;       // true = airline flight with a known route (only these are shown)
  char  airline[24]; // e.g. Delta Air Lines
  char  flightNo[9]; // e.g. DL1234
  char  from[5];     // e.g. RDU
  char  to[5];       // e.g. ATL
};

// airline + route for one callsign, looked up from adsb.lol
struct RouteInfo {
  char callsign[9];
  bool found;
  char airline[24];
  char flightNo[9];
  char from[5];
  char to[5];
};

// remembers answers so each flight is only asked about once (also remembers "no route")
const int CACHE_SIZE = 40;
RouteInfo routeCache[CACHE_SIZE];
int cacheNext = 0;

RouteInfo* findRoute(const char* cs) {
  for (int i = 0; i < CACHE_SIZE; i++)
    if (routeCache[i].callsign[0] && strcmp(routeCache[i].callsign, cs) == 0) return &routeCache[i];
  return nullptr;
}

// airline names + 2-letter flight codes for the callsign prefix (add more if you like)
struct AirlineName { const char* icao; const char* iata; const char* name; };
const AirlineName AIRLINES[] = {
  {"AAL","AA","American Airlines"}, {"DAL","DL","Delta Air Lines"},   {"UAL","UA","United Airlines"},
  {"SWA","WN","Southwest"},         {"JBU","B6","JetBlue"},           {"ASA","AS","Alaska Airlines"},
  {"NKS","NK","Spirit"},            {"FFT","F9","Frontier"},          {"AAY","G4","Allegiant"},
  {"MXY","MX","Breeze Airways"},    {"SCX","SY","Sun Country"},       {"HAL","HA","Hawaiian"},
  {"SKW","OO","SkyWest"},           {"RPA","YX","Republic Airways"},  {"ENY","MQ","Envoy Air"},
  {"EDV","9E","Endeavor Air"},      {"PDT","PT","Piedmont Airlines"}, {"JIA","OH","PSA Airlines"},
  {"ASH","YV","Mesa Airlines"},     {"GJS","G7","GoJet"},             {"QXE","QX","Horizon Air"},
  {"CPZ","C5","CommuteAir"},        {"AWI","ZW","Air Wisconsin"},     {"FDX","FX","FedEx"},
  {"UPS","5X","UPS Airlines"},      {"GTI","5Y","Atlas Air"},         {"ABX","GB","ABX Air"},
  {"ACA","AC","Air Canada"},        {"JZA","QK","Air Canada Jazz"},   {"WJA","WS","WestJet"},
  {"BAW","BA","British Airways"},   {"VIR","VS","Virgin Atlantic"},   {"DLH","LH","Lufthansa"},
  {"AFR","AF","Air France"},        {"KLM","KL","KLM"},               {"IBE","IB","Iberia"},
  {"AMX","AM","Aeromexico"},        {"VOI","Y4","Volaris"},           {"CMP","CM","Copa Airlines"},
  {"TAP","TP","TAP Air Portugal"},  {"EIN","EI","Aer Lingus"},        {"UAE","EK","Emirates"},
  {"QTR","QR","Qatar Airways"},     {"THY","TK","Turkish Airlines"},  {"ICE","FI","Icelandair"},
};

// returns the position in AIRLINES, or -1 if the airline isn't in the list
int findAirline(const char* callsign) {
  for (int i = 0; i < (int)(sizeof(AIRLINES) / sizeof(AIRLINES[0])); i++)
    if (strncmp(callsign, AIRLINES[i].icao, 3) == 0) return i;
  return -1;
}

// Ask adsb.lol for routes of several flights at once. Sending each plane's position lets
// adsb.lol check the route is "plausible" for where the plane really is.
void lookupRoutes(struct Plane* list, int n) {
  JsonDocument req;
  JsonArray arr = req["planes"].to<JsonArray>();
  int asked = 0;
  float cosLat = cos(HOME_LAT * DEG_TO_RAD);
  for (int i = 0; i < n && asked < 20; i++) {
    Plane& p = list[i];
    if (p.alt <= 0 || strcmp(p.flight, "------") == 0 || findRoute(p.flight)) continue;
    JsonObject o = arr.add<JsonObject>();
    o["callsign"] = p.flight;
    o["lat"] = HOME_LAT + p.dy / 60.0;
    o["lng"] = HOME_LON + p.dx / (60.0 * cosLat);
    asked++;
  }
  if (asked == 0) return;

  String body;
  serializeJson(req, body);

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.setTimeout(10000);
  if (!http.begin(client, "https://api.adsb.lol/api/0/routeset")) return;
  http.setUserAgent("Mozilla/5.0 (ESP32 hologram radar)");
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(body);
  bool okCode = (code == 200 || code == 201);   // adsb.lol answers 201 for route lookups
  String resp = okCode ? http.getString() : String();
  http.end();
  if (!okCode) {
    Serial.printf("  route lookup failed, HTTP %d\n", code);
    return;
  }
  Serial.print("  routes reply (start): ");
  Serial.println(resp.substring(0, 200));

  JsonDocument doc;
  if (deserializeJson(doc, resp)) { Serial.println("  route reply not readable"); return; }

  // first remember every flight we asked about as "no route" ...
  for (JsonObject o : arr) {
    RouteInfo& r = routeCache[cacheNext];
    r = RouteInfo{};
    strlcpy(r.callsign, o["callsign"] | "", sizeof(r.callsign));
    cacheNext = (cacheNext + 1) % CACHE_SIZE;
  }
  // ... then fill in the ones adsb.lol knows and says are plausible
  for (JsonObject v : doc.as<JsonArray>()) {
    const char* cs = v["callsign"] | "";
    const char* codes = v["_airport_codes_iata"] | "";       // e.g. "RDU-ATL"
    bool plausible = v["plausible"].is<bool>() ? v["plausible"].as<bool>()
                                               : ((v["plausible"] | 0) != 0);
    RouteInfo* r = findRoute(cs);
    if (!r) continue;
    if (!plausible || strlen(codes) < 7 || strstr(codes, "unknown")) {
      Serial.printf("  route %s: hidden (%s%s)\n", cs, codes[0] ? codes : "no route",
                    plausible ? "" : ", not plausible");
      continue;
    }
    // first airport = origin, last airport = destination
    const char* dash = strrchr(codes, '-');
    strlcpy(r->from, codes, min((int)sizeof(r->from), 4));
    strlcpy(r->to, dash + 1, sizeof(r->to));

    int ai = findAirline(cs);
    const AirlineName* al = (ai >= 0) ? &AIRLINES[ai] : nullptr;
    strlcpy(r->airline, al ? al->name : (v["airline_code"] | ""), sizeof(r->airline));
    if (al) snprintf(r->flightNo, sizeof(r->flightNo), "%s%s", al->iata, cs + 3);
    else    strlcpy(r->flightNo, cs, sizeof(r->flightNo));
    r->found = r->airline[0] != 0;   // only airline flights
    Serial.printf("  route %s: %s %s->%s\n", cs, r->flightNo, r->from, r->to);
  }
}

// mark which planes are airline flights with a known, plausible route
void enrichRoutes(struct Plane* list, int n) {
  lookupRoutes(list, n);
  for (int i = 0; i < n; i++) {
    Plane& p = list[i];
    p.known = false;
    RouteInfo* r = findRoute(p.flight);
    if (r && r->found) {
      p.known = true;
      strlcpy(p.airline,  r->airline,  sizeof(p.airline));
      strlcpy(p.flightNo, r->flightNo, sizeof(p.flightNo));
      strlcpy(p.from, r->from, sizeof(p.from));
      strlcpy(p.to,   r->to,   sizeof(p.to));
    }
  }
}

const int MAX_PLANES = 24;
Plane planes[MAX_PLANES];
int planeCount = 0;
bool flightsLoaded = false;
char flightStatus[24] = "Loading...";   // shown on the radar until data arrives
uint32_t lastFlightUpdate = 0;
SemaphoreHandle_t planeMutex;

// Free, community-run flight data services. If one refuses, the next one is tried.
// All of them return the same "readsb" format.
// Free, community-run flight data services. If one fails, the next one is tried.
// "stream" = read the reply piece by piece (uses very little memory). adsb.fi and
// airplanes.live allow that; adsb.lol insists on HTTP/1.1, so it's read in one go and
// only used as a backup.
struct FlightSource { const char* fmt; bool stream; };
const FlightSource FLIGHT_SOURCES[] = {
  { "https://opendata.adsb.fi/api/v2/lat/%.4f/lon/%.4f/dist/%d", true  },
  { "https://api.adsb.lol/v2/lat/%.4f/lon/%.4f/dist/%d",         false },
  { "https://api.airplanes.live/v2/point/%.4f/%.4f/%d",          true  },
};
const int NUM_SOURCES = sizeof(FLIGHT_SOURCES) / sizeof(FLIGHT_SOURCES[0]);
int sourceIndex = 0;   // remembers which service worked last

bool fetchFlights() {
  // build the filter once: keep only the fields we use (aircraft list may be "ac" or "aircraft")
  JsonDocument filter;
  for (const char* key : { "ac", "aircraft" }) {
    filter[key][0]["flight"]   = true;
    filter[key][0]["lat"]      = true;
    filter[key][0]["lon"]      = true;
    filter[key][0]["alt_baro"] = true;
    filter[key][0]["gs"]       = true;
    filter[key][0]["track"]    = true;
    filter[key][0]["t"]        = true;
    filter[key][0]["desc"]     = true;
  }

  JsonDocument doc;
  bool got = false;
  for (int attempt = 0; attempt < NUM_SOURCES && !got; attempt++) {
    char url[128];
    const FlightSource& src = FLIGHT_SOURCES[sourceIndex];
    snprintf(url, sizeof(url), src.fmt, HOME_LAT, HOME_LON, RADAR_RANGE_NM);

    WiFiClientSecure client;
    client.setInsecure();               // skip certificate check (fine for public data)
    HTTPClient http;
    http.setTimeout(15000);
    if (src.stream) http.useHTTP10(true);   // plain stream, parsed while downloading
    Serial.print("Fetching flights: ");
    Serial.println(url);
    Serial.printf("  free memory: %u bytes\n", ESP.getFreeHeap());

    if (http.begin(client, url)) {
      http.setUserAgent("Mozilla/5.0 (ESP32 hologram radar)");
      http.addHeader("Accept", "application/json");
      int code = http.GET();
      if (code == 200) {
        DeserializationError err;
        if (src.stream) {
          err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
        } else {
          int size = http.getSize();
          if (size > (int)(ESP.getMaxAllocHeap() / 2)) {
            Serial.printf("  reply too big for memory (%d bytes) - lower RADAR_RANGE_NM\n", size);
            err = DeserializationError::NoMemory;
          } else {
            String payload = http.getString();
            err = deserializeJson(doc, payload, DeserializationOption::Filter(filter));
          }
        }
        if (!err) got = true;
        else {
          Serial.print("  JSON error: ");
          Serial.println(err.c_str());
          snprintf(flightStatus, sizeof(flightStatus), "Data err");
        }
      } else {
        Serial.printf("  failed, HTTP %d\n", code);
        snprintf(flightStatus, sizeof(flightStatus), "Error %d", code);
      }
      http.end();
    }
    if (!got) sourceIndex = (sourceIndex + 1) % NUM_SOURCES;   // try the next service
  }
  if (!got) return false;

  JsonArray list = doc["ac"].is<JsonArray>() ? doc["ac"].as<JsonArray>()
                                             : doc["aircraft"].as<JsonArray>();

  Plane tmp[MAX_PLANES];
  int n = 0;
  float cosLat = cos(HOME_LAT * DEG_TO_RAD);

  for (JsonObject ac : list) {
    if (n >= MAX_PLANES) break;
    if (!ac["lat"].is<float>() || !ac["lon"].is<float>()) continue;

    Plane& p = tmp[n];
    strlcpy(p.flight, ac["flight"] | "", sizeof(p.flight));
    for (int i = strlen(p.flight) - 1; i >= 0 && p.flight[i] == ' '; i--) p.flight[i] = 0;
    if (p.flight[0] == 0) strcpy(p.flight, "------");

    p.dy    = (ac["lat"].as<float>() - HOME_LAT) * 60.0;
    p.dx    = (ac["lon"].as<float>() - HOME_LON) * 60.0 * cosLat;
    p.alt   = ac["alt_baro"].is<int>() ? ac["alt_baro"].as<int>() : 0;  // "ground" -> 0
    p.spd   = (int)(ac["gs"] | 0.0f);
    p.track = (int)(ac["track"] | 0.0f);
    strlcpy(p.type, ac["t"] | "", sizeof(p.type));
    strlcpy(p.desc, ac["desc"] | "", sizeof(p.desc));
    n++;
  }

  // sort closest first
  for (int i = 1; i < n; i++) {
    Plane key = tmp[i];
    float kd = key.dx * key.dx + key.dy * key.dy;
    int j = i - 1;
    while (j >= 0 && (tmp[j].dx * tmp[j].dx + tmp[j].dy * tmp[j].dy) > kd) {
      tmp[j + 1] = tmp[j];
      j--;
    }
    tmp[j + 1] = key;
  }

  enrichRoutes(tmp, n);

  xSemaphoreTake(planeMutex, portMAX_DELAY);
  memcpy(planes, tmp, sizeof(Plane) * n);
  planeCount = n;
  flightsLoaded = true;
  lastFlightUpdate = millis();
  xSemaphoreGive(planeMutex);

  int known = 0;
  for (int i = 0; i < n; i++) if (tmp[i].known) known++;
  Serial.printf("Flights updated: %d aircraft within %d nm, %d airline flights shown\n", n, RADAR_RANGE_NM, known);
  return true;
}

// runs on the other CPU core so the display never freezes while downloading
void flightTask(void*) {
  for (;;) {
    bool ok = false;
    if (WiFi.status() == WL_CONNECTED) ok = fetchFlights();
    else strcpy(flightStatus, "No WiFi");

    // after a success wait the normal time; after a failure retry in 10 s
    vTaskDelay(pdMS_TO_TICKS(ok ? FLIGHT_REFRESH_MS : 10000));
  }
}

// ---------- display helpers ----------
void applyOrientation() {
  bool mirrorX = (orientation == 1 || orientation == 3);
  bool mirrorY = (orientation == 2 || orientation == 3);
  display.ssd1306_command(mirrorX ? 0xA0 : 0xA1);  // segment remap = left/right
  display.ssd1306_command(mirrorY ? 0xC0 : 0xC8);  // COM scan direction = top/bottom
}

void drawCentered(const String& s, int y, int size) {
  display.setTextSize(size);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  display.setCursor((128 - w) / 2, y);
  display.print(s);
}

// Header sits in the top 16 rows (the yellow strip on two-colour OLEDs)
void drawHeader(const String& left, const String& right) {
  display.setTextSize(1);
  display.setCursor(0, 4);
  display.print(left);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(right, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(128 - w, 4);
  display.print(right);
  display.drawFastHLine(0, 14, 128, SSD1306_WHITE);
}

void drawPageDots() {
  int startX = 64 - (SCREEN_COUNT * 6) / 2;
  for (int i = 0; i < SCREEN_COUNT; i++) {
    int cx = startX + i * 6 + 2;
    if (i == currentScreen) display.fillCircle(cx, 61, 2, SSD1306_WHITE);
    else                    display.drawCircle(cx, 61, 1, SSD1306_WHITE);
  }
}

// ---------- screens ----------
void drawClock() {
  struct tm t;
  bool ok = getLocalTime(&t, 10);

  char dateBuf[16] = "No time yet";
  if (ok) strftime(dateBuf, sizeof(dateBuf), "%a %b %e", &t);
  drawHeader(CITY_NAME, dateBuf);

  char timeBuf[8] = "--:--";
  const char* ampm = "";
  if (ok) {
    int h = t.tm_hour % 12;
    if (h == 0) h = 12;
    snprintf(timeBuf, sizeof(timeBuf), "%d:%02d", h, t.tm_min);
    ampm = (t.tm_hour < 12) ? "AM" : "PM";
  }

  display.setTextSize(3);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(timeBuf, 0, 0, &x1, &y1, &w, &h);
  int x = (128 - (int)(w + 2 + 12)) / 2;
  display.setCursor(x, 24);
  display.print(timeBuf);
  display.setTextSize(1);
  display.setCursor(x + w + 2, 24);
  display.print(ampm);

  if (ok) display.fillRect(0, 53, map(t.tm_sec, 0, 59, 0, 127), 2, SSD1306_WHITE);
}

void drawRoom() {
  drawHeader("ROOM", USE_FAHRENHEIT ? "DEG F" : "DEG C");
  if (isnan(tempC)) {
    drawCentered("Sensor?", 28, 2);
    return;
  }
  float temp = USE_FAHRENHEIT ? tempC * 9.0 / 5.0 + 32.0 : tempC;
  String tStr = String((int)round(temp));

  display.setTextSize(3);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(tStr, 0, 0, &x1, &y1, &w, &h);
  int x = (128 - (int)(w + 8 + 12)) / 2;
  display.setCursor(x, 20);
  display.print(tStr);
  display.drawCircle(x + w + 4, 22, 2, SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(x + w + 8, 20);
  display.print(USE_FAHRENHEIT ? "F" : "C");

  drawCentered(String("Humidity ") + String((int)round(humidity)) + "%", 49, 1);
}

// tiny airplane pointing along its heading (0 = north/up)
void drawPlaneIcon(int x, int y, int trackDeg) {
  float a = trackDeg * DEG_TO_RAD;
  float s = sin(a), c = cos(a);
  auto P = [&](float fx, float fy, int& ox, int& oy) {   // fx = right wing, fy = forward
    ox = x + (int)round(fx * c + fy * s);
    oy = y + (int)round(fx * s - fy * c);
  };
  int x1, y1, x2, y2;
  P(0, 3, x1, y1);    P(0, -3, x2, y2);   display.drawLine(x1, y1, x2, y2, SSD1306_WHITE); // body
  P(-3, 0, x1, y1);   P(3, 0, x2, y2);    display.drawLine(x1, y1, x2, y2, SSD1306_WHITE); // wings
  P(-1.5, -3, x1, y1); P(1.5, -3, x2, y2); display.drawLine(x1, y1, x2, y2, SSD1306_WHITE); // tail
}

void drawRadar() {
  const int cx = 31, cy = 32, R = 30;

  display.drawCircle(cx, cy, R, SSD1306_WHITE);
  display.drawCircle(cx, cy, R / 2, SSD1306_WHITE);
  display.fillCircle(cx, cy, 1, SSD1306_WHITE);
  float sweep = (millis() % 4000) / 4000.0 * TWO_PI;
  display.drawLine(cx, cy, cx + (int)(R * sin(sweep)), cy - (int)(R * cos(sweep)), SSD1306_WHITE);

  Plane local[MAX_PLANES];
  int n;
  bool loaded;
  uint32_t fetchedAt;
  xSemaphoreTake(planeMutex, portMAX_DELAY);
  n = planeCount;
  memcpy(local, planes, sizeof(Plane) * n);
  loaded = flightsLoaded;
  fetchedAt = lastFlightUpdate;
  xSemaphoreGive(planeMutex);

  // only airline flights with a known route
  int knownIdx[MAX_PLANES], k = 0;
  for (int i = 0; i < n; i++) if (local[i].known) knownIdx[k++] = i;

  float hours = (millis() - fetchedAt) / 3600000.0;
  int shown = (k > 0) ? knownIdx[(millis() / 3000) % k] : -1;

  for (int j = 0; j < k; j++) {
    Plane& p = local[knownIdx[j]];
    float a = p.track * DEG_TO_RAD;
    float ex = p.dx + p.spd * sin(a) * hours;
    float ey = p.dy + p.spd * cos(a) * hours;
    if (sqrt(ex * ex + ey * ey) > RADAR_RANGE_NM) continue;
    int px = cx + (int)(ex / RADAR_RANGE_NM * R);
    int py = cy - (int)(ey / RADAR_RANGE_NM * R);
    drawPlaneIcon(px, py, p.track);
    if (knownIdx[j] == shown && (millis() / 400) % 2 == 0) display.drawCircle(px, py, 6, SSD1306_WHITE);
  }

  display.setTextSize(1);
  display.setCursor(68, 0);
  display.print("RADAR ");
  display.print(RADAR_RANGE_NM);
  display.print("nm");
  display.drawFastHLine(66, 10, 62, SSD1306_WHITE);

  display.setCursor(68, 16);
  if (WiFi.status() != WL_CONNECTED) { display.print("No WiFi"); return; }
  if (!loaded)                       { display.print(flightStatus); return; }
  if (k == 0)                        { display.print("No flights"); display.setCursor(68, 28); display.print("right now"); return; }

  Plane& p = local[shown];
  display.print(p.flightNo);

  display.setCursor(68, 28);
  display.print(p.from);
  display.print(" > ");
  display.print(p.to);

  display.setCursor(68, 38);
  char buf[12];
  if (p.alt >= 1000) snprintf(buf, sizeof(buf), "%d,%03dft", p.alt / 1000, p.alt % 1000);
  else               snprintf(buf, sizeof(buf), "%dft", p.alt);
  display.print(buf);

  float a = p.track * DEG_TO_RAD;
  float ex = p.dx + p.spd * sin(a) * hours;
  float ey = p.dy + p.spd * cos(a) * hours;
  display.setCursor(68, 48);
  display.print(sqrt(ex * ex + ey * ey), 1);
  display.print("nm away");

  display.setCursor(68, 57);
  int pos = 0;
  for (int j = 0; j < k; j++) if (knownIdx[j] == shown) pos = j;
  display.print(pos + 1);
  display.print("/");
  display.print(k);
  display.print(" flights");
}



void drawPhoto() {
  display.drawRect(16, 0, 96, 64, SSD1306_WHITE);
  display.drawBitmap(18, 2, PHOTO_BITMAP, 92, 60, SSD1306_WHITE);
}

// little side-view jet (about 40x16), nose pointing right
void drawJet(int x, int y) {
  display.fillRoundRect(x + 4, y + 6, 31, 6, 3, SSD1306_WHITE);                 // body
  display.fillTriangle(x + 33, y + 6, x + 40, y + 9, x + 33, y + 11, SSD1306_WHITE); // nose
  display.fillTriangle(x + 4, y + 7, x + 13, y + 7, x + 4, y, SSD1306_WHITE);   // tail fin
  display.drawLine(x, y + 8, x + 6, y + 8, SSD1306_WHITE);                      // tail wing
  display.fillTriangle(x + 15, y + 10, x + 25, y + 10, x + 12, y + 16, SSD1306_WHITE); // wing
  for (int i = x + 13; i <= x + 30; i += 3) display.drawPixel(i, y + 8, SSD1306_BLACK); // windows
  display.drawLine(x + 34, y + 8, x + 36, y + 8, SSD1306_BLACK);                // cockpit
}

void drawFlightCard() {
  Plane local[MAX_PLANES];
  int n;
  xSemaphoreTake(planeMutex, portMAX_DELAY);
  n = planeCount;
  memcpy(local, planes, sizeof(Plane) * n);
  xSemaphoreGive(planeMutex);

  int knownIdx[MAX_PLANES], k = 0;
  for (int i = 0; i < n; i++) if (local[i].known) knownIdx[k++] = i;

  if (k == 0) {
    drawHeader("FLIGHTS", "");
    drawJet(44, 22);
    drawCentered("No flights right now", 50, 1);
    return;
  }

  // closest flight first; if there are more, switch every 5 seconds
  int which = ((millis() - screenStart) / 5000) % k;
  Plane& p = local[knownIdx[which]];

  String airline = String(p.airline);
  airline.toUpperCase();
  drawHeader(airline.substring(0, 21), "");

  int bob = ((millis() / 500) % 2) ? 1 : 0;
  drawJet(6, 17 + bob);
  int off = (millis() / 80) % 6;
  display.drawFastHLine(off / 2, 21 + bob, 3, SSD1306_WHITE);
  display.drawFastHLine((off + 3) % 6 / 2, 25 + bob, 3, SSD1306_WHITE);

  display.setTextSize(2);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(p.flightNo, 0, 0, &x1, &y1, &w, &h);
  bool small = w > 76;
  if (small) display.setTextSize(1);
  display.setCursor(50, small ? 22 : 19);
  display.print(p.flightNo);

  display.setTextSize(2);
  display.setCursor(4, 37);
  display.print(p.from);
  display.setCursor(88, 37);
  display.print(p.to);
  display.drawFastHLine(46, 44, 34, SSD1306_WHITE);
  display.fillTriangle(80, 40, 86, 44, 80, 48, SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(0, 56);
  String type = p.desc[0] ? String(p.desc) : String(p.type[0] ? p.type : "");
  display.print(type.substring(0, 14));
  char alt[10];
  snprintf(alt, sizeof(alt), "%dk ft", (p.alt + 500) / 1000);
  display.getTextBounds(alt, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(128 - w, 56);
  display.print(alt);
}

// heart shape made of two circles and a triangle
void drawHeart(int cx, int cy, int r) {
  display.fillCircle(cx - r, cy - r / 2, r, SSD1306_WHITE);
  display.fillCircle(cx + r, cy - r / 2, r, SSD1306_WHITE);
  display.fillTriangle(cx - 2 * r, cy, cx + 2 * r, cy, cx, cy + 2 * r + 1, SSD1306_WHITE);
}

void drawUs() {
  display.drawBitmap(0, 0, US_BITMAP, 96, 64, SSD1306_WHITE);

  // beating heart: big-small-big-pause, like a real heartbeat
  uint32_t phase = millis() % 1200;
  int r = (phase < 120 || (phase > 240 && phase < 360)) ? 5 : 4;
  drawHeart(112, 24, r);

  // little sparkles that twinkle around the heart
  if ((millis() / 300) % 2) { display.drawPixel(100, 10, SSD1306_WHITE); display.drawPixel(124, 38, SSD1306_WHITE); }
  else                      { display.drawPixel(124, 8, SSD1306_WHITE);  display.drawPixel(101, 37, SSD1306_WHITE); }

  display.setTextSize(1);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(US_TEXT, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(112 - w / 2, 48);
  display.print(US_TEXT);
}

void drawOrientationPopup() {
  const char* names[] = { "NORMAL", "MIRROR", "FLIP", "ROTATE 180" };
  drawHeader("HOLOGRAM", "SETUP");
  drawCentered(names[orientation], 24, 2);
  drawCentered("Hold button to change", 50, 1);
}

// ---------- button: short press = next screen, hold = mirror mode ----------
bool btnWasDown = false;
bool longHandled = false;
uint32_t btnDownAt = 0;

void handleButton() {
  bool down = (digitalRead(PIN_BUTTON) == LOW);
  uint32_t now = millis();

  if (down && !btnWasDown) { btnDownAt = now; longHandled = false; }

  if (down && !longHandled && now - btnDownAt > 1000) {
    orientation = (orientation + 1) % 4;
    applyOrientation();
    prefs.putInt("orient", orientation);
    popupUntil = now + 3000;
    longHandled = true;
  }

  if (!down && btnWasDown && !longHandled && now - btnDownAt > 40) {
    currentScreen = (currentScreen + 1) % SCREEN_COUNT;
    screenStart = now;
    popupUntil = 0;
  }
  btnWasDown = down;
}

// ---------- setup / loop ----------
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  Wire.begin(21, 22);

  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED not found - check wiring (SDA 21, SCL 22) and power");
    while (true) delay(1000);
  }

  prefs.begin("holo", false);
  orientation = (SCREEN_ORIENTATION >= 0) ? SCREEN_ORIENTATION : prefs.getInt("orient", 0);
  applyOrientation();

  display.setTextColor(SSD1306_WHITE);
  display.clearDisplay();
  drawCentered("HELLO", 18, 2);
  drawCentered("Connecting WiFi...", 46, 1);
  display.display();

  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(250);
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi connected, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("WiFi not connected yet - check name/password. Will keep trying.");
  }

  configTzTime(TIMEZONE, "pool.ntp.org", "time.nist.gov");

  planeMutex = xSemaphoreCreateMutex();
  xTaskCreatePinnedToCore(flightTask, "flights", 16384, NULL, 1, NULL, 0);

  screenStart = millis();
}

void loop() {
  uint32_t now = millis();
  handleButton();

  if (lastDhtRead == 0 || now - lastDhtRead > 3000) {
    lastDhtRead = now;
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    if (!isnan(t) && !isnan(h)) { tempC = t; humidity = h; }
  }

  if (now - screenStart > SCREEN_TIMES[currentScreen]) {
    currentScreen = (currentScreen + 1) % SCREEN_COUNT;
    screenStart = now;
  }

  display.clearDisplay();
  if (now < popupUntil) {
    drawOrientationPopup();
  } else if (currentScreen == SCREEN_CLOCK) {
    drawClock();
    drawPageDots();
  } else if (currentScreen == SCREEN_ROOM) {
    drawRoom();
    drawPageDots();
  } else if (currentScreen == SCREEN_RADAR) {
    drawRadar();          // radar uses the full screen, no page dots
  } else if (currentScreen == SCREEN_FLIGHT) {
    drawFlightCard();
  } else if (currentScreen == SCREEN_US) {
    drawUs();
  } else {
    drawPhoto();
  }
  display.display();
  delay(20);
}