# Fox ESS H1-5.0-E-G2 live data monitor (ESP32, read-only)

A small PlatformIO sketch that joins your home Wi-Fi and reads live values from a Fox ESS H1-5.0-E-G2 (including the **-WL** Wi-Fi logger model) over **Modbus TCP**, then prints them to the serial monitor every 5 seconds and serves a lightweight local web dashboard + settings page.

It is **read-only**. It never writes to the inverter, and it has no relay or output-control code.

Example line:

```
PV1: 162.3 V  0.42 A  68 W | State: On Grid (status1=0x0004 status3=0x0000) | Fault: none
```

The default board target is an **ESP32-S3-WROOM** (DevKitC-1). A classic ESP32 DevKit environment is also included.

The project uses [eModbus](https://github.com/eModbus/eModbus) 1.7.6 (tag `v1.7.6.stable`), vendored under `lib/eModbus`, for Modbus TCP now, with the RTU client sources still in the tree if they are needed later. The async TCP files are left out of the build so the sketch does not need the AsyncTCP or Ethernet libraries.

The PlatformIO platform is pinned to `espressif32@6.13.0` (Arduino-ESP32 2.0.17). Platform 9 / Arduino 4 failed to compile here because PlatformIO did not put the new `Network.h` header on the Wi-Fi library's include path.


## Hardware and wiring

For the Modbus TCP path you only need:

- An ESP32-S3-WROOM board (or a classic ESP32 DevKit)
- USB power
- The ESP32 on the **same Wi-Fi / LAN** as the inverter's built-in WL logger

**No RS485 adapter is needed** for this TCP path. RS485 remains a fallback if port 502 is closed on the logger.

Give the inverter logger a **DHCP reservation** on your router so its IP address does not change.

Before relying on this sketch, check that the logger is actually listening:

```bash
nc -zv <inverter-ip> 502
```

A successful connect means Modbus TCP is reachable. A timeout or "connection refused" means this sketch cannot work until that port is open; an RS485-to-TCP adapter on the inverter's EMS 485 pins would then be the alternative (not covered by this sketch).

### Caveats for the TCP path

- The Home Assistant integration ([nathanmarlor/foxess_modbus](https://github.com/nathanmarlor/foxess_modbus)) lists the H1 G2 register map under the **AUX** connection type, using **holding registers** (function 0x03). If you pick a "LAN" connection it falls back to that same AUX / holding map.
- The integration wiki has a separate **H1-WL** column, and community reports say Smart and WL inverters have a Modbus TCP server built in. That is **community / wiki evidence**, not a Fox document. Check port 502 on your own logger.
- In low light the inverter can restart-loop and the logger may drop off the network for a few seconds. Treat brief read failures around dawn and dusk as expected unless they persist in good sun.
- This integration's default poll interval is **10 seconds**, with a default maximum of 20 registers per read. This sketch polls every **5 seconds**. If reads start failing, raise `POLL_INTERVAL_MS` in `include/config.h` to 10000.

## Register map

Addresses below are for the **H1 G2** family (`Inv.H1_G2_SET` / `H1_G2_144`), **not** the older H1 G1 LAN map (31000 / 31001 / 31002 / 31027 / 31031). Those G1 addresses will not give the right values on a G2.

All of these are **holding registers**, function code **0x03**. The TCP path for H1 G2 uses holding registers, not input registers.

Source: [nathanmarlor/foxess_modbus](https://github.com/nathanmarlor/foxess_modbus) at commit [`94252f0610028f323cd86c1c6051b6aeaf8e866d`](https://github.com/nathanmarlor/foxess_modbus/commit/94252f0610028f323cd86c1c6051b6aeaf8e866d) (6 November 2026, UTC). Confirmed against the `H1_G2-AUX-latest` test snapshot in that commit.

| Item | Address | Type | Signed? | Scale | Notes |
| --- | --- | --- | --- | --- | --- |
| PV1 voltage | 39070 | Holding (FC 03) | signed int16 | 0.1 V | Can go slightly negative with no panels attached. |
| PV1 current | 39071 | Holding (FC 03) | signed int16 | **0.01 A** | Different scale from H1 G1 (which uses 0.1 A). Sketch clamps negative values to 0. |
| PV1 power | 39280 | Holding (FC 03) | signed int16 | 0.001 kW (= 1 W) | G2 only writes the lower 16-bit word of a 32-bit pair, so this sketch reads a single register. Negative values may be represented incorrectly in the raw register. Sketch clamps negatives to 0 W. |
| Grid CT (import / export) | 31014 | Holding (FC 03) | signed int16 | 0.001 kW (= 1 W) | Positive = grid export (feed-in); negative = grid import (consumption). |
| House load power | 31016 | Holding (FC 03) | signed int16 | 0.001 kW (= 1 W) | Total house load power. Read together with 31014 in one 3-register block. |
| Inverter state | 39063 and 39065 | Holding (FC 03) | unsigned | bitfield | Not a single enumerated "code 3". See decode below. |
| Fault codes | 39067, 39068, 39069 | Holding (FC 03) | unsigned | bitfields | Mapped for manager firmware **newer than 1.44** (`H1_G2_144`). |

### State decode (G2)

From `ModbusG2InverterStateSensor` in the same commit:

- 39063 bit 0 = Standby, bit 2 = Operation / On Grid, bit 6 = Fault
- 39065 bit 0 = Off Grid (1) / On Grid (0)
- Priority: Fault, then Off Grid, then On Grid, then Standby

The serial line prints the decoded name plus the two raw words, for example `State: On Grid (status1=0x0004 status3=0x0000)`.

### Fault decode

Names come from `H3_PRO_KH_133_FAULTS`, which the integration also uses for `Inv.H1_G2_144`. "BMS Lost Fault" is annotated in that source as "KH_133 only", so it may or may not apply on an H1 G2. Unmapped bits are printed as `unknown bit N in word M`.

If the inverter's manager firmware is **1.44 or older**, this fault map is **unconfirmed** (the integration uses `H1_G2_PRE144` and does not attach this three-register fault entity). A H1-5.0-E-G2 with manager 1.47 is on the 1.44+ map.

### Source permalinks

- PV1 voltage / current / power: [`entity_descriptions.py` L196–L238](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/entity_descriptions.py#L196-L238)
- House load power (`31016`) and Grid CT / import / export (`31014`): [`entity_descriptions.py` L548–L565](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/entity_descriptions.py#L548-L565) and [`L748–L800`](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/entity_descriptions.py#L748-L800)
- Scales: `_pv_voltage` 0.1, `_pv_current` 0.01 for G2, `_pv_power` 0.001 kW, default `signed=True` in [`modbus_sensor.py` L42](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/modbus_sensor.py#L42)
- Fault addresses: [`entity_descriptions.py` L1714–L1721](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/entity_descriptions.py#L1714-L1721)
- Fault names: [`modbus_fault_sensor.py` L169–L228](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/modbus_fault_sensor.py#L169-L228)
- State addresses: [`entity_descriptions.py` L1764–L1767](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/entity_descriptions.py#L1764-L1767)
- State decode: [`modbus_inverter_state_sensor.py` L161–L199](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/entities/modbus_inverter_state_sensor.py#L161-L199)
- H1 G2 uses AUX + **holding** registers; LAN falls back to AUX: [`inverter_profiles.py` L266–L276 and L548–L550](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/inverter_profiles.py#L266-L276)
- Default Modbus unit ID 247: [`adapter_flow_segment.py` `_DEFAULT_SLAVE = 247`](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/flow/adapter_flow_segment.py#L31)
- Default poll 10 s, max 20 registers: [`inverter_adapters.py` L26–L27](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/custom_components/foxess_modbus/inverter_adapters.py#L26-L27)
- Snapshot check: [`tests/__snapshots__/test_entity_descriptions/test_entities[H1_G2-AUX-latest].json`](https://github.com/nathanmarlor/foxess_modbus/blob/94252f0610028f323cd86c1c6051b6aeaf8e866d/tests/__snapshots__/test_entity_descriptions/test_entities%5BH1_G2-AUX-latest%5D.json)

These addresses come from **community open-source**, not from Fox ESS documentation. Treat them as well-tested in Home Assistant, but not official.

## Step-by-step installation and setup

### 1. Check that the inverter is reachable on your LAN

1. Find the IP address of your Fox ESS WL logger from your router's DHCP client list, and assign it a **DHCP reservation** (static lease) so the IP does not change.
2. From a computer on the same Wi-Fi / LAN, verify that Modbus TCP port `502` is open:

   ```bash
   nc -zv <inverter-ip> 502
   ```

   You should see `succeeded!` (or `open`). If it times out or says `Connection refused`, the logger is not exposing Modbus TCP on port 502 yet.

### 2. Install PlatformIO

Choose either the **CLI** or the **VS Code / Cursor extension**:

- **Option A — PlatformIO CLI (recommended for terminal use)**

  On macOS with Homebrew:
  ```bash
  brew install platformio
  ```

  Or with Python / `pipx` (macOS / Linux / Windows):
  ```bash
  pipx install platformio
  # or: pip install --user platformio
  ```

  Verify the installation:
  ```bash
  pio --version
  ```

- **Option B — VS Code / Cursor extension**
  1. Open the Extensions view (`Cmd+Shift+X` / `Ctrl+Shift+X`).
  2. Search for **PlatformIO IDE** and install it.
  3. Restart the editor if prompted and wait for PlatformIO Core to finish initializing.

### 3. Configure Wi-Fi and inverter settings

You can configure Wi-Fi and the inverter's local IP **in your browser** (no re-flashing needed) or optionally pre-fill defaults in `include/config.h`:

- **Option A — Browser setup (recommended, saved in ESP32 flash):**
  1. Flash the firmware as-is (skip editing `include/config.h`, or leave the placeholders).
  2. On first boot (or whenever Wi-Fi cannot connect), the ESP32 starts an open setup hotspot named **`FoxMonitor-Setup`**.
  3. Connect to **`FoxMonitor-Setup`** from your phone or laptop. A setup page opens automatically (or go to `http://192.168.4.1`).
  4. Enter your 2.4 GHz **Wi-Fi SSID**, **Wi-Fi password**, **Inverter Local IP**, **Modbus TCP port** (`502`), **Unit ID** (`247`), and **Poll Interval** (`5000` ms), then click **Save & Reboot**.
  5. Once connected to your home Wi-Fi, open **`http://fox-monitor.local`** (or the ESP32's IP printed in the serial monitor) to view live PV1 readings or open **`/settings`** to change settings anytime.
  6. To reset saved settings without USB, hold the board's **BOOT** button (`GPIO 0`) for **5 seconds** — the ESP32 clears flash settings and reboots into `FoxMonitor-Setup`.

- **Option B — Compile-time defaults (`include/config.h`):**
  1. Copy the example configuration file (skip if `include/config.h` already exists):

     ```bash
     cp include/config.example.h include/config.h
     ```

  2. Open `include/config.h` and update `WIFI_SSID`, `WIFI_PASSWORD`, and `INVERTER_IP`. Leave `INVERTER_PORT` at `502` and `MODBUS_UNIT_ID` at `247` unless you changed the inverter's RS485 device ID (`Settings → Communication → RS485 → Device ID` on the inverter screen).
  3. `include/config.h` is gitignored so your Wi-Fi password is not committed. Once you save settings through the web UI, the values stored in ESP32 flash (NVS) take precedence over `include/config.h`.

### 4. Connect the ESP32 over USB

1. Use a **data-capable USB cable** (charge-only cables will not show a serial port).
2. On an **ESP32-S3 DevKitC-1** with two USB ports (`USB` and `UART` / `COM`), plug into the **native `USB`** port — this project builds with `-DARDUINO_USB_CDC_ON_BOOT=1` so `Serial` outputs over native USB.
3. Verify that your computer sees the board:

   ```bash
   pio device list
   ```

   *(On macOS you should see a `/dev/cu.usbmodem*` device for ESP32-S3 native USB, or `/dev/cu.usbserial*` / `/dev/cu.SLAB_USBtoUART` for a classic ESP32 DevKit.)*

### 5. Build, flash, and monitor

Select the environment that matches your board:

| Environment | Board | When to use |
| --- | --- | --- |
| `esp32-s3-devkitc-1` (**default**) | ESP32-S3-WROOM, DevKitC-1 | Default target. Uses `-DARDUINO_USB_CDC_ON_BOOT=1` for native USB serial. |
| `esp32dev` | Classic ESP32 DevKit (WROOM-32 and similar) | Use if you are flashing a non-S3 ESP32. |

> **Note:** The first build downloads the pinned `espressif32@6.13.0` platform and toolchain, which may take a couple of minutes.

#### Using the CLI

```bash
# 1. Build only (optional check before flashing)
pio run

# 2. Flash the default board (ESP32-S3)
pio run -t upload

# 3. Open the serial monitor at 115200 baud (Ctrl+C to exit)
pio device monitor
```

For a **classic ESP32 DevKit**, pass `-e esp32dev`:

```bash
pio run -e esp32dev -t upload
pio device monitor -e esp32dev
```

To build both environments at once:

```bash
pio run -e esp32-s3-devkitc-1 -e esp32dev
```

#### Using the VS Code / Cursor PlatformIO extension

1. Open this repository folder in VS Code / Cursor.
2. In the bottom status bar (or PlatformIO sidebar), select environment `esp32-s3-devkitc-1` (or `esp32dev`).
3. Click **Upload** (`→` icon) to compile and flash the board.
4. Click **Monitor** (plug icon) to open the serial monitor at `115200` baud.

### 6. Wireless firmware updates (OTA)

Once the ESP32 is on your Wi-Fi, you no longer need a USB cable to update the firmware. Saved Wi-Fi and inverter settings in NVS flash are preserved across OTA updates.

#### Option A — GitHub Releases OTA (one-click from `/settings`)

This repository includes [`.github/workflows/release.yml`](.github/workflows/release.yml), which automatically compiles firmware for both `esp32-s3-devkitc-1` and `esp32dev` and publishes `manifest.json` + `.bin` assets to GitHub Releases whenever you push a `v*` tag:

```bash
git add -A
git commit -m "Release v1.0.1"
git tag v1.0.1
git push origin main --tags
```

Once the GitHub Actions workflow finishes (~1–2 minutes):
1. Open `http://<esp32-ip>/settings` (or `http://fox-monitor.local/settings`).
2. Click **Check GitHub Releases**.
3. If a newer version is found, click **Install vX.Y.Z** — the ESP32 downloads the matching binary over HTTPS, flashes the inactive OTA slot, and reboots automatically.

#### Option B — Local `.bin` upload (no GitHub needed)

1. Build the new firmware binary:

   ```bash
   pio run
   ```

   This generates `.pio/build/esp32-s3-devkitc-1/firmware.bin`.

2. Upload over Wi-Fi using either:
   - **Browser:** Open `http://<esp32-ip>/settings`, choose `firmware.bin` under **Firmware Update**, and click **Upload Local .bin**.
   - **Terminal (`curl`):**
     ```bash
     curl -F "firmware=@.pio/build/esp32-s3-devkitc-1/firmware.bin" http://<esp32-ip>/ota
     ```

The ESP32 writes the new image to the inactive OTA slot, verifies it, and reboots automatically (~10 seconds).

### 7. Verify output and troubleshoot

Once flashed and connected to Wi-Fi, the serial monitor prints a reading every 5 seconds:

```text
PV1: 162.3 V  0.42 A  68 W | State: On Grid (status1=0x0004 status3=0x0000) | Fault: none
```

Common issues:

- **Upload fails on ESP32-S3:** Hold the **BOOT** button, tap **RESET** (`RST`), then release **BOOT** to put the chip into bootloader mode, and run `pio run -t upload` again.
- **No serial output on ESP32-S3:** Confirm you are plugged into the **native `USB`** port (not `UART`/`COM`) and monitoring the right device (`pio device list`). If output is still blank, add `-DARDUINO_USB_MODE=1` under `[env:esp32-s3-devkitc-1]` `build_flags` in `platformio.ini` and re-upload.
- **Wi-Fi will not connect:** ESP32 boards only support **2.4 GHz** Wi-Fi (not 5 GHz-only SSIDs).
- **Intermittent Modbus read failures:** Increase `POLL_INTERVAL_MS` in `include/config.h` from `5000` to `10000`. Brief drops around dawn/dusk are normal when the inverter restarts in low light.

## What this sketch does not do

- It does not write any Modbus register.
- It does not change inverter settings, work mode, or export limits.
- It does not control relays or GPIO outputs.
- It does not talk to Fox Cloud.

## Unconfirmed / still to check on the actual inverter

- Whether **this** logger has port 502 open (`nc -zv <inverter-ip> 502`).
- Whether a model string ending `-WL` needs stripping in other software (the G2 register map should still apply).
- Fault bit names shared with H3 PRO / KH 1.33, especially "BMS Lost Fault".
- 5-second polling is faster than the Home Assistant default of 10 seconds.
