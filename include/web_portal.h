#pragma once

#include <Arduino.h>
#include <stdint.h>
#include "app_config.h"

struct MonitorSnapshot {
  bool hasReading = false;
  bool lastPollOk = false;
  bool powerOk = false;
  bool gridOk = false;
  uint32_t lastUpdateMs = 0;

  float pv1Volts = 0.0f;
  float pv1Amps = 0.0f;
  int pv1Watts = 0;
  int gridNetWatts = 0;     // >0 = export (feed-in), <0 = import (consumption)
  int gridImportWatts = 0;  // >=0 W
  int gridExportWatts = 0;  // >=0 W
  int loadWatts = 0;        // House load in W
  uint16_t status1 = 0;
  uint16_t status3 = 0;
  char state[32] = "Waiting";
  char faults[192] = "none";
  char lastError[128] = "";
};

// Start local LAN web dashboard + settings server (port 80, mDNS fox-monitor.local).
void webPortalBeginSta(AppConfig *cfg, const MonitorSnapshot *snapshot);

// Start captive-portal Wi-Fi hotspot (192.168.4.1) for first-time / recovery setup.
void webPortalBeginAp(AppConfig *cfg, const MonitorSnapshot *snapshot, const char *apSsid);

// Service pending HTTP/DNS requests and deferred reboots. Call frequently from loop().
void webPortalLoop();

// Returns true when running in AP captive-portal setup mode.
bool webPortalIsApMode();
