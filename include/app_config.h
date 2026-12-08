#pragma once

#include <Arduino.h>
#include <IPAddress.h>
#include <stdint.h>

struct AppConfig {
  char wifiSsid[64];
  char wifiPassword[64];
  char inverterIp[40];
  uint16_t inverterPort;
  uint8_t modbusUnitId;
  uint32_t pollIntervalMs;
};

static const uint16_t kDefaultInverterPort = 502;
static const uint8_t kDefaultModbusUnitId = 247;
static const uint32_t kDefaultPollIntervalMs = 5000;
static const uint32_t kMinPollIntervalMs = 1000;
static const uint32_t kMaxPollIntervalMs = 60000;

// Load config from NVS (Preferences). Falls back to include/config.h defaults
// when no values have been saved to flash yet.
void loadConfig(AppConfig &cfg);

// Persist config to NVS (Preferences).
bool saveConfig(const AppConfig &cfg);

// Erase saved config from NVS so defaults / setup portal take over.
void clearConfig();

// Returns true if a non-empty Wi-Fi SSID is configured.
bool hasWifiConfig(const AppConfig &cfg);

// Validates cfg.inverterIp as an IPv4 address.
bool parseInverterIp(const AppConfig &cfg, IPAddress &outIp);
