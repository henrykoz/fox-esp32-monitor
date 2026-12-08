// Fox ESS H1-5.0-E-G2 read-only Modbus TCP monitor.
//
// Polls PV1 voltage/current/power, inverter running state and fault codes
// over Modbus TCP (function 0x03, holding registers). No writes are issued.
//
// Register map: nathanmarlor/foxess_modbus, commit 94252f06 (2026-11-06).
// See README.md for addresses, scales, signedness and source permalinks.

#include <Arduino.h>
#include <cstring>
#include <cstdio>
#include <WiFi.h>
#include "ModbusClientTCP.h"
#include "app_config.h"
#include "web_portal.h"

// --- H1 G2 holding registers (FC 0x03). Addresses are not the H1 G1 31xxx set.
// Status + PV1 V/I sit in a short block; PV1 power is a separate register.
static const uint16_t REG_STATUS1 = 39063;  // G2 status word 1 (unsigned)
static const uint16_t REG_STATUS3 = 39065;  // G2 on/off-grid flag (unsigned)
static const uint16_t REG_FAULT_0 = 39067;  // Fault bitfield word 0
static const uint16_t REG_FAULT_1 = 39068;
static const uint16_t REG_FAULT_2 = 39069;
static const uint16_t REG_PV1_VOLT = 39070;  // signed, scale 0.1 V
static const uint16_t REG_PV1_CURR = 39071;  // signed, scale 0.01 A
static const uint16_t REG_PV1_POWER = 39280; // signed, scale 0.001 kW (16-bit)

// Grid CT (import/export) and house load sit in the 31xxx holding block on H1 G2.
static const uint16_t REG_GRID_CT = 31014;    // signed, 1 W (>0 export, <0 import)
static const uint16_t REG_LOAD_POWER = 31016; // signed, 1 W

// One contiguous read covers 39063..39071 inclusive (9 registers).
static const uint16_t BLOCK_START = REG_STATUS1;
static const uint16_t BLOCK_COUNT = 9;  // 39063 .. 39071

// One contiguous read covers 31014..31016 inclusive (3 registers).
static const uint16_t GRID_BLOCK_START = REG_GRID_CT;
static const uint16_t GRID_BLOCK_COUNT = 3;  // 31014 .. 31016

static const uint32_t TOKEN_BLOCK = 1;
static const uint32_t TOKEN_POWER = 2;
static const uint32_t TOKEN_GRID = 3;

static const uint32_t WIFI_RETRY_MS = 5000;
static const uint32_t SERIAL_WAIT_MS = 4000;
static const uint32_t RESPONSE_TIMEOUT_MS = 4000;
static const uint32_t AP_RETRY_STA_MS = 5UL * 60UL * 1000UL;  // 5 minutes

// Onboard BOOT button on ESP32 / ESP32-S3 DevKitC-1 (active-low).
// Hold for 5 seconds to clear saved settings and enter setup hotspot mode.
static const uint8_t RESET_BUTTON_PIN = 0;
static const uint32_t RESET_HOLD_MS = 5000;
static const char *kSetupApSsid = "FoxMonitor-Setup";

WiFiClient wifiClient;
ModbusClientTCP mb(wifiClient);

AppConfig g_config;
MonitorSnapshot g_snapshot;
IPAddress inverterIp;
bool g_inverterIpValid = false;

struct Readings {
  bool blockOk = false;
  bool powerOk = false;
  bool gridOk = false;
  bool blockErr = false;
  bool powerErr = false;
  bool gridErr = false;
  char errText[96] = {0};

  uint16_t status1 = 0;
  uint16_t status3 = 0;
  uint16_t fault[3] = {0, 0, 0};
  int16_t pv1VoltRaw = 0;
  int16_t pv1CurrRaw = 0;
  int16_t pv1PowerRaw = 0;
  int16_t gridCtRaw = 0;
  int16_t loadPowerRaw = 0;
};

volatile bool g_haveBlock = false;
volatile bool g_havePower = false;
volatile bool g_haveGrid = false;
Readings g_readings;
uint32_t g_pollStartedMs = 0;
bool g_pollInFlight = false;
uint32_t g_lastPollMs = 0;
uint32_t g_lastWifiAttemptMs = 0;
bool g_wifiWasConnected = false;
bool g_staPortalStarted = false;
uint32_t g_apStartedMs = 0;
uint32_t g_resetPressStartMs = 0;

static int16_t asI16(uint16_t value) {
  return static_cast<int16_t>(value);
}

// G2 state is a bitfield, not the H1 G1 enumerated "code 3".
// Source: ModbusG2InverterStateSensor.native_value in foxess_modbus.
static const char *decodeState(uint16_t status1, uint16_t status3) {
  if ((status1 & 0x40) != 0) {
    return "Fault";
  }
  if ((status3 & 0x01) != 0) {
    return "Off Grid";
  }
  if ((status1 & 0x04) != 0) {
    return "On Grid";
  }
  if ((status1 & 0x01) != 0) {
    return "Standby";
  }
  return "Unknown";
}

// Fault names for H1_G2_144 (manager firmware newer than 1.44).
// Source: H3_PRO_KH_133_FAULTS in foxess_modbus (shared with H1 G2 1.44+).
// "BMS Lost Fault" is annotated in that source as "KH_133 only".
static const char *kFault0[16] = {
    "PV Over-voltage",
    "DC arc fault",
    "String reverse connection",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    "Grid Lost Fault",
    "Grid Voltage Fault",
    nullptr,
    nullptr,
    "Grid Frequency Fault",
    nullptr,
    nullptr,
    "Output Over-current Fault",
    "Output DC Over-current Fault",
};

static const char *kFault1[16] = {
    "Residual Current Consistency Fault",
    "Ground Connection Fault",
    "Low Insulation Resistante Fault",
    "Inverter Over-temperature Fault",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    "Energy Storage Equipment Abnormal Fault",
    "Isolated Island Fault",
    nullptr,
    nullptr,
    nullptr,
    "Off-grid Output Overload Fault",
    nullptr,
};

static const char *kFault2[16] = {
    nullptr,
    nullptr,
    nullptr,
    "External Fan Fault",
    "Energy Storage Reverse Connection Fault",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    "Meter Lost Fault",
    "BMS Lost Fault",
    nullptr,
    nullptr,
    nullptr,
    nullptr,
    nullptr,
};

static void appendFaults(char *out, size_t outSize, uint16_t word, const char *const names[16],
                         uint8_t wordIndex) {
  for (uint8_t bit = 0; bit < 16; bit++) {
    if ((word & (1u << bit)) == 0) {
      continue;
    }
    const char *name = names[bit];
    char fallback[32];
    if (name == nullptr) {
      snprintf(fallback, sizeof(fallback), "unknown bit %u in word %u", bit, wordIndex);
      name = fallback;
    }
    if (out[0] != '\0') {
      strncat(out, "; ", outSize - strlen(out) - 1);
    }
    strncat(out, name, outSize - strlen(out) - 1);
  }
}

static void formatFaults(char *out, size_t outSize, const uint16_t fault[3]) {
  out[0] = '\0';
  if (fault[0] == 0 && fault[1] == 0 && fault[2] == 0) {
    strncpy(out, "none", outSize - 1);
    out[outSize - 1] = '\0';
    return;
  }
  appendFaults(out, outSize, fault[0], kFault0, 0);
  appendFaults(out, outSize, fault[1], kFault1, 1);
  appendFaults(out, outSize, fault[2], kFault2, 2);
  if (out[0] == '\0') {
    strncpy(out, "none", outSize - 1);
  }
}

static bool parseBlock(ModbusMessage &response, Readings *out) {
  // PDU: server id, function, byte count, then registers MSB first.
  if (response.size() < 3 + (BLOCK_COUNT * 2)) {
    snprintf(out->errText, sizeof(out->errText),
             "short status/PV block response (%u bytes)", response.size());
    return false;
  }
  uint16_t regs[BLOCK_COUNT];
  uint16_t idx = 3;
  for (uint16_t i = 0; i < BLOCK_COUNT; i++) {
    idx = response.get(idx, regs[i]);
  }
  out->status1 = regs[REG_STATUS1 - BLOCK_START];
  out->status3 = regs[REG_STATUS3 - BLOCK_START];
  out->fault[0] = regs[REG_FAULT_0 - BLOCK_START];
  out->fault[1] = regs[REG_FAULT_1 - BLOCK_START];
  out->fault[2] = regs[REG_FAULT_2 - BLOCK_START];
  out->pv1VoltRaw = asI16(regs[REG_PV1_VOLT - BLOCK_START]);
  out->pv1CurrRaw = asI16(regs[REG_PV1_CURR - BLOCK_START]);
  return true;
}

static bool parsePower(ModbusMessage &response, Readings *out) {
  if (response.size() < 5) {
    snprintf(out->errText, sizeof(out->errText),
             "short PV power response (%u bytes)", response.size());
    return false;
  }
  uint16_t raw = 0;
  response.get(3, raw);
  out->pv1PowerRaw = asI16(raw);
  return true;
}

static bool parseGridBlock(ModbusMessage &response, Readings *out) {
  if (response.size() < 3 + (GRID_BLOCK_COUNT * 2)) {
    snprintf(out->errText, sizeof(out->errText),
             "short grid/load response (%u bytes)", response.size());
    return false;
  }
  uint16_t regs[GRID_BLOCK_COUNT];
  uint16_t idx = 3;
  for (uint16_t i = 0; i < GRID_BLOCK_COUNT; i++) {
    idx = response.get(idx, regs[i]);
  }
  out->gridCtRaw = asI16(regs[REG_GRID_CT - GRID_BLOCK_START]);
  out->loadPowerRaw = asI16(regs[REG_LOAD_POWER - GRID_BLOCK_START]);
  return true;
}

static void recordAndPrintReadings(const Readings &r) {
  char line[384];
  char faultText[192];

  if (!r.blockOk) {
    const char *err = r.errText[0] ? r.errText : "status/PV block read failed";
    g_snapshot.lastPollOk = false;
    snprintf(g_snapshot.lastError, sizeof(g_snapshot.lastError), "Poll failed: %s", err);
    Serial.printf("Poll failed: %s\n", err);
    return;
  }

  formatFaults(faultText, sizeof(faultText), r.fault);

  const float volts = r.pv1VoltRaw * 0.1f;
  const float amps = (r.pv1CurrRaw < 0) ? 0.0f : (r.pv1CurrRaw * 0.01f);
  const int watts = (r.pv1PowerRaw < 0) ? 0 : static_cast<int>(r.pv1PowerRaw);
  const int gridNet = static_cast<int>(r.gridCtRaw);
  const int gridExport = (gridNet > 0) ? gridNet : 0;
  const int gridImport = (gridNet < 0) ? -gridNet : 0;
  const int loadWatts = static_cast<int>(r.loadPowerRaw);
  const char *state = decodeState(r.status1, r.status3);

  g_snapshot.hasReading = true;
  g_snapshot.lastPollOk = true;
  g_snapshot.powerOk = r.powerOk;
  g_snapshot.gridOk = r.gridOk;
  g_snapshot.lastUpdateMs = millis();
  g_snapshot.pv1Volts = volts;
  g_snapshot.pv1Amps = amps;
  g_snapshot.pv1Watts = watts;
  g_snapshot.gridNetWatts = gridNet;
  g_snapshot.gridImportWatts = gridImport;
  g_snapshot.gridExportWatts = gridExport;
  g_snapshot.loadWatts = loadWatts;
  g_snapshot.status1 = r.status1;
  g_snapshot.status3 = r.status3;
  strncpy(g_snapshot.state, state, sizeof(g_snapshot.state) - 1);
  g_snapshot.state[sizeof(g_snapshot.state) - 1] = '\0';
  strncpy(g_snapshot.faults, faultText, sizeof(g_snapshot.faults) - 1);
  g_snapshot.faults[sizeof(g_snapshot.faults) - 1] = '\0';

  char gridText[48];
  if (!r.gridOk) {
    snprintf(gridText, sizeof(gridText), "Grid: unread | Load: unread");
  } else if (gridExport > 0) {
    snprintf(gridText, sizeof(gridText), "Grid: Export %d W | Load: %d W", gridExport, loadWatts);
  } else if (gridImport > 0) {
    snprintf(gridText, sizeof(gridText), "Grid: Import %d W | Load: %d W", gridImport, loadWatts);
  } else {
    snprintf(gridText, sizeof(gridText), "Grid: 0 W | Load: %d W", loadWatts);
  }

  if (r.powerOk) {
    snprintf(line, sizeof(line),
             "PV1: %.1f V  %.2f A  %d W | %s | State: %s (status1=0x%04X status3=0x%04X) | Fault: %s",
             volts, amps, watts, gridText, state, r.status1, r.status3, faultText);
  } else {
    snprintf(line, sizeof(line),
             "PV1: %.1f V  %.2f A  power unread | %s | State: %s (status1=0x%04X status3=0x%04X) | Fault: %s",
             volts, amps, gridText, state, r.status1, r.status3, faultText);
  }

  if ((!r.powerOk || !r.gridOk) && r.errText[0]) {
    snprintf(g_snapshot.lastError, sizeof(g_snapshot.lastError), "Partial read failed: %s", r.errText);
    Serial.printf("Partial read failed: %s\n", r.errText);
  } else {
    g_snapshot.lastError[0] = '\0';
  }
  Serial.println(line);
}

static void handleData(ModbusMessage response, uint32_t token) {
  if (token == TOKEN_BLOCK) {
    g_readings.blockOk = parseBlock(response, &g_readings);
    g_readings.blockErr = !g_readings.blockOk;
    g_haveBlock = true;
  } else if (token == TOKEN_POWER) {
    g_readings.powerOk = parsePower(response, &g_readings);
    g_readings.powerErr = !g_readings.powerOk;
    g_havePower = true;
  } else if (token == TOKEN_GRID) {
    g_readings.gridOk = parseGridBlock(response, &g_readings);
    g_readings.gridErr = !g_readings.gridOk;
    g_haveGrid = true;
  }
}

static void handleError(Error error, uint32_t token) {
  ModbusError me(error);
  const char *which = (token == TOKEN_BLOCK)
                          ? "status/PV block"
                          : ((token == TOKEN_POWER) ? "PV1 power" : "grid/load block");
  snprintf(g_readings.errText, sizeof(g_readings.errText), "%s: %s", which, (const char *)me);
  if (token == TOKEN_BLOCK) {
    g_readings.blockOk = false;
    g_readings.blockErr = true;
    g_haveBlock = true;
  } else if (token == TOKEN_POWER) {
    g_readings.powerOk = false;
    g_readings.powerErr = true;
    g_havePower = true;
  } else if (token == TOKEN_GRID) {
    g_readings.gridOk = false;
    g_readings.gridErr = true;
    g_haveGrid = true;
  }
}

static void waitForSerial() {
  Serial.begin(115200);
  const uint32_t start = millis();
  while (!Serial && (millis() - start) < SERIAL_WAIT_MS) {
    delay(10);
  }
  delay(200);
}

static bool connectWifi(bool isRetry) {
  if (WiFi.status() == WL_CONNECTED) {
    if (!g_wifiWasConnected) {
      Serial.print("Wi-Fi connected, IP ");
      Serial.println(WiFi.localIP());
      g_wifiWasConnected = true;
      if (!g_staPortalStarted) {
        webPortalBeginSta(&g_config, &g_snapshot);
        g_staPortalStarted = true;
      }
    }
    return true;
  }

  if (g_wifiWasConnected) {
    Serial.println("Wi-Fi dropped; reconnecting...");
    g_wifiWasConnected = false;
  } else if (isRetry) {
    Serial.println("Wi-Fi not connected; retrying...");
  } else {
    Serial.printf("Connecting to Wi-Fi SSID '%s'...\n", g_config.wifiSsid);
  }

  WiFi.mode(WIFI_STA);
  WiFi.begin(g_config.wifiSsid, g_config.wifiPassword);

  const uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < 15000) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Wi-Fi connected, IP ");
    Serial.println(WiFi.localIP());
    g_wifiWasConnected = true;
    if (!g_staPortalStarted) {
      webPortalBeginSta(&g_config, &g_snapshot);
      g_staPortalStarted = true;
    }
    return true;
  }

  Serial.println("Wi-Fi connect failed.");
  WiFi.disconnect(true);
  return false;
}

static void checkResetButton() {
  if (digitalRead(RESET_BUTTON_PIN) == LOW) {
    if (g_resetPressStartMs == 0) {
      g_resetPressStartMs = millis();
    } else if ((millis() - g_resetPressStartMs) >= RESET_HOLD_MS) {
      Serial.println("BOOT button held for 5s — clearing saved settings and rebooting into setup mode...");
      clearConfig();
      Serial.flush();
      delay(200);
      ESP.restart();
    }
  } else {
    g_resetPressStartMs = 0;
  }
}

static bool startPoll() {
  g_readings = Readings();
  g_haveBlock = false;
  g_havePower = false;
  g_haveGrid = false;
  g_pollStartedMs = millis();
  g_pollInFlight = true;

  mb.setTarget(inverterIp, g_config.inverterPort);

  Error err = mb.addRequest(TOKEN_BLOCK, g_config.modbusUnitId, READ_HOLD_REGISTER, BLOCK_START, BLOCK_COUNT);
  if (err != SUCCESS) {
    ModbusError e(err);
    snprintf(g_snapshot.lastError, sizeof(g_snapshot.lastError),
             "Could not queue status/PV block read: %s", (const char *)e);
    Serial.printf("Could not queue status/PV block read: %s\n", (const char *)e);
    g_pollInFlight = false;
    return false;
  }

  err = mb.addRequest(TOKEN_POWER, g_config.modbusUnitId, READ_HOLD_REGISTER, REG_PV1_POWER, 1);
  if (err != SUCCESS) {
    ModbusError e(err);
    Serial.printf("Could not queue PV1 power read: %s\n", (const char *)e);
    g_readings.powerErr = true;
    g_havePower = true;
    snprintf(g_readings.errText, sizeof(g_readings.errText), "PV1 power: %s", (const char *)e);
  }

  err = mb.addRequest(TOKEN_GRID, g_config.modbusUnitId, READ_HOLD_REGISTER, GRID_BLOCK_START, GRID_BLOCK_COUNT);
  if (err != SUCCESS) {
    ModbusError e(err);
    Serial.printf("Could not queue grid/load read: %s\n", (const char *)e);
    g_readings.gridErr = true;
    g_haveGrid = true;
    snprintf(g_readings.errText, sizeof(g_readings.errText), "grid/load: %s", (const char *)e);
  }
  return true;
}

void setup() {
  pinMode(RESET_BUTTON_PIN, INPUT_PULLUP);
  waitForSerial();
  Serial.println();
  Serial.println("Fox ESS H1-5.0-E-G2 Modbus TCP monitor (read-only)");

  loadConfig(g_config);
  g_inverterIpValid = parseInverterIp(g_config, inverterIp);

  if (!hasWifiConfig(g_config)) {
    Serial.println("No Wi-Fi configured. Starting setup hotspot...");
    g_apStartedMs = millis();
    webPortalBeginAp(&g_config, &g_snapshot, kSetupApSsid);
    return;
  }

  Serial.printf("Target %s:%u  unit %u  poll %u ms\n",
                g_config.inverterIp, (unsigned)g_config.inverterPort,
                (unsigned)g_config.modbusUnitId, (unsigned)g_config.pollIntervalMs);

  if (!connectWifi(false)) {
    Serial.println("Could not join Wi-Fi at boot. Starting setup hotspot...");
    g_apStartedMs = millis();
    webPortalBeginAp(&g_config, &g_snapshot, kSetupApSsid);
    return;
  }

  if (!g_inverterIpValid) {
    snprintf(g_snapshot.lastError, sizeof(g_snapshot.lastError),
             "Invalid Inverter IP '%s'. Open /settings to fix.", g_config.inverterIp);
    Serial.printf("INVERTER_IP '%s' is not a valid IPv4 address. Open /settings in the web UI.\n",
                  g_config.inverterIp);
  }

  mb.onDataHandler(&handleData);
  mb.onErrorHandler(&handleError);
  mb.setTimeout(2000, 200);
  mb.begin();

  g_lastPollMs = millis() - g_config.pollIntervalMs;
}

void loop() {
  checkResetButton();
  webPortalLoop();

  if (webPortalIsApMode()) {
    // If Wi-Fi was previously configured (e.g. router was still booting after a power cut)
    // and nobody is connected to the setup hotspot for 5 minutes, reboot to retry STA.
    if (hasWifiConfig(g_config) &&
        WiFi.softAPgetStationNum() == 0 &&
        (millis() - g_apStartedMs) >= AP_RETRY_STA_MS) {
      Serial.println("Setup hotspot idle with saved Wi-Fi; rebooting to retry Wi-Fi...");
      Serial.flush();
      delay(100);
      ESP.restart();
    }
    delay(10);
    return;
  }

  if (WiFi.status() != WL_CONNECTED) {
    if ((millis() - g_lastWifiAttemptMs) >= WIFI_RETRY_MS) {
      g_lastWifiAttemptMs = millis();
      connectWifi(true);
    }
    delay(10);
    return;
  }

  if (!g_inverterIpValid) {
    delay(10);
    return;
  }

  if (g_pollInFlight) {
    if (g_haveBlock && g_havePower && g_haveGrid) {
      recordAndPrintReadings(g_readings);
      g_pollInFlight = false;
      g_lastPollMs = millis();
    } else if ((millis() - g_pollStartedMs) > RESPONSE_TIMEOUT_MS) {
      g_snapshot.lastPollOk = false;
      snprintf(g_snapshot.lastError, sizeof(g_snapshot.lastError),
               "Modbus response timed out. Will retry on the next poll.");
      Serial.println("Modbus response timed out. Will retry on the next poll.");
      g_pollInFlight = false;
      g_lastPollMs = millis();
    }
    delay(10);
    return;
  }

  if ((millis() - g_lastPollMs) >= g_config.pollIntervalMs) {
    if (!startPoll()) {
      g_lastPollMs = millis();
    }
  }

  delay(10);
}
