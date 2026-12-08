#pragma once

#include <Arduino.h>
#include <stddef.h>

#ifndef FW_VERSION
#define FW_VERSION "1.0.0"
#endif

#ifndef FW_BOARD
#define FW_BOARD "esp32-s3-devkitc-1"
#endif

#ifndef GITHUB_REPO
#define GITHUB_REPO "henrykoz/fox-esp32-monitor"
#endif

struct GithubUpdateInfo {
  bool checkOk = false;
  bool updateAvailable = false;
  char currentVersion[24] = FW_VERSION;
  char latestVersion[24] = "";
  char downloadUrl[256] = "";
  char message[128] = "";
};

// Fetch latest release manifest.json from GitHub Releases and compare versions.
bool checkGithubUpdate(GithubUpdateInfo &out);

// Download firmware binary from GitHub Releases over HTTPS and flash via Update.
// Caller should reboot on success.
bool installGithubUpdate(const char *binUrl, char *errOut, size_t errOutSize);
