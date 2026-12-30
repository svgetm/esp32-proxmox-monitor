**English** · [Русский](README.ru.md)

<h1 align="center">ESP32 Proxmox Monitor</h1>

<p align="center">
  <a href="platformio.ini"><img src="https://img.shields.io/badge/ESP32--C6-8MB-21587d" alt="ESP32-C6"></a>
  <a href="dependencies.lock"><img src="https://img.shields.io/badge/ESP--IDF-5.5.3-b83232" alt="ESP-IDF"></a>
  <a href="src/idf_component.yml"><img src="https://img.shields.io/badge/LVGL-9.2.0-3463a3" alt="LVGL"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache_2.0-287751" alt="License"></a>
  <a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest"><img src="https://img.shields.io/github/v/release/svgetm/esp32-proxmox-monitor" alt="Latest release"></a>
  <a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest"><img src="https://img.shields.io/github/downloads/svgetm/esp32-proxmox-monitor/total" alt="Total release downloads"></a>
</p>

<p align="center">
  <a href="screenshots/cover.webp"><img src="screenshots/cover.webp" width="700" alt="ESP32 Proxmox Monitor on the Waveshare touchscreen"></a>
</p>

<p align="center">
  <strong><a href="https://github.com/svgetm/esp32-proxmox-monitor/releases/latest">Download the latest firmware</a></strong>
</p>

A touchscreen dashboard for one Proxmox VE node, built with ESP-IDF and PlatformIO for the Waveshare ESP32-C6-Touch-LCD-1.47.

I wanted a display on my own server like the one on the QNAP TVS-h874. My server runs Proxmox VE, so I built a small panel that shows the numbers I usually open the web console to check.

## Features

- Track CPU, memory, root filesystem usage, guests and network traffic over Wi-Fi.
- Configure the board without rebuilding the firmware. Settings persist in NVS across restarts.
- Turn off the display while the board keeps polling the API.

## Screenshots

<table>
  <tr>
    <td align="center" width="33%"><strong>GETLAB</strong><br><a href="screenshots/overview.webp"><img src="screenshots/overview.webp" width="100%" alt="Proxmox host and node name"></a></td>
    <td align="center" width="33%"><strong>SYSTEM</strong><br><a href="screenshots/system.webp"><img src="screenshots/system.webp" width="100%" alt="CPU and RAM usage charts"></a></td>
    <td align="center" width="33%"><strong>STORAGE</strong><br><a href="screenshots/storage.webp"><img src="screenshots/storage.webp" width="100%" alt="Root filesystem usage"></a></td>
  </tr>
  <tr>
    <td align="center" width="33%"><strong>GUESTS</strong><br><a href="screenshots/guests.webp"><img src="screenshots/guests.webp" width="100%" alt="Running and total virtual machines and containers"></a></td>
    <td align="center" width="33%"><strong>NETWORK</strong><br><a href="screenshots/network.webp"><img src="screenshots/network.webp" width="100%" alt="Receive and transmit rates with an hourly traffic graph"></a></td>
    <td align="center" width="33%"><strong>DEVICE</strong><br><a href="screenshots/device.webp"><img src="screenshots/device.webp" width="100%" alt="Board IP address, Wi-Fi signal and API response time"></a></td>
  </tr>
</table>

## Hardware

- Waveshare **ESP32-C6-Touch-LCD-1.47**, 8 MB flash, JD9853 LCD (320 × 172 landscape), AXS5106L touch controller.
- USB data cable, 2.4 GHz Wi-Fi with DHCP and access to the Proxmox HTTPS API (default TCP port `8006`).

## Install a release over USB

Download the merged image from [GitHub Releases](https://github.com/svgetm/esp32-proxmox-monitor/releases/latest) (`proxmox-monitor-v1.1.1.bin` for v1.1.1). Connect the board over USB and run these commands in PowerShell from the download directory. Python is required.

**Flashing the merged image overwrites settings.** It spans the NVS partition. Use `0x0` only for this full image. Have your network details and token ready.

```powershell
python -m pip install esptool==4.11.0
$port = Read-Host "USB port"
$image = Read-Host "Path to merged .bin"
python -m esptool --chip esp32c6 --port $port write_flash 0x0 "$image"
```

## First boot

> Use a trusted, isolated network. Setup uses plain HTTP, and the firmware skips server certificate verification. The on-screen keyboard logs Wi-Fi password characters over USB.

1. Choose a Wi-Fi setup method on **SETUP METHOD**.
   - **DEVICE** shows up to four networks. Swipe down to rescan. Tap a network, then tap a key repeatedly to cycle through its characters. Wait one second between letters on the same key. The bottom-left key switches layouts. Tap **OK**.
   - **ACCESS POINT** lets you type the SSID and password in a browser. Join `GETLAB-XXXX` using the password on the display. Stay connected despite the no-internet warning. Open `http://192.168.4.1`, enter the Wi-Fi details and select **Connect**. After restart, rejoin your usual network.
2. At **WIFI CONNECTED**, open the displayed HTTP address from the same LAN. Enter the host (e.g. `pve.example.com`), port and exact node name (e.g. `pve`). A port in a pasted URL overrides the port field. The monitor always requests the API over HTTPS.
3. Enter the token ID and secret described below. Select **Save and restart**. **SETUP COMPLETE** confirms that the settings were saved. The board checks API access after restarting.

## Proxmox VE API token

1. Under **Datacenter → Permissions → Users**, create a dedicated user such as `monitor@pve`.
2. Under **API Tokens**, add a token named `display` for that user. Keep **Privilege Separation** enabled. Save the secret when it appears. Enter `monitor@pve!display` as the ID and the secret in its own field.
3. Under **Permissions**, grant both the user and the token read access. For example, assign `PVEAuditor` on `/nodes/pve` and on each monitored guest at `/vms/<vmid>`. Substitute your node and guest IDs. Effective permissions are the intersection of both grants. Only visible guests count.

## Monitoring screens

| Screen | Data |
| --- | --- |
| GETLAB | Proxmox host and node name |
| SYSTEM | CPU and RAM charts, one-minute load average, memory usage |
| STORAGE | Used and total space on the node’s root filesystem |
| GUESTS | Running and total QEMU VMs and LXC containers |
| NETWORK | Latest RX/TX averages and up to 60 RRD samples from the past hour |
| DEVICE | Board IP, Wi-Fi signal in dBm and API polling time in ms |

The board waits five seconds between polling cycles. It requests network history on the first cycle and every sixth cycle thereafter. After a successful update, two consecutive failures show **STALE**. The third shows **OFFLINE**.

## Touch controls

- Swipe left for the next screen or right for the previous one.
- Swipe up or down to change brightness in steps of 10 percentage points (10–100%). Restarting restores 50%.
- Double-tap to turn off the screen and backlight. Tap once to wake.

## Reconfigure or reset

<p align="center">
  <a href="screenshots/configuration.webp"><img src="screenshots/configuration.webp" width="500" alt="Reset options for Proxmox settings or all device settings"></a>
</p>

Hold still on a monitoring screen for five seconds. Tap **CANCEL** to exit, or tap one of these buttons five times to restart with the selected settings cleared.

- **PROXMOX** keeps Wi-Fi and reopens the LAN setup page for a new server or token.
- **FACTORY** clears both profiles and returns to Wi-Fi setup. Neither reset revokes the token in Proxmox.

## Build with PlatformIO

Install PlatformIO Core and run the following in PowerShell from the project root. [platformio.ini](platformio.ini) pins Espressif 32 to 6.13.0. Keep [dependencies.lock](dependencies.lock), [sdkconfig.defaults](sdkconfig.defaults) and the [board configuration](sdkconfig.esp32-c6-devkitc-1) together.

```powershell
pio run
pio device list
$port = Read-Host "USB port"
pio run -t upload --upload-port $port
```

A normal PlatformIO upload leaves NVS intact with the current [partition layout](partitions.csv). There is one factory application slot and no OTA update. After setup, inspect the serial log with

```powershell
pio device monitor --port $port --baud 115200 --dtr 1 --rts 0
```

To build a full USB image on Windows, run the [release script](scripts/build-release.ps1). The example version names the file `dist/proxmox-monitor-v1.1.1.bin`. It does not set the firmware version.

```powershell
./scripts/build-release.ps1 -Version 1.1.1
```

The script cleans and rebuilds the project, checks the chip, 8 MB flash and starting offset, then merges the bootloader, partition table and application using `flasher_args.json`.

## Security and TLS

- **Server authentication is disabled.** [PROXMOX_TLS_VERIFY](src/config/app_defaults.h) is `0`. HTTPS encrypts traffic, but the client verifies neither the certificate chain nor the server name. An impersonated server can receive the token.
- A custom build with `PROXMOX_TLS_VERIFY=1` requires a public CA certificate in `PROXMOX_CA_PEM` and a matching host or `PROXMOX_CERT_NAME`. An empty CA blocks requests. The board waits for a valid clock via SNTP (`pool.ntp.org`). Never embed a private key. Review `CONFIG_ESP_TLS_INSECURE` and `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` in both configuration files. Both are enabled by default. Test rejection of an untrusted certificate and a wrong hostname before relying on verification.
- Setup forms have no authentication or HTTPS. The access point password is predictable. Limit network access during setup. The web server stops on restart after configuration.
- NVS is unencrypted. The keyboard displays up to 12 trailing password characters. Serial logs can reveal keystrokes, touch coordinates and network details. Protect physical access and never share raw logs.

## Troubleshooting

- **WIFI FAILED** during setup clears the profiles after about 30 seconds without an IP. Check the password and DHCP. Normal monitoring retries Wi-Fi without clearing settings.
- **Setup page unreachable** — use the address currently on screen, check client isolation and use HTTP.
- **HTTP 401** — check the full token ID, secret and expiry. **HTTP 403** or missing guests — check both sets of permissions and the node name.
- **N/A** or **NO HISTORY** — check the node’s hourly traffic graph in Proxmox and the `RRD HTTP` status and sample count in the log.

## License

© svgetm · GetLab. Original code is licensed under the [Apache License 2.0](LICENSE). Dependencies retain their own licenses. See [third-party notices](THIRD_PARTY_NOTICES).
