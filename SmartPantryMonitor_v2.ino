// Smart Pantry Monitor v2 — ESP32 + Telegram
// Core functionality retained; reliability, persistence and time/LDR logic improved.
// Required libraries:
//   DHT sensor library (Adafruit), Adafruit Unified Sensor,
//   UniversalTelegramBot (Brian Lough), ArduinoJson 6.x
// ESP32 core library: WiFi, WiFiClientSecure, Preferences, time
// Create secrets.h from secrets.example.h and fill in your credentials. TLS certificate verification is disabled for this proof of concept.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <UniversalTelegramBot.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <Preferences.h>
#include <time.h>
#include <sys/time.h>
#include <math.h>
#include "secrets.h"

// ================= USER SETTINGS =================
const long GMT_OFFSET_SEC = 6L * 3600L; // Bangladesh Standard Time (UTC+6)
const char* NTP_SERVER_1 = "pool.ntp.org";
const char* NTP_SERVER_2 = "time.nist.gov";

// Door detection
const float TRIP_CM = 70.0f;
const float TRIP_RELEASE_CM = 80.0f;       // hysteresis: clear only above this distance
const unsigned long PIR_WARMUP_MS = 60000UL;
const unsigned long PIR_RECENT_MS = 3000UL;
const unsigned long ULTRASONIC_TIMEOUT_US = 25000UL;
const unsigned long SENSOR_POLL_MS = 100UL;

// LDR calibration: values refer to normalized darkness (0..4095)
const bool LDR_DARK_IS_HIGH = true;
const int DARK_ON = 2800;
const int DARK_OFF = 2000;

// Hybrid clock + LDR day/night detection (Bangladesh-local clock)
// Strong-core periods use time as a stabilizer; twilight uses the LDR.
// Adjust these hours after observing local light conditions at the installation.
const int NIGHT_CORE_START_HOUR = 21; // 21:00 onward
const int NIGHT_CORE_END_HOUR = 4;    // until 04:00
const int DAY_CORE_START_HOUR = 9;    // 09:00 onward
const int DAY_CORE_END_HOUR = 16;     // until 16:00
const unsigned long MODE_CONFIRM_MS = 300000UL; // 5 minutes in normal mode

// Food conditions
const float TEMP_MAX = 30.0f;
const float HUM_MAX = 70.0f;
const float TEMP_RESET = 29.0f;
const float HUM_RESET = 67.0f;

// Behaviour
const bool AUTO_REARM_ENABLED = true;
const unsigned long ALARM_MAX_MS = 60000UL;
const unsigned long DEBUG_TIMEOUT_MS = 300000UL;
const unsigned long WIFI_RETRY_MS = 10000UL;
const unsigned long TELEGRAM_POLL_MS = 1500UL;
const unsigned long DHT_POLL_MS = 5000UL;
const unsigned long LDR_POLL_MS = 500UL;
const unsigned long SENSOR_FAULT_ALERT_MS = 300000UL;

// ================= PINS =================
const int PIR_PIN = 27;
const int TRIG_PIN = 22;
const int ECHO_PIN = 21;
const int LDR_PIN = 35;
const int BUZZER_PIN = 25;
const int RED_PIN = 26;
const int GREEN_PIN = 33;
const int BUTTON_PIN = 13;
const int DHT_PIN = 14;
const int BUZZER_ON = HIGH;
const int BUZZER_OFF = LOW;

// ================= OBJECTS =================
DHT dht(DHT_PIN, DHT11);
WiFiClientSecure secured_client;
UniversalTelegramBot bot(BOT_TOKEN, secured_client);
Preferences preferences;

// ================= STATES =================
enum AlarmState { ST_IDLE, ST_ENTRY, ST_ALARM };
AlarmState alarmState = ST_IDLE;

bool armed = false;
bool isNight = false;
bool debugMode = false;
bool timeConfigured = false;
bool telegramTlsReady = false;
bool telegramBacklogCleared = false;
bool timeWasValid = false;

unsigned long stateStart = 0;
unsigned long armedAt = 0;
unsigned long disarmedAt = 0;
unsigned long nightSince = 0;
unsigned long autoRearmSince = 0;
unsigned long debugLastInput = 0;

// Debug overrides are represented as start + duration (rollover-safe).
unsigned long ovPirStart = 0, ovPirDuration = 0;
unsigned long ovTripStart = 0, ovTripDuration = 0;
int ovLight = 0; // 0 = real LDR, 1 = force night, 2 = force day
bool ovTemp = false, ovHum = false;

bool pirNow = false, lastPir = false;
bool trippedNow = false, lastTrip = false;
unsigned long lastPirHigh = 0;
unsigned long lastDoorMsg = 0;
float distanceCm = -1.0f;
float temp = NAN, hum = NAN;
int lightRaw = 0, darkness = 0;
bool dhtTempValid = false, dhtHumValid = false;
unsigned long lastDhtSuccess = 0;
unsigned int dhtFailCount = 0;
unsigned int ultrasonicFailCount = 0;

bool tempAlerted = false, humAlerted = false;
unsigned long lastTempAlert = 0, lastHumAlert = 0;
unsigned long lastSensorFaultAlert = 0;

int btnLast = HIGH, btnStable = HIGH;
unsigned long btnChange = 0;

const int LOG_SIZE = 20;
String logBuf[LOG_SIZE];
int logCount = 0, logHead = 0;

// ================= TIMING HELPERS =================
unsigned long tEntryDelay()  { return debugMode ? 5000UL : 20000UL; }
unsigned long tArmGrace()    { return debugMode ? 5000UL : 30000UL; }
unsigned long tNightHold()   { return debugMode ? 3000UL : MODE_CONFIRM_MS; }
unsigned long tAutoRearm()   { return debugMode ? 30000UL : 600000UL; }
unsigned long tEnvCooldown() { return debugMode ? 15000UL : 1800000UL; }
unsigned long tLockout()     { return debugMode ? 2000UL : 5000UL; }

bool elapsed(unsigned long now, unsigned long since, unsigned long duration) {
  return (unsigned long)(now - since) >= duration;
}

bool overrideActive(unsigned long start, unsigned long duration, unsigned long now) {
  return duration > 0 && !elapsed(now, start, duration);
}

bool clockIsValid() {
  time_t epoch = time(nullptr);
  return epoch > 1700000000; // reject unset/default RTC time
}

String nowStr() {
  struct tm t;
  if (!getLocalTime(&t, 0)) return "time unavailable";
  char buf[24];
  strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t);
  return String(buf);
}

String clockModeSource() {
  return clockIsValid() ? "NTP + LDR" : "LDR fallback (NTP unavailable)";
}

// ================= EVENT LOG / NOTIFICATIONS =================
void logEvent(const String& message) {
  logBuf[logHead] = nowStr() + " " + message;
  logHead = (logHead + 1) % LOG_SIZE;
  if (logCount < LOG_SIZE) logCount++;
}

String getLog() {
  if (logCount == 0) return "No events yet.";
  String out = "Recent events (newest last):\n";
  for (int i = 0; i < logCount; i++) {
    int idx = (logHead - logCount + i + LOG_SIZE) % LOG_SIZE;
    out += logBuf[idx] + "\n";
  }
  return out;
}

void notify(const String& message) {
  String full = debugMode ? String("[DEBUG] ") + message : message;
  Serial.println(full);
  if (WiFi.status() == WL_CONNECTED && telegramTlsReady) {
    // Network calls remain synchronous in this prototype; security logic uses millis().
    bool sent = bot.sendMessage(CHAT_ID, full, "");
    if (!sent) Serial.println("Telegram send failed; event remains in local RAM log.");
  }
}

void notifyLog(const String& message) {
  logEvent(message);
  notify(message);
}

// ================= SENSOR HELPERS =================
float readDistanceCm() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  unsigned long duration = pulseIn(ECHO_PIN, HIGH, ULTRASONIC_TIMEOUT_US);
  if (duration == 0) return -1.0f;
  float cm = (duration * 0.0343f) / 2.0f;
  if (cm < 2.0f || cm > 400.0f) return -1.0f;
  return cm;
}

int readDarkness() {
  uint32_t samples[8];
  for (int i = 0; i < 8; i++) {
    samples[i] = analogRead(LDR_PIN);
    delayMicroseconds(150);
  }
  // Average eight readings; simple smoothing against ADC noise.
  uint32_t sum = 0;
  for (int i = 0; i < 8; i++) sum += samples[i];
  lightRaw = (int)(sum / 8);
  int normalized = LDR_DARK_IS_HIGH ? lightRaw : 4095 - lightRaw;
  return constrain(normalized, 0, 4095);
}

String alarmStateText() {
  if (alarmState == ST_ENTRY) return "entry delay";
  if (alarmState == ST_ALARM) return "ALARM";
  return "idle";
}

String buildStatus() {
  float shownTemp = ovTemp ? 35.0f : temp;
  float shownHum = ovHum ? 85.0f : hum;
  String s = "SMART PANTRY MONITOR\n";
  s += "Time: " + nowStr() + "\n";
  s += armed ? "Security: ARMED\n" : "Security: DISARMED\n";
  s += String("Mode: ") + (isNight ? "NIGHT" : "DAY") + " (" + clockModeSource() + ")\n";
  s += "Alarm: " + alarmStateText() + "\n";
  s += "Temperature: " + (isnan(shownTemp) ? String("n/a") : String(shownTemp, 1) + " C") + "\n";
  s += "Humidity: " + (isnan(shownHum) ? String("n/a") : String(shownHum, 0) + " %") + "\n";
  s += "Darkness: " + String(darkness) + " (raw " + String(lightRaw) + ")\n";
  s += "Door distance: " + (distanceCm < 0 ? String("no echo/invalid") : String(distanceCm, 1) + " cm") + "\n";
  s += "PIR: " + String((millis() < PIR_WARMUP_MS && !debugMode) ? "warming up" : "active") + "\n";
  s += "DHT: " + String((dhtTempValid && dhtHumValid) ? "valid" : "not yet valid / fault") + "\n";
  s += "WiFi: " + String(WiFi.status() == WL_CONNECTED ? "connected" : "offline") + "\n";
  if (WiFi.status() == WL_CONNECTED) s += "WiFi signal: " + String(WiFi.RSSI()) + " dBm\n";
  s += "Telegram TLS verification: DISABLED (proof of concept)\n";
  s += "Uptime: " + String(millis() / 60000UL) + " min";
  return s;
}

// ================= PERSISTENT SETTINGS =================
void saveArmedState() {
  preferences.putBool("armed", armed);
}

// ================= ARMING =================
void setArmed(bool requested, const char* source) {
  unsigned long now = millis();
  if (requested) {
    if (armed) {
      notify("Already armed.");
      return;
    }
    armed = true;
    armedAt = now;
    alarmState = ST_IDLE;
    saveArmedState();
    notifyLog(String("Armed via ") + source + ". Mode: " + (isNight ? "night" : "day") +
              ". Exit grace: " + String(tArmGrace() / 1000UL) + " s.");
  } else {
    if (!armed && alarmState == ST_IDLE) {
      notify("Already disarmed.");
      return;
    }
    armed = false;
    alarmState = ST_IDLE;
    disarmedAt = now;
    if (isNight) autoRearmSince = now;
    saveArmedState();
    notifyLog(String("Disarmed via ") + source + ".");
  }
}

void setNight(bool night) {
  if (isNight == night) return;
  isNight = night;
  unsigned long now = millis();
  if (night) {
    nightSince = now;
    if (!armed) autoRearmSince = now;
  }
  notifyLog(night ? "Night mode ON. Security monitoring can activate when armed." : "Day mode ON.");
}

// ================= SENSOR UPDATES =================
void updateSensors() {
  unsigned long now = millis();

  bool pir = (digitalRead(PIR_PIN) == HIGH) && (debugMode || elapsed(now, 0, PIR_WARMUP_MS));
  if (overrideActive(ovPirStart, ovPirDuration, now)) pir = true;
  pirNow = pir;
  if (pir) lastPirHigh = now;

  static unsigned long lastDistanceRead = 0;
  if (elapsed(now, lastDistanceRead, SENSOR_POLL_MS)) {
    lastDistanceRead = now;
    distanceCm = readDistanceCm();
    if (distanceCm < 0) {
      if (ultrasonicFailCount < 65535) ultrasonicFailCount++;
    } else {
      ultrasonicFailCount = 0;
    }
  }

  bool rawTrip = (distanceCm > 0 && distanceCm < TRIP_CM);
  if (trippedNow) {
    if (distanceCm > TRIP_RELEASE_CM || distanceCm < 0) trippedNow = false;
  } else if (rawTrip) {
    trippedNow = true;
  }
  if (overrideActive(ovTripStart, ovTripDuration, now)) trippedNow = true;

  static unsigned long lastLightRead = 0;
  if (elapsed(now, lastLightRead, LDR_POLL_MS)) {
    lastLightRead = now;
    darkness = readDarkness();
  }

  static unsigned long lastDhtRead = 0;
  if (elapsed(now, lastDhtRead, DHT_POLL_MS)) {
    lastDhtRead = now;
    float newTemp = dht.readTemperature();
    float newHum = dht.readHumidity();
    bool validTemp = !isnan(newTemp) && newTemp > -40.0f && newTemp < 80.0f;
    bool validHum = !isnan(newHum) && newHum >= 0.0f && newHum <= 100.0f;
    if (validTemp) { temp = newTemp; dhtTempValid = true; }
    if (validHum) { hum = newHum; dhtHumValid = true; }
    if (validTemp && validHum) {
      lastDhtSuccess = now;
      dhtFailCount = 0;
    } else if (dhtFailCount < 65535) {
      dhtFailCount++;
    }
  }
}

// ================= HYBRID CLOCK + LDR MODE DETECTION =================
bool clockNightCore(int minuteOfDay) {
  int start = NIGHT_CORE_START_HOUR * 60;
  int end = NIGHT_CORE_END_HOUR * 60;
  return (minuteOfDay >= start || minuteOfDay < end);
}

bool clockDayCore(int minuteOfDay) {
  int start = DAY_CORE_START_HOUR * 60;
  int end = DAY_CORE_END_HOUR * 60;
  return minuteOfDay >= start && minuteOfDay < end;
}

bool getNightCandidate(bool &candidateAvailable) {
  candidateAvailable = true;
  if (ovLight == 1) return true;
  if (ovLight == 2) return false;

  if (clockIsValid()) {
    struct tm localTime;
    if (getLocalTime(&localTime, 0)) {
      int minuteOfDay = localTime.tm_hour * 60 + localTime.tm_min;
      // Strong clock windows prevent indoor lighting from falsely changing mode.
      if (clockNightCore(minuteOfDay)) return true;
      if (clockDayCore(minuteOfDay)) return false;
      // During dawn/dusk, use the measured light level to choose the transition.
    }
  }

  // LDR-only fallback when NTP is unavailable, and LDR-assisted twilight detection.
  if (darkness > DARK_ON) return true;
  if (darkness < DARK_OFF) return false;
  candidateAvailable = false; // hysteresis band: retain current mode
  return isNight;
}

void updateNight() {
  static unsigned long candidateSince = 0;
  static bool pendingCandidate = false;
  unsigned long now = millis();

  bool available = false;
  bool candidate = getNightCandidate(available);
  if (!available || candidate == isNight) {
    candidateSince = 0;
    pendingCandidate = isNight;
    return;
  }

  if (candidateSince == 0 || pendingCandidate != candidate) {
    candidateSince = now;
    pendingCandidate = candidate;
  }
  if (elapsed(now, candidateSince, tNightHold())) {
    setNight(candidate);
    candidateSince = 0;
  }
}

// ================= ENVIRONMENT ALERTS =================
void checkEnvironment() {
  unsigned long now = millis();
  float shownTemp = ovTemp ? 35.0f : temp;
  float shownHum = ovHum ? 85.0f : hum;

  if (!isnan(shownTemp)) {
    if (shownTemp > TEMP_MAX) {
      if (!tempAlerted || elapsed(now, lastTempAlert, tEnvCooldown())) {
        tempAlerted = true;
        lastTempAlert = now;
        notifyLog("Warning: pantry temperature is " + String(shownTemp, 1) + " C (limit " + String(TEMP_MAX, 0) + " C).");
      }
    } else if (shownTemp < TEMP_RESET && tempAlerted) {
      tempAlerted = false;
      notifyLog("Temperature recovered: " + String(shownTemp, 1) + " C.");
    }
  }

  if (!isnan(shownHum)) {
    if (shownHum > HUM_MAX) {
      if (!humAlerted || elapsed(now, lastHumAlert, tEnvCooldown())) {
        humAlerted = true;
        lastHumAlert = now;
        notifyLog("Warning: pantry humidity is " + String(shownHum, 0) + " % (limit " + String(HUM_MAX, 0) + " %).");
      }
    } else if (shownHum < HUM_RESET && humAlerted) {
      humAlerted = false;
      notifyLog("Humidity recovered: " + String(shownHum, 0) + " %.");
    }
  }

  if (dhtFailCount >= 3 && (lastSensorFaultAlert == 0 || elapsed(now, lastSensorFaultAlert, SENSOR_FAULT_ALERT_MS))) {
    lastSensorFaultAlert = now;
    notifyLog("Sensor warning: repeated invalid DHT11 readings. Check sensor and wiring.");
  }
}

// ================= DOOR AND ALARM LOGIC =================
void startEntryDelay(const char* reason) {
  if (!armed || !isNight || alarmState != ST_IDLE) return;
  alarmState = ST_ENTRY;
  stateStart = millis();
  notifyLog(String("Activity at night while armed (") + reason + "). Send /disarm within " +
            String(tEntryDelay() / 1000UL) + " s or the alarm will sound.");
}

void handleDoor() {
  unsigned long now = millis();
  bool tripEdge = trippedNow && !lastTrip;
  bool pirEdge = pirNow && !lastPir;
  lastTrip = trippedNow;
  lastPir = pirNow;

  bool graceComplete = elapsed(now, armedAt, tArmGrace());
  bool alarmCapable = armed && isNight && alarmState == ST_IDLE && graceComplete;
  if (alarmCapable && (tripEdge || pirEdge)) {
    startEntryDelay(tripEdge ? "entrance tripwire" : "PIR motion");
    return;
  }

  if (tripEdge && alarmState == ST_IDLE &&
      (lastDoorMsg == 0 || elapsed(now, lastDoorMsg, tLockout()))) {
    lastDoorMsg = now;
    bool pirRecent = pirNow || (lastPirHigh != 0 && !elapsed(now, lastPirHigh, PIR_RECENT_MS));
    notifyLog(String("Door activity detected; likely ") + (pirRecent ? "exit" : "entry") +
              " (direction estimate is approximate).");
  }
}

void updateAlarm() {
  unsigned long now = millis();
  if (alarmState == ST_ENTRY && elapsed(now, stateStart, tEntryDelay())) {
    alarmState = ST_ALARM;
    stateStart = now;
    notifyLog("ALARM: entry delay expired without disarm. Siren is on.");
  } else if (alarmState == ST_ALARM && elapsed(now, stateStart, ALARM_MAX_MS)) {
    alarmState = ST_IDLE;
    notifyLog("Siren stopped after timeout. Security remains armed.");
  }
}

void autoRearm() {
  if (!AUTO_REARM_ENABLED || armed || !isNight) return;
  if (elapsed(millis(), autoRearmSince, tAutoRearm())) setArmed(true, "auto re-arm");
}

// ================= OUTPUTS / BUTTON =================
void updateOutputs() {
  unsigned long now = millis();
  bool toneOn = false;
  bool green = false;
  bool red = false;

  switch (alarmState) {
    case ST_IDLE:
      green = armed;
      red = !armed;
      break;

    case ST_ENTRY: {
      // Fast visual warning and short, rapid warning beeps during entry delay.
      bool phase = ((now / 125UL) % 2UL) == 0;
      green = phase;
      red = !phase;
      toneOn = ((now / 250UL) % 2UL) == 0; // 125 ms on, 125 ms off
      break;
    }

    case ST_ALARM: {
      // Rapidly alternate the LEDs while keeping the siren tone continuous.
      bool phase = ((now / 100UL) % 2UL) == 0;
      green = phase;
      red = !phase;
      toneOn = true;
      break;
    }
  }

  digitalWrite(GREEN_PIN, green ? HIGH : LOW);
  digitalWrite(RED_PIN, red ? HIGH : LOW);

  // tone() generates the square wave required by a passive piezo buzzer.
  // Only change the tone state when necessary so it is not restarted each loop.
  static bool previousToneOn = false;
  if (toneOn && !previousToneOn) {
    tone(BUZZER_PIN, 2500); // 2.5 kHz audible alarm tone
  } else if (!toneOn && previousToneOn) {
    noTone(BUZZER_PIN);
    digitalWrite(BUZZER_PIN, BUZZER_OFF);
  }
  previousToneOn = toneOn;
}

void handleButton() {
  int reading = digitalRead(BUTTON_PIN);
  unsigned long now = millis();
  if (reading != btnLast) {
    btnChange = now;
    btnLast = reading;
  }
  if (elapsed(now, btnChange, 50UL) && reading != btnStable) {
    btnStable = reading;
    if (btnStable == LOW) {
      if (armed || alarmState != ST_IDLE) setArmed(false, "button");
      else Serial.println("Button pressed: already disarmed. Arm with /arm in Telegram.");
    }
  }
}

// ================= TELEGRAM =================
void handleCommand(String command) {
  command.trim();
  int at = command.indexOf('@');
  if (at > 0) command = command.substring(0, at);
  command.toLowerCase();

  if (command == "/arm") {
    setArmed(true, "Telegram");
  } else if (command == "/disarm") {
    setArmed(false, "Telegram");
  } else if (command == "/status") {
    notify(buildStatus());
  } else if (command == "/log") {
    notify(getLog());
  } else if (command == "/help" || command == "/start") {
    notify("Commands:\n/arm - arm security\n/disarm - disarm and silence\n/status - system status\n/log - recent events");
  } else {
    notify("Unknown command. Send /help.");
  }
}

void handleTelegram() {
  static unsigned long lastPoll = 0;
  unsigned long now = millis();
  if (!elapsed(now, lastPoll, TELEGRAM_POLL_MS)) return;
  lastPoll = now;
  if (WiFi.status() != WL_CONNECTED || !telegramTlsReady) return;

  // Drain pre-existing updates before accepting commands after boot. This prevents
  // a stale queued /disarm from undoing the restored armed state after a reboot.
  int count = bot.getUpdates(bot.last_message_received + 1);
  if (!telegramBacklogCleared) {
    if (count <= 0) {
      telegramBacklogCleared = true;
      Serial.println("Old Telegram updates cleared; command processing enabled.");
    }
    return;
  }
  if (count <= 0) return;
  for (int i = 0; i < count; i++) {
    String chat = String(bot.messages[i].chat_id);
    if (chat != String(CHAT_ID)) {
      Serial.println("Ignored Telegram message from unauthorized chat.");
      continue;
    }
    handleCommand(bot.messages[i].text);
  }
}

// ================= WIFI / TIME =================
void startTimeSync() {
  if (timeConfigured) return;
  configTime(GMT_OFFSET_SEC, 0, NTP_SERVER_1, NTP_SERVER_2);
  timeConfigured = true;
  Serial.println("NTP time synchronization requested.");
}

void wifiWatch() {
  static unsigned long lastAttempt = 0;
  static bool wasConnected = false;
  unsigned long now = millis();
  bool connected = WiFi.status() == WL_CONNECTED;

  if (connected && !wasConnected) {
    Serial.println("WiFi connected.");
    notifyLog("WiFi connection restored.");
    startTimeSync();
  } else if (!connected && wasConnected) {
    Serial.println("WiFi connection lost; local monitoring continues.");
    logEvent("WiFi connection lost.");
  }
  wasConnected = connected;

  if (!connected && elapsed(now, lastAttempt, WIFI_RETRY_MS)) {
    lastAttempt = now;
    Serial.println("Attempting WiFi reconnection...");
    WiFi.reconnect();
  }

  bool valid = clockIsValid();
  if (valid && !timeWasValid) notifyLog("NTP time is now available: " + nowStr());
  if (!valid && timeWasValid) logEvent("NTP time unavailable; using LDR-only mode detection.");
  timeWasValid = valid;
}

// ================= DEBUG MODE =================
void printDebugMenu() {
  Serial.println();
  Serial.println("===== DEBUG MODE (shortened timers) =====");
  Serial.println("0 = exit debug mode");
  Serial.println("1 = fake PIR motion (3 s)");
  Serial.println("2 = fake tripwire break (800 ms)");
  Serial.println("3 = force night");
  Serial.println("4 = force day");
  Serial.println("5 = release ALL sensor overrides");
  Serial.println("6 = toggle fake high temperature (35 C)");
  Serial.println("7 = toggle fake high humidity (85 %)");
  Serial.println("8 = arm / disarm toggle");
  Serial.println("9 = status (Serial + Telegram)");
  Serial.println("Debug exits after 5 minutes without input.");
}

void enterDebug() {
  debugMode = true;
  debugLastInput = millis();
  printDebugMenu();
  notify("Debug mode ON. Timers shortened; simulated sensor values enabled only when selected.");
}

void clearOverrides() {
  ovPirStart = ovPirDuration = 0;
  ovTripStart = ovTripDuration = 0;
  ovLight = 0;
  ovTemp = false;
  ovHum = false;
  // Reset edge history so an override cannot leave a stale active edge behind.
  lastPir = pirNow;
  lastTrip = trippedNow;
}

void exitDebug(const char* reason) {
  clearOverrides();
  debugMode = false;
  notify(String("Back to user mode (") + reason + "). All overrides cleared.");
}

void processSerialCmd(char c) {
  if (c == '0') {
    if (debugMode) exitDebug("serial");
    else enterDebug();
    return;
  }
  if (!debugMode) {
    Serial.println("User mode. Send 0 to enter debug mode.");
    return;
  }
  debugLastInput = millis();
  unsigned long now = millis();
  switch (c) {
    case '1': ovPirStart = now; ovPirDuration = 3000UL; Serial.println("Fake PIR motion for 3 s"); break;
    case '2': ovTripStart = now; ovTripDuration = 800UL; Serial.println("Fake tripwire for 800 ms"); break;
    case '3': ovLight = 1; Serial.println("Forced night"); break;
    case '4': ovLight = 2; Serial.println("Forced day"); break;
    case '5': clearOverrides(); Serial.println("All sensor overrides released"); break;
    case '6': ovTemp = !ovTemp; Serial.println(ovTemp ? "Fake high temperature ON" : "Fake temperature OFF"); break;
    case '7': ovHum = !ovHum; Serial.println(ovHum ? "Fake high humidity ON" : "Fake humidity OFF"); break;
    case '8': setArmed(!armed, "debug"); break;
    case '9': notify(buildStatus()); break;
    default: Serial.println("Unknown debug command. Options are 0 to 9."); break;
  }
}

void handleSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
    processSerialCmd(c);
  }
  if (debugMode && elapsed(millis(), debugLastInput, DEBUG_TIMEOUT_MS)) exitDebug("timeout");
}

// ================= SETUP / LOOP =================
void setup() {
  Serial.begin(115200);
  delay(200);

  pinMode(PIR_PIN, INPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(RED_PIN, OUTPUT);
  pinMode(GREEN_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  digitalWrite(TRIG_PIN, LOW);
  digitalWrite(BUZZER_PIN, BUZZER_OFF);
  digitalWrite(RED_PIN, HIGH);
  digitalWrite(GREEN_PIN, LOW);
  dht.begin();

  preferences.begin("pantry", false);
  armed = preferences.getBool("armed", false);
  unsigned long now = millis();
  armedAt = now; // restored armed state receives a fresh exit grace period
  disarmedAt = now;
  autoRearmSince = now;

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS); // non-blocking: local sensors start immediately

  // Proof-of-concept only: skip server certificate verification.
  // This allows HTTPS requests without embedding a root CA certificate,
  // but it makes the connection vulnerable to man-in-the-middle attacks.
  secured_client.setInsecure();
  telegramTlsReady = true;
  Serial.println("WARNING: Telegram TLS certificate verification is DISABLED (proof of concept).");

  darkness = readDarkness();
  // Initial mode uses the clock if already valid, otherwise the calibrated LDR.
  bool available = false;
  bool initialNight = getNightCandidate(available);
  isNight = available ? initialNight : (darkness > ((DARK_ON + DARK_OFF) / 2));
  nightSince = millis();
  if (!armed && isNight) autoRearmSince = millis();

  Serial.println("Smart Pantry Monitor v2 starting.");
  Serial.println(armed ? "Restored security state: ARMED (fresh exit grace applied
)." : "Security state: DISARMED.");
  Serial.println("Mode detection: " + clockModeSource());
  logEvent(String("Pantry monitor online. State: ") + (armed ? "ARMED" : "DISARMED") +
           ". Mode: " + (isNight ? "night" : "day"));
  Serial.println("Send 0 in Serial Monitor to enter debug mode.");
}

void loop() {
  handleSerial();
  updateSensors();
  updateNight();
  handleDoor();
  updateAlarm();
  checkEnvironment();
  autoRearm();
  handleButton();
  handleTelegram();
  updateOutputs();
  wifiWatch();
  delay(5);
}
