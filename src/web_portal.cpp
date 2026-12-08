#include "web_portal.h"

#include "github_ota.h"
#include <ArduinoOTA.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static WebServer g_server(80);
static DNSServer g_dns;

static AppConfig *g_cfg = nullptr;
static const MonitorSnapshot *g_snap = nullptr;
static bool g_apMode = false;
static bool g_routesRegistered = false;
static bool g_otaStarted = false;
static bool g_pendingReboot = false;
static uint32_t g_rebootAtMs = 0;
static bool g_otaError = false;
static char g_otaErrorMsg[128] = "";

static const byte kDnsPort = 53;
static const char *kMdnsHost = "fox-monitor";

static String htmlEscape(const char *in) {
  String out;
  if (in == nullptr) {
    return out;
  }
  out.reserve(strlen(in) + 16);
  for (const char *p = in; *p != '\0'; ++p) {
    switch (*p) {
      case '&': out += F("&amp;"); break;
      case '<': out += F("&lt;"); break;
      case '>': out += F("&gt;"); break;
      case '"': out += F("&quot;"); break;
      case '\'': out += F("&#39;"); break;
      default: out += *p; break;
    }
  }
  return out;
}

static String jsonEscape(const char *in) {
  String out;
  if (in == nullptr) {
    return out;
  }
  out.reserve(strlen(in) + 16);
  for (const char *p = in; *p != '\0'; ++p) {
    switch (*p) {
      case '\\': out += F("\\\\"); break;
      case '"': out += F("\\\""); break;
      case '\n': out += F("\\n"); break;
      case '\r': out += F("\\r"); break;
      case '\t': out += F("\\t"); break;
      default: out += *p; break;
    }
  }
  return out;
}

static const char kCss[] PROGMEM =
    "body{font-family:-apple-system,BlinkMacSystemFont,Segoe UI,Roboto,sans-serif;"
    "margin:0;padding:16px;background:#0f172a;color:#e2e8f0;}"
    ".wrap{max-width:560px;margin:0 auto;}"
    "h1{font-size:1.3rem;margin:0 0 6px;}"
    ".sub{color:#94a3b8;font-size:.9rem;margin:0 0 16px;}"
    ".card{background:#1e293b;border:1px solid #334155;border-radius:12px;padding:16px;margin-bottom:14px;}"
    ".grid{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;}"
    ".metric{background:#0f172a;border-radius:8px;padding:12px;text-align:center;}"
    ".metric .v{font-size:1.4rem;font-weight:700;color:#38bdf8;}"
    ".metric .v.imp{color:#fb923c;}"
    ".metric .v.exp{color:#4ade80;}"
    ".metric .v.load{color:#c084fc;}"
    ".metric .l{font-size:.8rem;color:#94a3b8;margin-top:4px;}"
    ".row{display:flex;justify-content:space-between;gap:8px;padding:6px 0;border-bottom:1px solid #334155;}"
    ".row:last-child{border-bottom:none;}"
    ".k{color:#94a3b8;}"
    "label{display:block;font-size:.88rem;color:#cbd5e1;margin:10px 0 4px;}"
    "input{width:100%;box-sizing:border-box;padding:10px;border-radius:8px;"
    "border:1px solid #475569;background:#0f172a;color:#f8fafc;font-size:.95rem;}"
    ".btn{display:inline-block;padding:10px 16px;border-radius:8px;border:none;"
    "background:#0284c7;color:#fff;font-weight:600;font-size:.95rem;cursor:pointer;text-decoration:none;}"
    ".btn:hover{background:#0369a1;}"
    ".btn-sec{background:#334155;color:#e2e8f0;}"
    ".btn-danger{background:#b91c1c;}"
    ".actions{display:flex;gap:10px;flex-wrap:wrap;margin-top:16px;}"
    ".msg{padding:10px 12px;border-radius:8px;margin-bottom:12px;font-size:.9rem;}"
    ".err{background:#450a0a;border:1px solid #dc2626;color:#fecaca;}"
    ".ok{background:#052e16;border:1px solid #16a34a;color:#bbf7d0;}"
    ".hint{font-size:.8rem;color:#94a3b8;margin-top:4px;}"
    ".nav{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px;}";

static void scheduleReboot(uint32_t delayMs) {
  g_pendingReboot = true;
  g_rebootAtMs = millis() + delayMs;
}

static void sendSettingsPage(const String &errorMsg) {
  String page;
  page.reserve(3000);
  page += F("<!doctype html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Fox ESS Monitor Settings</title><style>");
  page += FPSTR(kCss);
  page += F("</style></head><body><div class='wrap'>");

  page += F("<div class='nav'><div><h1>Fox ESS Monitor</h1>"
            "<p class='sub'>Local Modbus TCP settings (read-only)</p></div>");
  if (!g_apMode) {
    page += F("<a class='btn btn-sec' href='/'>Dashboard</a>");
  }
  page += F("</div>");

  if (g_apMode) {
    page += F("<div class='msg ok'>Setup hotspot active (192.168.4.1). "
              "Enter your 2.4 GHz Wi-Fi and inverter local IP, then save.</div>");
  }
  if (errorMsg.length() > 0) {
    page += F("<div class='msg err'>");
    page += htmlEscape(errorMsg.c_str());
    page += F("</div>");
  }

  const bool hasPassword = (g_cfg != nullptr && g_cfg->wifiPassword[0] != '\0');

  page += F("<div class='card'><form method='POST' action='/settings'>");

  page += F("<label for='ssid'>Wi-Fi SSID (2.4 GHz)</label>"
            "<input id='ssid' name='ssid' maxlength='63' required value='");
  page += htmlEscape(g_cfg ? g_cfg->wifiSsid : "");
  page += F("'>");

  page += F("<label for='pass'>Wi-Fi Password</label>"
            "<input id='pass' name='pass' type='password' maxlength='63' autocomplete='off' placeholder='");
  page += hasPassword ? F("Saved (leave blank to keep)") : F("Enter Wi-Fi password");
  page += F("'>");

  page += F("<label for='ip'>Inverter Local IP (IPv4)</label>"
            "<input id='ip' name='ip' maxlength='39' required placeholder='192.168.1.100' value='");
  page += htmlEscape(g_cfg ? g_cfg->inverterIp : "");
  page += F("'><div class='hint'>Assign a DHCP reservation to the Fox ESS WL logger on your router.</div>");

  page += F("<label for='port'>Modbus TCP Port</label>"
            "<input id='port' name='port' type='number' min='1' max='65535' required value='");
  page += String(g_cfg ? g_cfg->inverterPort : kDefaultInverterPort);
  page += F("'>");

  page += F("<label for='unit'>Modbus Unit ID</label>"
            "<input id='unit' name='unit' type='number' min='1' max='247' required value='");
  page += String(g_cfg ? g_cfg->modbusUnitId : kDefaultModbusUnitId);
  page += F("'><div class='hint'>Fox ESS default is 247.</div>");

  page += F("<label for='poll'>Poll Interval (ms)</label>"
            "<input id='poll' name='poll' type='number' min='1000' max='60000' step='500' required value='");
  page += String(g_cfg ? g_cfg->pollIntervalMs : kDefaultPollIntervalMs);
  page += F("'><div class='hint'>5000 ms default. Increase to 10000 if reads fail.</div>");

  page += F("<div class='actions'><button class='btn' type='submit'>Save &amp; Reboot</button></div>"
            "</form></div>");

  page += F("<div class='card'><h2 style='font-size:1.05rem;margin:0 0 8px'>Firmware Update</h2>"
            "<div class='hint' style='margin-bottom:10px'>Version: <strong>v" FW_VERSION "</strong> (" FW_BOARD ")"
            " &bull; Built " __DATE__ " " __TIME__
            "<br>Repo: <code>" GITHUB_REPO "</code></div>"
            "<div id='ghStatus' class='hint' style='margin:8px 0'></div>"
            "<div class='actions' style='margin-top:8px;margin-bottom:14px'>"
            "<button id='ghCheckBtn' class='btn' type='button'>Check GitHub Releases</button>"
            "<button id='ghInstallBtn' class='btn' type='button' style='display:none;background:#16a34a'>Install Update</button>"
            "</div>"
            "<hr style='border:none;border-top:1px solid #334155;margin:14px 0'>"
            "<div class='hint' style='margin-bottom:8px'>Or upload a local <code>firmware.bin</code> manually:</div>"
            "<form id='otaForm' method='POST' action='/ota' enctype='multipart/form-data'>"
            "<input id='otaFile' type='file' name='firmware' accept='.bin' required>"
            "<div id='otaStatus' class='hint' style='margin-top:8px'></div>"
            "<div class='actions'><button id='otaBtn' class='btn btn-sec' type='submit'>Upload Local .bin</button></div>"
            "</form></div>"
            "<script>"
            "(function(){"
            "const chk=document.getElementById('ghCheckBtn');"
            "const ins=document.getElementById('ghInstallBtn');"
            "const gst=document.getElementById('ghStatus');"
            "chk.addEventListener('click',async function(){"
            "chk.disabled=true;ins.style.display='none';gst.textContent='Checking GitHub Releases...';"
            "try{const r=await fetch('/api/ota/check');const d=await r.json();"
            "gst.textContent=d.message||'Check failed';"
            "if(d.updateAvailable){ins.style.display='inline-block';ins.textContent='Install v'+d.latestVersion;}"
            "}catch(e){gst.textContent='Check failed: '+e;}"
            "chk.disabled=false;});"
            "ins.addEventListener('click',async function(){"
            "if(!confirm('Download and install update from GitHub?'))return;"
            "ins.disabled=true;chk.disabled=true;gst.textContent='Downloading & flashing from GitHub (may take ~30s)...';"
            "try{const r=await fetch('/ota/github',{method:'POST'});const t=await r.text();"
            "if(r.ok){gst.textContent='Update installed! Rebooting... reload in 12s.';setTimeout(function(){location.href='/';},12000);}"
            "else{gst.textContent='Update failed: '+t;ins.disabled=false;chk.disabled=false;}"
            "}catch(e){gst.textContent='Update request failed: '+e;ins.disabled=false;chk.disabled=false;}});"
            "})();"
            "document.getElementById('otaForm').addEventListener('submit',function(ev){"
            "ev.preventDefault();"
            "const f=document.getElementById('otaFile').files[0];if(!f)return;"
            "const btn=document.getElementById('otaBtn');const st=document.getElementById('otaStatus');"
            "btn.disabled=true;st.textContent='Uploading 0%...';"
            "const fd=new FormData();fd.append('firmware',f);"
            "const x=new XMLHttpRequest();x.open('POST','/ota',true);"
            "x.upload.onprogress=function(e){if(e.lengthComputable){"
            "st.textContent='Uploading '+Math.round(e.loaded*100/e.total)+'%...';}};"
            "x.onload=function(){if(x.status===200){st.textContent='Update complete! Rebooting... reload in 10s.';"
            "setTimeout(function(){location.href='/';},10000);}"
            "else{st.textContent='Update failed: '+x.responseText;btn.disabled=false;}};"
            "x.onerror=function(){st.textContent='Upload error (connection lost).';btn.disabled=false;};"
            "x.send(fd);});</script>");

  page += F("<div class='card'><form method='POST' action='/reset' "
            "onsubmit=\"return confirm('Clear saved settings and reboot?');\">"
            "<div class='hint' style='margin-bottom:10px'>Factory reset erases saved Wi-Fi and inverter settings from flash.</div>"
            "<button class='btn btn-danger' type='submit'>Reset Saved Settings</button>"
            "</form></div>");

  page += F("</div></body></html>");
  g_server.send(200, "text/html", page);
}

static void handleRoot() {
  if (g_apMode) {
    sendSettingsPage("");
    return;
  }

  String page;
  page.reserve(2800);
  page += F("<!doctype html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Fox ESS H1-G2 Monitor</title><style>");
  page += FPSTR(kCss);
  page += F("</style></head><body><div class='wrap'>"
            "<div class='nav'><div><h1>Fox ESS H1-G2 Monitor</h1>"
            "<p class='sub'>Local Modbus TCP &bull; read-only</p></div>"
            "<a class='btn btn-sec' href='/settings'>Settings</a></div>"
            "<div class='card'><div class='grid'>"
            "<div class='metric'><div class='v' id='v'>--</div><div class='l'>PV1 Voltage</div></div>"
            "<div class='metric'><div class='v' id='a'>--</div><div class='l'>PV1 Current</div></div>"
            "<div class='metric'><div class='v' id='w'>--</div><div class='l'>PV1 Power</div></div>"
            "</div></div>"
            "<div class='card'><div class='grid'>"
            "<div class='metric'><div class='v imp' id='imp'>--</div><div class='l'>Grid Import</div></div>"
            "<div class='metric'><div class='v exp' id='exp'>--</div><div class='l'>Grid Export</div></div>"
            "<div class='metric'><div class='v load' id='ld'>--</div><div class='l'>House Load</div></div>"
            "</div></div>"
            "<div class='card'>"
            "<div class='row'><span class='k'>Inverter State</span><span id='st'>Waiting...</span></div>"
            "<div class='row'><span class='k'>Raw Status</span><span id='raw'>--</span></div>"
            "<div class='row'><span class='k'>Faults</span><span id='flt'>--</span></div>"
            "<div class='row'><span class='k'>Inverter Target</span><span id='tgt'>--</span></div>"
            "<div class='row'><span class='k'>ESP32 IP</span><span id='esp'>--</span></div>"
            "<div class='row'><span class='k'>Last Update</span><span id='age'>--</span></div>"
            "</div>"
            "<div class='msg err' id='err' style='display:none'></div>"
            "<script>"
            "async function refresh(){"
            "try{const r=await fetch('/api/status');const d=await r.json();"
            "document.getElementById('tgt').textContent=d.target;"
            "document.getElementById('esp').textContent=d.espIp;"
            "document.getElementById('age').textContent=d.hasReading?(d.ageSec+'s ago'):'No reading yet';"
            "if(d.hasReading){"
            "document.getElementById('v').textContent=d.pv1Volts.toFixed(1)+' V';"
            "document.getElementById('a').textContent=d.pv1Amps.toFixed(2)+' A';"
            "document.getElementById('w').textContent=d.powerOk?(d.pv1Watts+' W'):'unread';"
            "document.getElementById('imp').textContent=d.gridOk?(d.gridImportWatts+' W'):'unread';"
            "document.getElementById('exp').textContent=d.gridOk?(d.gridExportWatts+' W'):'unread';"
            "document.getElementById('ld').textContent=d.gridOk?(d.loadWatts+' W'):'unread';"
            "document.getElementById('st').textContent=d.state;"
            "document.getElementById('raw').textContent=d.rawStatus;"
            "document.getElementById('flt').textContent=d.faults;}"
            "const e=document.getElementById('err');"
            "if(d.lastError){e.style.display='block';e.textContent=d.lastError;}"
            "else{e.style.display='none';}"
            "}catch(ex){}}"
            "refresh();setInterval(refresh,3000);"
            "</script></div></body></html>");
  g_server.send(200, "text/html", page);
}

static void handleApiStatus() {
  char buf[1024];
  char target[64];
  char rawStatus[48];

  snprintf(target, sizeof(target), "%s:%u (unit %u)",
           g_cfg ? g_cfg->inverterIp : "",
           g_cfg ? (unsigned)g_cfg->inverterPort : 502u,
           g_cfg ? (unsigned)g_cfg->modbusUnitId : 247u);

  if (g_snap != nullptr) {
    snprintf(rawStatus, sizeof(rawStatus), "status1=0x%04X status3=0x%04X",
             g_snap->status1, g_snap->status3);
  } else {
    snprintf(rawStatus, sizeof(rawStatus), "--");
  }

  const uint32_t ageSec = (g_snap && g_snap->hasReading)
                              ? ((millis() - g_snap->lastUpdateMs) / 1000u)
                              : 0u;
  const String espIp = WiFi.localIP().toString();

  snprintf(buf, sizeof(buf),
           "{\"hasReading\":%s,\"lastPollOk\":%s,\"powerOk\":%s,\"gridOk\":%s,"
           "\"pv1Volts\":%.1f,\"pv1Amps\":%.2f,\"pv1Watts\":%d,"
           "\"gridNetWatts\":%d,\"gridImportWatts\":%d,\"gridExportWatts\":%d,\"loadWatts\":%d,"
           "\"state\":\"%s\",\"rawStatus\":\"%s\",\"faults\":\"%s\","
           "\"lastError\":\"%s\",\"target\":\"%s\",\"espIp\":\"%s\",\"ageSec\":%lu}",
           (g_snap && g_snap->hasReading) ? "true" : "false",
           (g_snap && g_snap->lastPollOk) ? "true" : "false",
           (g_snap && g_snap->powerOk) ? "true" : "false",
           (g_snap && g_snap->gridOk) ? "true" : "false",
           g_snap ? g_snap->pv1Volts : 0.0f,
           g_snap ? g_snap->pv1Amps : 0.0f,
           g_snap ? g_snap->pv1Watts : 0,
           g_snap ? g_snap->gridNetWatts : 0,
           g_snap ? g_snap->gridImportWatts : 0,
           g_snap ? g_snap->gridExportWatts : 0,
           g_snap ? g_snap->loadWatts : 0,
           jsonEscape(g_snap ? g_snap->state : "Waiting").c_str(),
           jsonEscape(rawStatus).c_str(),
           jsonEscape(g_snap ? g_snap->faults : "none").c_str(),
           jsonEscape(g_snap ? g_snap->lastError : "").c_str(),
           jsonEscape(target).c_str(),
           jsonEscape(espIp.c_str()).c_str(),
           static_cast<unsigned long>(ageSec));

  g_server.send(200, "application/json", buf);
}

static void handleSettingsGet() {
  sendSettingsPage("");
}

static void handleSettingsPost() {
  if (g_cfg == nullptr) {
    g_server.send(500, "text/plain", "Config unavailable");
    return;
  }

  String ssid = g_server.arg("ssid");
  String pass = g_server.arg("pass");
  String ip = g_server.arg("ip");
  String portStr = g_server.arg("port");
  String unitStr = g_server.arg("unit");
  String pollStr = g_server.arg("poll");

  ssid.trim();
  ip.trim();

  if (ssid.length() == 0 || ssid.length() >= sizeof(g_cfg->wifiSsid)) {
    sendSettingsPage("Wi-Fi SSID must be 1 to 63 characters.");
    return;
  }

  IPAddress parsedIp;
  if (!parsedIp.fromString(ip)) {
    sendSettingsPage("Inverter IP must be a valid IPv4 address (for example 192.168.1.100).");
    return;
  }

  long port = portStr.toInt();
  if (port < 1 || port > 65535) {
    sendSettingsPage("Modbus TCP port must be between 1 and 65535.");
    return;
  }

  long unit = unitStr.toInt();
  if (unit < 1 || unit > 247) {
    sendSettingsPage("Modbus unit ID must be between 1 and 247.");
    return;
  }

  long poll = pollStr.toInt();
  if (poll < static_cast<long>(kMinPollIntervalMs) ||
      poll > static_cast<long>(kMaxPollIntervalMs)) {
    sendSettingsPage("Poll interval must be between 1000 and 60000 ms.");
    return;
  }

  const bool ssidChanged = (strcmp(ssid.c_str(), g_cfg->wifiSsid) != 0);
  AppConfig updated = *g_cfg;
  strncpy(updated.wifiSsid, ssid.c_str(), sizeof(updated.wifiSsid) - 1);
  updated.wifiSsid[sizeof(updated.wifiSsid) - 1] = '\0';

  if (pass.length() > 0) {
    strncpy(updated.wifiPassword, pass.c_str(), sizeof(updated.wifiPassword) - 1);
    updated.wifiPassword[sizeof(updated.wifiPassword) - 1] = '\0';
  } else if (ssidChanged) {
    updated.wifiPassword[0] = '\0';
  }

  strncpy(updated.inverterIp, ip.c_str(), sizeof(updated.inverterIp) - 1);
  updated.inverterIp[sizeof(updated.inverterIp) - 1] = '\0';

  updated.inverterPort = static_cast<uint16_t>(port);
  updated.modbusUnitId = static_cast<uint8_t>(unit);
  updated.pollIntervalMs = static_cast<uint32_t>(poll);

  if (!saveConfig(updated)) {
    sendSettingsPage("Failed to save settings to flash.");
    return;
  }

  *g_cfg = updated;

  String resp;
  resp += F("<!doctype html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Saved</title><style>");
  resp += FPSTR(kCss);
  resp += F("</style></head><body><div class='wrap'><div class='card'>"
            "<h1>Settings saved</h1>"
            "<p class='sub'>Rebooting ESP32 and connecting to <strong>");
  resp += htmlEscape(updated.wifiSsid);
  resp += F("</strong>...</p>"
            "<p class='hint'>Once connected to your home Wi-Fi, open "
            "<code>http://fox-monitor.local</code> or check your router / serial monitor for the ESP32 IP.</p>"
            "</div></div></body></html>");

  g_server.send(200, "text/html", resp);
  scheduleReboot(1500);
}

static void handleResetPost() {
  clearConfig();
  String resp;
  resp += F("<!doctype html><html><head><meta charset='utf-8'>"
            "<meta name='viewport' content='width=device-width,initial-scale=1'>"
            "<title>Reset</title><style>");
  resp += FPSTR(kCss);
  resp += F("</style></head><body><div class='wrap'><div class='card'>"
            "<h1>Settings cleared</h1>"
            "<p class='sub'>Rebooting into setup mode...</p>"
            "</div></div></body></html>");
  g_server.send(200, "text/html", resp);
  scheduleReboot(1500);
}

static void handleOtaUpload() {
  HTTPUpload &upload = g_server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    g_otaError = false;
    g_otaErrorMsg[0] = '\0';
    Serial.printf("Web OTA start: %s\n", upload.filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      g_otaError = true;
      snprintf(g_otaErrorMsg, sizeof(g_otaErrorMsg), "%s", Update.errorString());
      Serial.printf("Web OTA begin failed: %s\n", g_otaErrorMsg);
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (!g_otaError) {
      if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
        g_otaError = true;
        snprintf(g_otaErrorMsg, sizeof(g_otaErrorMsg), "%s", Update.errorString());
        Serial.printf("Web OTA write failed: %s\n", g_otaErrorMsg);
      }
    }
  } else if (upload.status == UPLOAD_FILE_END) {
    if (!g_otaError) {
      if (Update.end(true)) {
        Serial.printf("Web OTA success: %u bytes\n", upload.totalSize);
      } else {
        g_otaError = true;
        snprintf(g_otaErrorMsg, sizeof(g_otaErrorMsg), "%s", Update.errorString());
        Serial.printf("Web OTA end failed: %s\n", g_otaErrorMsg);
      }
    }
  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    g_otaError = true;
    snprintf(g_otaErrorMsg, sizeof(g_otaErrorMsg), "Upload aborted");
    Serial.println("Web OTA aborted");
  }
}

static void handleOtaDone() {
  if (g_otaError || Update.hasError()) {
    const char *msg = g_otaErrorMsg[0] ? g_otaErrorMsg : Update.errorString();
    g_server.send(500, "text/plain", msg);
    return;
  }
  g_server.send(200, "text/plain", "OK");
  scheduleReboot(1500);
}

static void handleGithubOtaCheck() {
  GithubUpdateInfo info;
  checkGithubUpdate(info);

  char buf[512];
  snprintf(buf, sizeof(buf),
           "{\"checkOk\":%s,\"updateAvailable\":%s,"
           "\"currentVersion\":\"%s\",\"latestVersion\":\"%s\",\"message\":\"%s\"}",
           info.checkOk ? "true" : "false",
           info.updateAvailable ? "true" : "false",
           jsonEscape(info.currentVersion).c_str(),
           jsonEscape(info.latestVersion).c_str(),
           jsonEscape(info.message).c_str());
  g_server.send(200, "application/json", buf);
}

static void handleGithubOtaInstall() {
  GithubUpdateInfo info;
  if (!checkGithubUpdate(info)) {
    g_server.send(500, "text/plain", info.message[0] ? info.message : "Failed to fetch manifest");
    return;
  }
  if (!info.updateAvailable) {
    g_server.send(200, "text/plain", info.message);
    return;
  }

  char errMsg[128] = "";
  if (!installGithubUpdate(info.downloadUrl, errMsg, sizeof(errMsg))) {
    g_server.send(500, "text/plain", errMsg[0] ? errMsg : "GitHub OTA failed");
    return;
  }

  g_server.send(200, "text/plain", "OK");
  scheduleReboot(1500);
}

static void handleNotFound() {
  if (g_apMode) {
    g_server.sendHeader("Location", "http://192.168.4.1/settings", true);
    g_server.send(302, "text/plain", "");
    return;
  }
  g_server.send(404, "text/plain", "Not found");
}

static void registerRoutes() {
  if (g_routesRegistered) {
    return;
  }
  g_server.on("/", HTTP_GET, handleRoot);
  g_server.on("/settings", HTTP_GET, handleSettingsGet);
  g_server.on("/settings", HTTP_POST, handleSettingsPost);
  g_server.on("/reset", HTTP_POST, handleResetPost);
  g_server.on("/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
  g_server.on("/api/ota/check", HTTP_GET, handleGithubOtaCheck);
  g_server.on("/ota/github", HTTP_POST, handleGithubOtaInstall);
  g_server.on("/api/status", HTTP_GET, handleApiStatus);
  g_server.onNotFound(handleNotFound);
  g_routesRegistered = true;
}

void webPortalBeginSta(AppConfig *cfg, const MonitorSnapshot *snapshot) {
  g_cfg = cfg;
  g_snap = snapshot;
  g_apMode = false;

  registerRoutes();
  g_server.begin();

  if (MDNS.begin(kMdnsHost)) {
    MDNS.addService("http", "tcp", 80);
    Serial.printf("Web UI ready: http://%s.local  (or http://%s)\n",
                  kMdnsHost, WiFi.localIP().toString().c_str());
  } else {
    Serial.printf("Web UI ready: http://%s\n", WiFi.localIP().toString().c_str());
  }

  if (!g_otaStarted) {
    ArduinoOTA.setHostname(kMdnsHost);
    ArduinoOTA.onStart([]() { Serial.println("ArduinoOTA update starting..."); });
    ArduinoOTA.onEnd([]() { Serial.println("\nArduinoOTA update complete."); });
    ArduinoOTA.onError([](ota_error_t error) {
      Serial.printf("ArduinoOTA error [%u]\n", static_cast<unsigned>(error));
    });
    ArduinoOTA.begin();
    g_otaStarted = true;
    Serial.printf("OTA ready: http://%s/settings or pio upload --upload-port %s\n",
                  WiFi.localIP().toString().c_str(), WiFi.localIP().toString().c_str());
  }
}

void webPortalBeginAp(AppConfig *cfg, const MonitorSnapshot *snapshot, const char *apSsid) {
  g_cfg = cfg;
  g_snap = snapshot;
  g_apMode = true;

  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);

  IPAddress apIp(192, 168, 4, 1);
  IPAddress netMask(255, 255, 255, 0);
  WiFi.softAPConfig(apIp, apIp, netMask);
  WiFi.softAP(apSsid);

  g_dns.start(kDnsPort, "*", apIp);
  registerRoutes();
  g_server.begin();

  Serial.println();
  Serial.printf("Setup hotspot started: Wi-Fi SSID '%s' (open)\n", apSsid);
  Serial.println("Connect with your phone or laptop and open http://192.168.4.1");
}

void webPortalLoop() {
  if (g_apMode) {
    g_dns.processNextRequest();
  } else if (g_otaStarted) {
    ArduinoOTA.handle();
  }
  g_server.handleClient();

  if (g_pendingReboot && static_cast<int32_t>(millis() - g_rebootAtMs) >= 0) {
    Serial.println("Rebooting...");
    Serial.flush();
    delay(100);
    ESP.restart();
  }
}

bool webPortalIsApMode() {
  return g_apMode;
}
