#pragma once

// Copy this file to include/config.h and fill in your values.
// include/config.h is gitignored so Wi-Fi details are not committed.

// Home Wi-Fi the ESP32 should join. Must be the same LAN as the inverter.
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"

// IPv4 address of the inverter's built-in Wi-Fi logger (H1-*-E-G2-WL).
// Give the logger a DHCP reservation on your router so this does not change.
#define INVERTER_IP     "192.168.1.100"

// Modbus TCP port. Fox ESS WL loggers are reported to listen on 502.
#define INVERTER_PORT   502

// Modbus unit / slave ID. Fox default is 247 (check Settings -> Communication
// -> RS485 -> Device ID on the inverter screen if reads fail).
#define MODBUS_UNIT_ID  247

// How often to poll, in milliseconds. 5000 ms is what this sketch uses.
// The Home Assistant foxess_modbus integration defaults to 10 seconds and
// warns that some adapters misbehave if polled too fast. If reads start
// failing, increase this (try 10000).
#define POLL_INTERVAL_MS 5000
