#include "github_ota.h"

#include <HTTPClient.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const char *kManifestUrl =
    "https://github.com/" GITHUB_REPO "/releases/latest/download/manifest.json";

static bool extractJsonString(const String &json, const char *key, char *out, size_t outSize) {
  if (outSize == 0) {
    return false;
  }
  out[0] = '\0';

  String pattern = String("\"") + key + "\"";
  int idx = json.indexOf(pattern);
  if (idx < 0) {
    return false;
  }
  idx += pattern.length();
  const int len = json.length();
  while (idx < len && (json[idx] == ' ' || json[idx] == '\t' || json[idx] == '\r' || json[idx] == '\n')) {
    idx++;
  }
  if (idx >= len || json[idx] != ':') {
    return false;
  }
  idx++;
  while (idx < len && (json[idx] == ' ' || json[idx] == '\t' || json[idx] == '\r' || json[idx] == '\n')) {
    idx++;
  }
  if (idx >= len || json[idx] != '"') {
    return false;
  }
  idx++;

  size_t pos = 0;
  while (idx < len && json[idx] != '"') {
    if (json[idx] == '\\' && (idx + 1) < len) {
      idx++;
    }
    if (pos + 1 < outSize) {
      out[pos++] = json[idx];
    }
    idx++;
  }
  out[pos] = '\0';
  return (idx < len && json[idx] == '"');
}

static void parseSemver(const char *ver, int &major, int &minor, int &patch) {
  major = minor = patch = 0;
  if (ver == nullptr) {
    return;
  }
  if (*ver == 'v' || *ver == 'V') {
    ver++;
  }
  sscanf(ver, "%d.%d.%d", &major, &minor, &patch);
}

static bool isNewerVersion(const char *latest, const char *current) {
  int lMaj, lMin, lPat;
  int cMaj, cMin, cPat;
  parseSemver(latest, lMaj, lMin, lPat);
  parseSemver(current, cMaj, cMin, cPat);
  if (lMaj != cMaj) return lMaj > cMaj;
  if (lMin != cMin) return lMin > cMin;
  return lPat > cPat;
}

bool checkGithubUpdate(GithubUpdateInfo &out) {
  out = GithubUpdateInfo();
  strncpy(out.currentVersion, FW_VERSION, sizeof(out.currentVersion) - 1);

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setRedirectLimit(5);
  http.setTimeout(15000);

  Serial.printf("Checking GitHub OTA manifest: %s\n", kManifestUrl);
  if (!http.begin(client, kManifestUrl)) {
    snprintf(out.message, sizeof(out.message), "Could not initialize HTTPS client");
    return false;
  }

  const int code = http.GET();
  if (code == HTTP_CODE_NOT_FOUND) {
    http.end();
    snprintf(out.message, sizeof(out.message),
             "No published GitHub release found yet (HTTP 404). Push a v* tag to publish one.");
    return false;
  }
  if (code != HTTP_CODE_OK) {
    http.end();
    snprintf(out.message, sizeof(out.message), "GitHub check failed (HTTP %d)", code);
    return false;
  }

  String body = http.getString();
  http.end();

  if (!extractJsonString(body, "version", out.latestVersion, sizeof(out.latestVersion))) {
    snprintf(out.message, sizeof(out.message), "Manifest missing 'version' field");
    return false;
  }
  if (!extractJsonString(body, FW_BOARD, out.downloadUrl, sizeof(out.downloadUrl))) {
    snprintf(out.message, sizeof(out.message), "Manifest missing binary for board '%s'", FW_BOARD);
    return false;
  }

  out.checkOk = true;
  out.updateAvailable = isNewerVersion(out.latestVersion, out.currentVersion);
  if (out.updateAvailable) {
    snprintf(out.message, sizeof(out.message), "Update available: v%s (current v%s)",
             out.latestVersion, out.currentVersion);
  } else {
    snprintf(out.message, sizeof(out.message), "Already up to date (v%s)", out.currentVersion);
  }
  return true;
}

bool installGithubUpdate(const char *binUrl, char *errOut, size_t errOutSize) {
  if (errOut && errOutSize > 0) {
    errOut[0] = '\0';
  }
  if (binUrl == nullptr ||
      (strncmp(binUrl, "https://github.com/", 19) != 0 &&
       strncmp(binUrl, "https://objects.githubusercontent.com/", 38) != 0)) {
    if (errOut) snprintf(errOut, errOutSize, "Refused non-GitHub firmware URL");
    return false;
  }

  WiFiClientSecure client;
  client.setInsecure();

  HTTPClient http;
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setRedirectLimit(5);
  http.setTimeout(30000);

  Serial.printf("Downloading GitHub OTA binary: %s\n", binUrl);
  if (!http.begin(client, binUrl)) {
    if (errOut) snprintf(errOut, errOutSize, "Could not initialize HTTPS download");
    return false;
  }

  const int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    if (errOut) snprintf(errOut, errOutSize, "Firmware download failed (HTTP %d)", code);
    return false;
  }

  const int contentLength = http.getSize();
  const size_t updateSize = (contentLength > 0) ? static_cast<size_t>(contentLength) : UPDATE_SIZE_UNKNOWN;

  if (!Update.begin(updateSize)) {
    if (errOut) snprintf(errOut, errOutSize, "Update.begin failed: %s", Update.errorString());
    http.end();
    return false;
  }

  WiFiClient *stream = http.getStreamPtr();
  const size_t written = Update.writeStream(*stream);
  http.end();

  if (contentLength > 0 && written != static_cast<size_t>(contentLength)) {
    Update.abort();
    if (errOut) {
      snprintf(errOut, errOutSize, "Incomplete download (%u / %d bytes)",
               static_cast<unsigned>(written), contentLength);
    }
    return false;
  }

  if (!Update.end(true)) {
    if (errOut) snprintf(errOut, errOutSize, "Update.end failed: %s", Update.errorString());
    return false;
  }

  Serial.printf("GitHub OTA complete (%u bytes)\n", static_cast<unsigned>(written));
  return true;
}
