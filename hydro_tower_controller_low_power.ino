#include <Arduino.h>
#include <DHT.h>
#include <OneWire.h>
#include <DallasTemperature.h>
#include <WiFiNINA.h>
#include <string.h>


constexpr uint8_t DHT_PIN = 7;
// D6 is LED_BUILTIN on MKR WiFi 1010; keep the OneWire sensor on free pin D5.
constexpr uint8_t WATER_TEMP_PIN = 5;
constexpr uint8_t SONAR_TRIG_PIN = 14;
constexpr uint8_t SONAR_ECHO_PIN = 13;
constexpr uint8_t PUMP_PIN = 0;

// Router credentials are used only when USE_WIFI_ACCESS_POINT is set to false.
const char WIFI_SSID[] = "YOUR_WIFI_SSID";
const char WIFI_PASSWORD[] = "YOUR_WIFI_PASSWORD";

// Direct test network: no router or home Wi-Fi credentials are needed.
constexpr bool USE_WIFI_ACCESS_POINT = true;
const char AP_SSID[] = "HydroTower-Test";
const char AP_PASSWORD[] = "TowerTest123";
constexpr bool ENABLE_WIFI_LOW_POWER = true;

constexpr uint32_t DEFAULT_SENSOR_INTERVAL_MS = 5UL * 60UL * 1000UL;
constexpr uint32_t DEFAULT_WATERING_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;
constexpr uint32_t DEFAULT_WATERING_DURATION_MS = 45UL * 1000UL;
constexpr uint32_t WATER_LEVEL_CHECK_MS = 1000UL;
constexpr uint32_t ALARM_LED_BLINK_MS = 500UL;
constexpr uint32_t WIFI_RETRY_MS = 15000UL;
constexpr float DEFAULT_MAX_SAFE_DISTANCE_CM = 18.0f;
constexpr float EMA_ALPHA = 0.30f;

DHT dht(DHT_PIN, DHT11);
OneWire oneWire(WATER_TEMP_PIN);
DallasTemperature waterTemperatureSensor(&oneWire);
WiFiServer server(80);

struct Configuration {
  uint32_t sensorIntervalMs = DEFAULT_SENSOR_INTERVAL_MS;
  uint32_t wateringIntervalMs = DEFAULT_WATERING_INTERVAL_MS;
  uint32_t wateringDurationMs = DEFAULT_WATERING_DURATION_MS;
  float maxSafeDistanceCm = DEFAULT_MAX_SAFE_DISTANCE_CM;
} config;

struct Measurements {
  float humidity = NAN;
  float airTemperatureC = NAN;
  float waterTemperatureC = NAN;
  float waterDistanceCm = NAN;
  bool dhtValid = false;
  bool waterTemperatureValid = false;
  bool waterLevelValid = false;
  bool filterInitialized = false;
} measurements;

constexpr uint8_t HISTORY_SIZE = 20;
struct HistoryEntry {
  float airTemperatureC;
  float waterDistanceCm;
  uint32_t timeSeconds;
  uint8_t humidityPercent; // 0..100, 255 means unavailable
};
HistoryEntry history[HISTORY_SIZE];
uint8_t historyHead = 0;
uint8_t historyCount = 0;

bool pumpRunning = false;
bool serverStarted = false;
bool accessPointStarted = false;
bool wifiWasConnected = false;
bool waterDistanceAlarmActive = false;
bool waterDistanceAlarmAcknowledged = false;
bool waterDistanceOutOfRange = false;
bool waterDistanceAlarmSuppressedUntilSafe = false;
bool pendingWatering = false;
float waterDistanceAlarmTriggeredAtCm = NAN;
bool alarmLedState = false;
uint32_t lastAlarmLedToggleAt = 0;
uint32_t pumpStartedAt = 0;
uint32_t nextWateringAt = 0;
uint32_t lastSensorReadAt = 0;
uint32_t lastWaterLevelCheckAt = 0;
uint32_t lastWifiAttemptAt = 0;
String latestAlarm = "No alarms";

// Bare-metal control of the board's built-in alarm LED.
void configureAlarmLedRegisterLevel() {
  const uint32_t pinMask = 1ul << g_APinDescription[LED_BUILTIN].ulPin;
  const uint32_t portGroup = g_APinDescription[LED_BUILTIN].ulPort;
  PORT->Group[portGroup].OUTCLR.reg = pinMask;
  PORT->Group[portGroup].DIRSET.reg = pinMask;
}

void setAlarmLedRegisterLevel(bool enabled) {
  const uint32_t pinMask = 1ul << g_APinDescription[LED_BUILTIN].ulPin;
  const uint32_t portGroup = g_APinDescription[LED_BUILTIN].ulPort;
  if (enabled) {
    PORT->Group[portGroup].OUTSET.reg = pinMask;
  } else {
    PORT->Group[portGroup].OUTCLR.reg = pinMask;
  }
}

// Bare-metal GPIO setup and control for the pump driver on SAMD21.
// The external driver stage must provide the pump current path and flyback protection.
void configurePumpPinRegisterLevel() {
  const uint32_t pinMask = 1ul << g_APinDescription[PUMP_PIN].ulPin;
  const uint32_t portGroup = g_APinDescription[PUMP_PIN].ulPort;
  PORT->Group[portGroup].OUTCLR.reg = pinMask;
  PORT->Group[portGroup].DIRSET.reg = pinMask;
}

void setPumpOutput(bool enabled) {
  const uint32_t pinMask = 1ul << g_APinDescription[PUMP_PIN].ulPin;
  const uint32_t portGroup = g_APinDescription[PUMP_PIN].ulPort;
  if (enabled) {
    PORT->Group[portGroup].OUTSET.reg = pinMask;
  } else {
    PORT->Group[portGroup].OUTCLR.reg = pinMask;
  }
  pumpRunning = enabled;
}

float readDistanceOnceCm() {
  digitalWrite(SONAR_TRIG_PIN, LOW);
  delayMicroseconds(3);
  digitalWrite(SONAR_TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(SONAR_TRIG_PIN, LOW);
  const unsigned long echoTime = pulseIn(SONAR_ECHO_PIN, HIGH, 25000UL);
  Serial.print("HC-SR04 echo pulse: ");
  Serial.print(echoTime);
  Serial.print(" us");
  if (echoTime == 0) {
    Serial.println(" (no echo)");
    return NAN;
  }
  const float distanceCm = static_cast<float>(echoTime) * 0.0343f / 2.0f;
  Serial.print(" -> ");
  Serial.print(distanceCm, 1);
  Serial.println(" cm");
  return distanceCm;
}

float medianOfThree(float a, float b, float c) {
  float values[3];
  uint8_t count = 0;
  if (!isnan(a) && a > 1.0f && a < 400.0f) values[count++] = a;
  if (!isnan(b) && b > 1.0f && b < 400.0f) values[count++] = b;
  if (!isnan(c) && c > 1.0f && c < 400.0f) values[count++] = c;
  if (count < 2) return NAN;
  for (uint8_t i = 0; i < count; i++) {
    for (uint8_t j = i + 1; j < count; j++) {
      if (values[i] > values[j]) {
        const float t = values[i];
        values[i] = values[j];
        values[j] = t;
      }
    }
  }
  return count == 2 ? (values[0] + values[1]) / 2.0f : values[1];
}

float readFilteredDistanceCm() {
  const float a = readDistanceOnceCm();
  // HC-SR04 needs time for the previous echo to dissipate before another ping.
  delay(60);
  const float b = readDistanceOnceCm();
  delay(60);
  const float c = readDistanceOnceCm();
  return medianOfThree(a, b, c);
}

float exponentialFilter(float previous, float input) {
  // y[n] = alpha*x[n] + (1-alpha)*y[n-1]
  return EMA_ALPHA * input + (1.0f - EMA_ALPHA) * previous;
}

void saveHistoryEntry() {
  HistoryEntry &entry = history[historyHead];
  entry.timeSeconds = millis() / 1000UL;
  entry.humidityPercent = isnan(measurements.humidity) ? 255 : static_cast<uint8_t>(constrain(measurements.humidity + 0.5f, 0.0f, 100.0f));
  entry.airTemperatureC = measurements.airTemperatureC;

  entry.waterDistanceCm = measurements.waterDistanceCm;
  historyHead = (historyHead + 1) % HISTORY_SIZE;
  if (historyCount < HISTORY_SIZE) historyCount++;
}

void readSensors() {
  const float humidity = dht.readHumidity();
  const float airC = dht.readTemperature();
  const float waterC = waterTemperatureSensor.getTempCByIndex(0);
  const float distanceCm = readFilteredDistanceCm();

  Serial.print("Water temperature raw: ");
  Serial.println(waterC, 2);

  measurements.dhtValid = !isnan(humidity) && !isnan(airC);
  measurements.waterTemperatureValid = waterC != DEVICE_DISCONNECTED_C && !isnan(waterC);
  measurements.waterLevelValid = !isnan(distanceCm) && distanceCm > 1.0f && distanceCm < 400.0f;

  if (measurements.dhtValid) {
    measurements.humidity = isnan(measurements.humidity)
      ? humidity : exponentialFilter(measurements.humidity, humidity);
    measurements.airTemperatureC = isnan(measurements.airTemperatureC)
      ? airC : exponentialFilter(measurements.airTemperatureC, airC);
  }
  if (measurements.waterTemperatureValid) {
    measurements.waterTemperatureC = isnan(measurements.waterTemperatureC)
      ? waterC : exponentialFilter(measurements.waterTemperatureC, waterC);
  }
  if (measurements.waterLevelValid) {
    measurements.waterDistanceCm = distanceCm;
  }
  measurements.filterInitialized = measurements.dhtValid || measurements.waterTemperatureValid;
  lastSensorReadAt = millis();
  saveHistoryEntry();

  Serial.print("DHT valid: "); Serial.print(measurements.dhtValid);
  Serial.print(" | RH: "); Serial.print(measurements.humidity);
  Serial.print(" % | Air: "); Serial.print(measurements.airTemperatureC);
  Serial.print(" C | Water: "); Serial.print(measurements.waterTemperatureC);
  Serial.print(" C | Distance: "); Serial.print(measurements.waterDistanceCm);
  Serial.println(" cm");
}

bool waterLevelSafe(float distanceCm) {
  // Sensor is assumed above the water surface: larger distance means lower water.
  return !isnan(distanceCm) && distanceCm <= config.maxSafeDistanceCm;
}

void stopPump(const char *reason) {
  if (!pumpRunning) return;
  setPumpOutput(false);
  latestAlarm = reason;
  Serial.print("Pump stopped: "); Serial.println(reason);
}

void updateWaterLevelAlarm() {
  if (!measurements.waterLevelValid) {
    if (pumpRunning) stopPump("Ultrasonic water-level sensor fault");
    else latestAlarm = "Water-level sensor fault; pump blocked";
    return;
  }
  waterDistanceOutOfRange = !waterLevelSafe(measurements.waterDistanceCm);
  if (!waterDistanceOutOfRange && waterDistanceAlarmSuppressedUntilSafe) {
    waterDistanceAlarmSuppressedUntilSafe = false;
  }
  if (waterDistanceOutOfRange) {
    // After an acknowledged alarm, allow the pending compensating watering cycle
    // to run until the water level returns to the configured safe range.
    if (waterDistanceAlarmSuppressedUntilSafe) return;
    if (!waterDistanceAlarmActive) {
      waterDistanceAlarmActive = true;
      waterDistanceAlarmAcknowledged = false;
      waterDistanceAlarmTriggeredAtCm = measurements.waterDistanceCm;
      Serial.println("ALARM: distance to water exceeds configured maximum");
    }
    if (pumpRunning) {
      pendingWatering = true;
      stopPump("Critical water distance; pump stopped and watering queued");
    }
    latestAlarm = waterDistanceAlarmAcknowledged
      ? "Water distance alarm acknowledged; condition persists"
      : "Water distance alarm; acknowledgement required";
    return;
  }
  if (waterDistanceAlarmActive) {
    latestAlarm = "Water distance alarm; acknowledgement required";
    return;
  }
  if (latestAlarm.startsWith("Critical water level") ||
      latestAlarm.startsWith("Water-level sensor fault")) {
    latestAlarm = "No alarms";
  }
}

void acknowledgeWaterDistanceAlarm() {
  if (!waterDistanceAlarmActive) return;
  waterDistanceAlarmAcknowledged = true;
  waterDistanceAlarmActive = false;
  waterDistanceAlarmSuppressedUntilSafe = waterDistanceOutOfRange;
  waterDistanceAlarmTriggeredAtCm = NAN;
  latestAlarm = pendingWatering
    ? "Pending watering released after alarm acknowledgement"
    : "No alarms";
  Serial.println("Water distance alarm acknowledged from dashboard");
}

void updateAlarmLed() {
  const uint32_t now = millis();
  if (!waterDistanceAlarmActive || waterDistanceAlarmAcknowledged) {
    if (alarmLedState) setAlarmLedRegisterLevel(false);
    alarmLedState = false;
    lastAlarmLedToggleAt = now;
    return;
  }
  if (now - lastAlarmLedToggleAt >= ALARM_LED_BLINK_MS) {
    alarmLedState = !alarmLedState;
    setAlarmLedRegisterLevel(alarmLedState);
    lastAlarmLedToggleAt = now;
  }
}

bool canStartPump(bool allowAcknowledgedCompensation = false) {
  if (!measurements.waterLevelValid ||
      (!waterLevelSafe(measurements.waterDistanceCm) && !allowAcknowledgedCompensation)) {
    latestAlarm = "Pump blocked: water level low or sensor invalid";
    return false;
  }
  return true;
}

void startPump(bool allowAcknowledgedCompensation = false) {
  if (!canStartPump(allowAcknowledgedCompensation)) {
    Serial.println(latestAlarm);
    return;
  }
  setPumpOutput(true);
  pumpStartedAt = millis();
  lastWaterLevelCheckAt = pumpStartedAt;
  latestAlarm = waterDistanceAlarmSuppressedUntilSafe
    ? "Compensation watering running after acknowledgement"
    : "No alarms";
  Serial.println("Pump started");
}

String jsonNumber(float value, uint8_t decimals) {
  return isnan(value) ? String("null") : String(value, decimals);
}

String jsonStatus() {
  String json = "{";
  json += "\"humidity\":" + jsonNumber(measurements.humidity, 1) + ",";
  json += "\"airTemperatureC\":" + jsonNumber(measurements.airTemperatureC, 1) + ",";
  json += "\"waterDistanceCm\":" + jsonNumber(measurements.waterDistanceCm, 1) + ",";
  json += "\"dhtValid\":" + String(measurements.dhtValid ? "true" : "false") + ",";
  json += "\"waterLevelValid\":" + String(measurements.waterLevelValid ? "true" : "false") + ",";
  json += "\"pumpRunning\":" + String(pumpRunning ? "true" : "false") + ",";
  json += "\"alarm\":\"" + latestAlarm + "\",";
  json += "\"waterDistanceAlarmActive\":" + String(waterDistanceAlarmActive ? "true" : "false") + ",";
  json += "\"waterDistanceAlarmAcknowledged\":" + String(waterDistanceAlarmAcknowledged ? "true" : "false") + ",";
  json += "\"waterDistanceOutOfRange\":" + String(waterDistanceOutOfRange ? "true" : "false") + ",";
  json += "\"waterDistanceAlarmTriggeredAtCm\":" + jsonNumber(waterDistanceAlarmTriggeredAtCm, 1) + ",";
  json += "\"pendingWatering\":" + String(pendingWatering ? "true" : "false") + ",";
  json += "\"sampleIntervalMs\":" + String(config.sensorIntervalMs) + ",";
  json += "\"wateringIntervalMs\":" + String(config.wateringIntervalMs) + ",";
  json += "\"wateringDurationMs\":" + String(config.wateringDurationMs) + ",";
  json += "\"maxSafeDistanceCm\":" + String(config.maxSafeDistanceCm, 1) + ",";
  json += "\"historyVolatile\":true,\"history\":[";
  const uint8_t first = (historyHead + HISTORY_SIZE - historyCount) % HISTORY_SIZE;
  for (uint8_t i = 0; i < historyCount; i++) {
    const HistoryEntry &entry = history[(first + i) % HISTORY_SIZE];
    if (i) json += ",";
    json += "{\"timeSeconds\":" + String(entry.timeSeconds);
    json += ",\"humidity\":" + (entry.humidityPercent == 255 ? String("null") : String(entry.humidityPercent));
    json += ",\"airTemperatureC\":" + jsonNumber(entry.airTemperatureC, 1);
    json += ",\"waterDistanceCm\":" + jsonNumber(entry.waterDistanceCm, 1) + "}";
  }
  json += "]}";
  return json;
}

String queryValue(const String &request, const String &key) {
  const String marker = key + "=";
  int start = request.indexOf(marker);
  if (start < 0) return "";
  start += marker.length();
  int end = request.indexOf('&', start);
  if (end < 0) end = request.indexOf(' ', start);
  if (end < 0) end = request.length();
  return request.substring(start, end);
}

void applyWebConfiguration(const String &request) {
  String value = queryValue(request, "sample");
  if (value.length()) {
    config.sensorIntervalMs = constrain(value.toInt(), 5000, 3600000);
  } else {
    value = queryValue(request, "sampleSeconds");
    if (value.length()) {
      const float seconds = constrain(value.toFloat(), 5.0f, 3600.0f);
      config.sensorIntervalMs = static_cast<uint32_t>(seconds * 1000.0f);
    }
  }

  value = queryValue(request, "water");
  if (value.length()) {
    config.wateringIntervalMs = constrain(value.toInt(), 60000, 604800000);
    nextWateringAt = millis() + config.wateringIntervalMs;
  } else {
    value = queryValue(request, "wateringHours");
    if (value.length()) {
      const float hours = constrain(value.toFloat(), 0.0167f, 168.0f);
      config.wateringIntervalMs = static_cast<uint32_t>(hours * 3600000.0f);
      nextWateringAt = millis() + config.wateringIntervalMs;
    }
  }

  value = queryValue(request, "duration");
  if (value.length()) {
    config.wateringDurationMs = constrain(value.toInt(), 1000, 300000);
  } else {
    value = queryValue(request, "pumpSeconds");
    if (value.length()) {
      const float seconds = constrain(value.toFloat(), 1.0f, 300.0f);
      config.wateringDurationMs = static_cast<uint32_t>(seconds * 1000.0f);
    }
  }

  value = queryValue(request, "lowDistance");
  if (value.length()) config.maxSafeDistanceCm = constrain(value.toFloat(), 3.0f, 100.0f);
}

void sendHttp(WiFiClient &client, const String &status, const String &contentType, const String &body) {
  client.println("HTTP/1.1 " + status);
  client.println("Content-Type: " + contentType);
  client.println("Connection: close");
  client.println("Cache-Control: no-store");
  client.println("Access-Control-Allow-Origin: *");
  client.println("Content-Length: " + String(body.length()));
  client.println();
  client.print(body);
}

String historyDisplayNumber(float value) {
  return isnan(value) ? String("N/A") : String(value, 1);
}

String renderHistoryPage() {
  String page = "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<meta http-equiv='refresh' content='5'><style>"
    "body{font:14px system-ui,Arial,sans-serif;margin:8px;color:#182522}"
    "table{border-collapse:collapse;width:100%}th,td{text-align:left;padding:7px;"
    "border-bottom:1px solid #e1e9e5;white-space:nowrap}"
    "</style></head><body><table><thead><tr>"
    "<th>Time since boot (s)</th><th>Humidity (%)</th><th>Air (C)</th>"
    "<th>Distance (cm)</th></tr></thead><tbody>";

  if (historyCount == 0) {
    page += "<tr><td colspan='4'>No measurements yet</td></tr>";
  } else {
    for (uint8_t offset = 0; offset < historyCount; offset++) {
      const uint8_t index = (historyHead + HISTORY_SIZE - 1 - offset) % HISTORY_SIZE;
      const HistoryEntry &entry = history[index];
      page += "<tr><td>" + String(entry.timeSeconds) + "</td>";
      page += "<td>" + (entry.humidityPercent == 255 ? String("N/A") : String(entry.humidityPercent)) + "</td>";
      page += "<td>" + historyDisplayNumber(entry.airTemperatureC) + "</td>";
      page += "<td>" + historyDisplayNumber(entry.waterDistanceCm) + "</td></tr>";
    }
  }
  page += "</tbody></table></body></html>";
  return page;
}

void redirectToDashboard(WiFiClient &client) {
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println("Content-Length: 0");
  client.println();
}

void serviceWebServer() {
  WiFiClient client = server.available();
  if (!client) return;
  Serial.println("HTTP client connected");
  client.setTimeout(1000);
  String request = client.readStringUntil('\n');
  request.trim();
  Serial.print("HTTP request: "); Serial.println(request);

  if (request.startsWith("GET /history")) {
    sendHttp(client, "200 OK", "text/html; charset=utf-8", renderHistoryPage());
  } else if (request.startsWith("GET /ack")) {
    acknowledgeWaterDistanceAlarm();
    redirectToDashboard(client);
  } else if (request.startsWith("GET /status")) {
    sendHttp(client, "200 OK", "application/json", jsonStatus());
  } else if (request.startsWith("GET /config")) {
    applyWebConfiguration(request);
    updateWaterLevelAlarm();
    Serial.println("Configuration applied:");
    Serial.print("  sensor interval ms = "); Serial.println(config.sensorIntervalMs);
    Serial.print("  watering interval ms = "); Serial.println(config.wateringIntervalMs);
    Serial.print("  pump duration ms = "); Serial.println(config.wateringDurationMs);
    Serial.print("  max safe distance cm = "); Serial.println(config.maxSafeDistanceCm, 1);
    redirectToDashboard(client);
  } else {
    String page = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Hydroponic Tower</title><style>
body{font:16px system-ui,Arial,sans-serif;max-width:1000px;margin:24px auto;padding:0 16px;background:#f4f7f5;color:#182522}
h1{margin-bottom:6px}.muted{color:#60716c}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(190px,1fr));gap:12px;margin:18px 0}
.card,section,.config-drawer{background:white;border:1px solid #dbe5e0;border-radius:12px;padding:16px}.value{font-size:1.5rem;font-weight:650;margin-top:8px}
.config-drawer{margin:12px 0}.config-drawer summary{cursor:pointer;font-weight:650}.config-values{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:10px;margin-top:14px}
form{display:grid;grid-template-columns:repeat(auto-fit,minmax(190px,1fr));gap:12px;align-items:end}label{display:grid;gap:6px}
input{font:inherit;padding:9px;border:1px solid #aebdb6;border-radius:7px}button{font:inherit;padding:10px 16px;background:#176b4b;color:white;border:0;border-radius:7px;cursor:pointer}
button:hover{background:#105638}button:disabled{opacity:.55;cursor:not-allowed}.table-wrap{overflow:auto}table{border-collapse:collapse;width:100%;margin-top:10px}th,td{text-align:left;padding:8px;border-bottom:1px solid #e1e9e5;white-space:nowrap}
#alarm{font-weight:600}.on{color:#b42318}.off{color:#176b4b}
.alarm-panel{margin:14px 0;background:#fff0ee;border:2px solid #b42318;border-radius:12px;padding:16px;color:#7a1710}
.alarm-panel[hidden]{display:none}.alarm-panel p{margin:8px 0 14px}
</style></head><body>
<h1>Hydroponic tower</h1><p class="muted">Live readings, control settings and recent measurements</p>
<section id="waterAlarmPanel" class="alarm-panel" __ALARM_PANEL_HIDDEN__><strong>Water-level alarm</strong><p id="waterAlarmMessage">__WATER_ALARM_MESSAGE__</p><form method="get" action="/ack"><button id="ackWaterAlarm" type="submit" __ACK_BUTTON_HIDDEN__>Acknowledge alarm</button></form></section>
<div class="grid">
<div class="card">Air temperature<div class="value" id="air">__AIR_VALUE__</div></div>
<div class="card">Humidity<div class="value" id="humidity">__HUMIDITY_VALUE__</div></div>
<div class="card">Distance to water<div class="value" id="distance">__DISTANCE_VALUE__</div></div>
<div class="card">Pump<div class="value" id="pump">__PUMP_VALUE__</div></div>
<div class="card">System status<div class="value" id="alarm">__ALARM_VALUE__</div></div>
</div>
<details class="config-drawer"><summary>Current configuration</summary>
<div class="config-values">
<div>Sensor interval: <strong id="currentSample">__CURRENT_SAMPLE__</strong></div>
<div>Watering interval: <strong id="currentWater">__CURRENT_WATER__</strong></div>
<div>Pump duration: <strong id="currentDuration">__CURRENT_DURATION__</strong></div>
<div>Maximum safe water distance: <strong id="currentLowDistance">__CURRENT_DISTANCE__</strong></div>
</div></details>
<section><h2>Settings</h2><form id="configForm" method="get" action="/config">
<label>Sensor interval (seconds)<input id="sample" name="sampleSeconds" type="number" min="5" max="3600" value="__SAMPLE_SECONDS__" required></label>
<label>Watering interval (hours)<input id="water" name="wateringHours" type="number" min="0.0167" max="168" step="any" value="__WATER_HOURS__" required></label>
<label>Pump duration (seconds)<input id="duration" name="pumpSeconds" type="number" min="1" max="300" value="__PUMP_SECONDS__" required></label>
<label>Maximum safe distance to water (cm)<input id="lowDistance" name="lowDistance" type="number" min="3" max="100" step="0.1" value="__SAFE_DISTANCE__" required></label>
<button type="submit">Save settings</button></form><p class="muted" id="saveMessage">Settings apply immediately and reset after power is removed.</p></section>
<section style="margin-top:16px"><h2>Recent measurements</h2><p class="muted">Latest 20 samples. This panel refreshes every 5 seconds; history is stored in RAM until the board restarts.</p><iframe title="Recent measurements" src="/history" loading="eager" style="width:100%;height:360px;border:0"></iframe></section>
<script>
let initialized=false;
const show=(v,suffix)=>v===null||Number.isNaN(v)?'Sensor unavailable':Number(v).toFixed(1)+suffix;
async function update(){try{const response=await fetch('/status');const d=await response.json();
 document.getElementById('air').textContent=show(d.airTemperatureC,' °C');
 document.getElementById('humidity').textContent=show(d.humidity,' %');
 document.getElementById('distance').textContent=show(d.waterDistanceCm,' cm');
 const pump=document.getElementById('pump');pump.textContent=d.pumpRunning?'Running':'Off';pump.className='value '+(d.pumpRunning?'on':'off');
 document.getElementById('alarm').textContent=d.alarm;
 document.getElementById('alarm').className='value '+(d.alarm==='No alarms'?'off':'on');
  const alarmPanel=document.getElementById('waterAlarmPanel');
  const alarmMessage=document.getElementById('waterAlarmMessage');
  const ackButton=document.getElementById('ackWaterAlarm');
  alarmPanel.hidden=!d.waterDistanceAlarmActive;
  if(d.waterDistanceAlarmActive){
   const triggerDistance=show(d.waterDistanceAlarmTriggeredAtCm,' cm');
   const limit=Number(d.maxSafeDistanceCm).toFixed(1)+' cm';
   alarmMessage.textContent='Alarm triggered at '+triggerDistance+'; configured maximum is '+limit+'. Please acknowledge this alarm.';
   ackButton.hidden=d.waterDistanceAlarmAcknowledged;
  }
 document.getElementById('currentSample').textContent=(d.sampleIntervalMs/1000).toFixed(1)+' s';
 document.getElementById('currentWater').textContent=(d.wateringIntervalMs/3600000).toFixed(2)+' h';
 document.getElementById('currentDuration').textContent=(d.wateringDurationMs/1000).toFixed(1)+' s';
 document.getElementById('currentLowDistance').textContent=Number(d.maxSafeDistanceCm).toFixed(1)+' cm';
 if(!initialized){document.getElementById('sample').value=Math.round(d.sampleIntervalMs/1000);document.getElementById('water').value=(d.wateringIntervalMs/3600000).toFixed(2);document.getElementById('duration').value=Math.round(d.wateringDurationMs/1000);document.getElementById('lowDistance').value=d.maxSafeDistanceCm;initialized=true;}
 }catch(e){document.getElementById('saveMessage').textContent='Connection to the board was lost. Retrying…';}}
document.getElementById('configForm').addEventListener('submit',async e=>{e.preventDefault();const sampleSec=Number(document.getElementById('sample').value);const waterHours=Number(document.getElementById('water').value);const durationSec=Number(document.getElementById('duration').value);const lowDistanceCm=document.getElementById('lowDistance').value;const q=new URLSearchParams({sample:String(Math.round(sampleSec*1000)),water:String(Math.round(waterHours*3600000)),duration:String(Math.round(durationSec*1000)),lowDistance:lowDistanceCm});
 const r=await fetch('/config?'+q.toString());if(r.ok){document.getElementById('saveMessage').textContent='Settings saved for this session.';await update();}else{document.getElementById('saveMessage').textContent='Could not save settings.';}});
update();setInterval(update,3000);
</script></body></html>)HTML";
    page.replace("__SAMPLE_SECONDS__", String(config.sensorIntervalMs / 1000.0f, 1));
    page.replace("__WATER_HOURS__", String(config.wateringIntervalMs / 3600000.0f, 3));
    page.replace("__PUMP_SECONDS__", String(config.wateringDurationMs / 1000.0f, 1));
    page.replace("__SAFE_DISTANCE__", String(config.maxSafeDistanceCm, 1));
    page.replace("__CURRENT_SAMPLE__", String(config.sensorIntervalMs / 1000.0f, 1) + " s");
    page.replace("__CURRENT_WATER__", String(config.wateringIntervalMs / 3600000.0f, 3) + " h");
    page.replace("__CURRENT_DURATION__", String(config.wateringDurationMs / 1000.0f, 1) + " s");
    page.replace("__CURRENT_DISTANCE__", String(config.maxSafeDistanceCm, 1) + " cm");
    page.replace("__AIR_VALUE__", isnan(measurements.airTemperatureC) ? String("Sensor unavailable") : String(measurements.airTemperatureC, 1) + " °C");
    page.replace("__HUMIDITY_VALUE__", isnan(measurements.humidity) ? String("Sensor unavailable") : String(measurements.humidity, 1) + " %");
    page.replace("__DISTANCE_VALUE__", isnan(measurements.waterDistanceCm) ? String("Sensor unavailable") : String(measurements.waterDistanceCm, 1) + " cm");
    page.replace("__PUMP_VALUE__", pumpRunning ? "Running" : "Off");
    page.replace("__ALARM_VALUE__", latestAlarm);
    page.replace("__ALARM_PANEL_HIDDEN__", waterDistanceAlarmActive ? "" : "hidden");
    page.replace("__ACK_BUTTON_HIDDEN__", waterDistanceAlarmAcknowledged ? "hidden" : "");
    String initialWaterAlarmMessage;
    if (waterDistanceAlarmActive) {
      const String distance = isnan(waterDistanceAlarmTriggeredAtCm) ? String("unavailable") : String(waterDistanceAlarmTriggeredAtCm, 1) + " cm";
      const String limit = String(config.maxSafeDistanceCm, 1) + " cm";
      initialWaterAlarmMessage = "Alarm triggered at " + distance + "; configured maximum is " + limit + ". Please acknowledge this alarm.";
    }
    page.replace("__WATER_ALARM_MESSAGE__", initialWaterAlarmMessage);
    sendHttp(client, "200 OK", "text/html; charset=utf-8", page);
  }
  delay(1);
  client.stop();
}

bool wifiCredentialsConfigured() {
  return WIFI_SSID[0] != '\0' && WIFI_PASSWORD[0] != '\0' &&
    strcmp(WIFI_SSID, "YOUR_WIFI_SSID") != 0 &&
    strcmp(WIFI_PASSWORD, "YOUR_WIFI_PASSWORD") != 0;
}

bool wifiIsReady() {
  if (USE_WIFI_ACCESS_POINT) return accessPointStarted;
  return WiFi.status() == WL_CONNECTED;
}

void startAccessPoint() {
  const uint8_t apStatus = WiFi.beginAP(AP_SSID, AP_PASSWORD);
  // WiFiNINA firmware can report WL_CONNECTED after creating the AP.
  accessPointStarted = apStatus == WL_AP_LISTENING ||
    apStatus == WL_AP_CONNECTED || apStatus == WL_CONNECTED;
  lastWifiAttemptAt = millis();
  if (accessPointStarted) {
    // Keep the access point available while reducing NINA module power use.
    // The SAMD21 stays awake so it can continue serving HTTP requests promptly.
    if (ENABLE_WIFI_LOW_POWER) {
      WiFi.lowPowerMode();
      Serial.println("Wi-Fi module low-power mode enabled");
    }
    if (!serverStarted) {
      server.begin();
      serverStarted = true;
      Serial.println("HTTP server started on port 80");
    }
    Serial.print("Test Wi-Fi network: "); Serial.println(AP_SSID);
    Serial.print("Dashboard address: http://"); Serial.println(WiFi.localIP());
  } else {
    Serial.print("Could not start test Wi-Fi network; status=");
    Serial.println(apStatus);
  }
}

void connectWifiIfConfigured() {
  const uint32_t now = millis();
  if (USE_WIFI_ACCESS_POINT) {
    // Keep a successfully started AP alive; do not restart it when a client
    // disconnects or the NINA firmware reports a transient status value.
    if (accessPointStarted || now - lastWifiAttemptAt < WIFI_RETRY_MS) return;
    Serial.println("Retrying HydroTower test access point...");
    startAccessPoint();
    return;
  }

  if (WiFi.status() == WL_CONNECTED || !wifiCredentialsConfigured()) return;
  if (now - lastWifiAttemptAt < WIFI_RETRY_MS) return;
  lastWifiAttemptAt = now;
  Serial.println("Retrying Wi-Fi connection...");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

void setup() {
  Serial.begin(115200);
  configureAlarmLedRegisterLevel();
  configurePumpPinRegisterLevel();
  pinMode(DHT_PIN, INPUT);
  pinMode(SONAR_TRIG_PIN, OUTPUT);
  pinMode(SONAR_ECHO_PIN, INPUT);
  digitalWrite(SONAR_TRIG_PIN, LOW);

  dht.begin();
  waterTemperatureSensor.begin();
  waterTemperatureSensor.setWaitForConversion(true);
  Serial.print("OneWire devices found: ");
  Serial.println(waterTemperatureSensor.getDeviceCount());

  Serial.println("Hydroponic tower controller starting");
  readSensors();
  updateWaterLevelAlarm();
  nextWateringAt = millis() + config.wateringIntervalMs;

  if (USE_WIFI_ACCESS_POINT) {
    startAccessPoint();
    Serial.print("Password: "); Serial.println(AP_PASSWORD);
  } else if (wifiCredentialsConfigured()) {
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    lastWifiAttemptAt = millis();
  } else {
    Serial.println("Fill in router Wi-Fi credentials or enable USE_WIFI_ACCESS_POINT");
  }
}

void loop() {
  const uint32_t now = millis();
  connectWifiIfConfigured();
  if (wifiIsReady()) {
    if (!wifiWasConnected) {
      Serial.print("Dashboard address: http://");
      Serial.println(WiFi.localIP());
      wifiWasConnected = true;
    }
    if (!serverStarted) {
      server.begin();
      serverStarted = true;
    }
    serviceWebServer();
  } else {
    serverStarted = false;
    wifiWasConnected = false;
  }

  if (now - lastSensorReadAt >= config.sensorIntervalMs) {
    readSensors();
    updateWaterLevelAlarm();
  }

  if (pumpRunning) {
    if (now - pumpStartedAt >= config.wateringDurationMs) {
      stopPump("Watering duration complete");
      nextWateringAt = millis() + config.wateringIntervalMs;
    } else if (now - lastWaterLevelCheckAt >= WATER_LEVEL_CHECK_MS) {
      lastWaterLevelCheckAt = now;
      const float distanceCm = readFilteredDistanceCm();
      measurements.waterLevelValid = !isnan(distanceCm) && distanceCm > 1.0f && distanceCm < 400.0f;
      if (measurements.waterLevelValid) measurements.waterDistanceCm = distanceCm;
      updateWaterLevelAlarm();
    }
  } else if (pendingWatering && !waterDistanceAlarmActive && measurements.waterLevelValid) {
    startPump(waterDistanceAlarmSuppressedUntilSafe);
    if (pumpRunning) pendingWatering = false;
  } else if (static_cast<int32_t>(now - nextWateringAt) >= 0) {
    if (waterDistanceAlarmActive) {
      if (!pendingWatering) Serial.println("Watering queued until water-distance alarm is acknowledged");
      pendingWatering = true;
    } else {
      startPump(waterDistanceAlarmSuppressedUntilSafe);
      if (pumpRunning) pendingWatering = false;
      // Avoid a tight retry loop if watering cannot start for another safety reason.
      else nextWateringAt = now + min(config.wateringIntervalMs, 60000UL);
    }
  }
  updateAlarmLed();
}


