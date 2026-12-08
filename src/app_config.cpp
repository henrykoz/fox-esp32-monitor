#include "app_config.h"

#include <Preferences.h>
#include <cstring>

#if defined(__has_include)
#if __has_include("config.h")
#include "config.h"
#endif
#endif

static const char *kPrefsNamespace = "foxmon";

static void copyStr(char *dst, size_t dstSize, const char *src) {
  if (dstSize == 0) {
    return;
  }
  if (src == nullptr) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

static bool isPlaceholderSsid(const char *ssid) {
  return ssid == nullptr || ssid[0] == '\0' || strcmp(ssid, "YOUR_WIFI_SSID") == 0;
}

static bool isPlaceholderPassword(const char *pw) {
  return pw == nullptr || strcmp(pw, "YOUR_WIFI_PASSWORD") == 0;
}

static uint32_t clampPollInterval(uint32_t ms) {
  if (ms < kMinPollIntervalMs) {
    return kMinPollIntervalMs;
  }
  if (ms > kMaxPollIntervalMs) {
    return kMaxPollIntervalMs;
  }
  return ms;
}

static void populateDefaults(AppConfig &cfg) {
  memset(&cfg, 0, sizeof(cfg));

#ifdef WIFI_SSID
  if (!isPlaceholderSsid(WIFI_SSID)) {
    copyStr(cfg.wifiSsid, sizeof(cfg.wifiSsid), WIFI_SSID);
  }
#endif

#ifdef WIFI_PASSWORD
  if (!isPlaceholderPassword(WIFI_PASSWORD) && cfg.wifiSsid[0] != '\0') {
    copyStr(cfg.wifiPassword, sizeof(cfg.wifiPassword), WIFI_PASSWORD);
  }
#endif

#ifdef INVERTER_IP
  copyStr(cfg.inverterIp, sizeof(cfg.inverterIp), INVERTER_IP);
#else
  copyStr(cfg.inverterIp, sizeof(cfg.inverterIp), "192.168.1.100");
#endif

#ifdef INVERTER_PORT
  cfg.inverterPort = static_cast<uint16_t>(INVERTER_PORT);
#else
  cfg.inverterPort = kDefaultInverterPort;
#endif

#ifdef MODBUS_UNIT_ID
  cfg.modbusUnitId = static_cast<uint8_t>(MODBUS_UNIT_ID);
#else
  cfg.modbusUnitId = kDefaultModbusUnitId;
#endif

#ifdef POLL_INTERVAL_MS
  cfg.pollIntervalMs = clampPollInterval(static_cast<uint32_t>(POLL_INTERVAL_MS));
#else
  cfg.pollIntervalMs = kDefaultPollIntervalMs;
#endif
}

void loadConfig(AppConfig &cfg) {
  populateDefaults(cfg);

  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, true)) {
    return;
  }

  const bool configured = prefs.getBool("configured", false);
  if (configured) {
    String ssid = prefs.getString("wifi_ssid", "");
    String pass = prefs.getString("wifi_pass", "");
    String ip = prefs.getString("inv_ip", cfg.inverterIp);

    copyStr(cfg.wifiSsid, sizeof(cfg.wifiSsid), ssid.c_str());
    copyStr(cfg.wifiPassword, sizeof(cfg.wifiPassword), pass.c_str());
    copyStr(cfg.inverterIp, sizeof(cfg.inverterIp), ip.c_str());
    cfg.inverterPort = prefs.getUShort("inv_port", kDefaultInverterPort);
    cfg.modbusUnitId = prefs.getUChar("unit_id", kDefaultModbusUnitId);
    cfg.pollIntervalMs = clampPollInterval(prefs.getUInt("poll_ms", kDefaultPollIntervalMs));
  }

  prefs.end();
}

bool saveConfig(const AppConfig &cfg) {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    return false;
  }

  prefs.putBool("configured", true);
  prefs.putString("wifi_ssid", cfg.wifiSsid);
  prefs.putString("wifi_pass", cfg.wifiPassword);
  prefs.putString("inv_ip", cfg.inverterIp);
  prefs.putUShort("inv_port", cfg.inverterPort);
  prefs.putUChar("unit_id", cfg.modbusUnitId);
  prefs.putUInt("poll_ms", clampPollInterval(cfg.pollIntervalMs));
  prefs.end();
  return true;
}

void clearConfig() {
  Preferences prefs;
  if (!prefs.begin(kPrefsNamespace, false)) {
    return;
  }
  prefs.clear();
  prefs.end();
}

bool hasWifiConfig(const AppConfig &cfg) {
  return cfg.wifiSsid[0] != '\0';
}

bool parseInverterIp(const AppConfig &cfg, IPAddress &outIp) {
  return cfg.inverterIp[0] != '\0' && outIp.fromString(cfg.inverterIp);
}
