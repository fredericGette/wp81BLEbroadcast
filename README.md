# wp81BLEbroadcast

A Windows Phone 8.1 console application that broadcasts the device's battery level over Bluetooth Low Energy (BLE) using the standard **Battery Service** (UUID `0x180F`). It works by bypassing the normal Windows Bluetooth stack and sending raw HCI commands directly to the BLE controller via a custom kernel driver.

---

## How It Works

The app intercepts the HCI layer through a custom kernel driver (`wp81controldevice`) and takes exclusive control of the BLE radio. It then manually constructs and sends the full sequence of HCI commands needed to set up a BLE advertisement:

1. **Reset** the BLE controller
2. **Set Advertising Parameters** — scannable undirected (`ADV_SCAN_IND`), 1000 ms interval, all three channels
3. **Set Advertising Data** — Flags + Battery Service UUID (`0x180F`) + Service Data with current battery level
4. **Set Scan Response Data** — device name `WP81Battery` + TX Power Level
5. **Set Advertise Enable** — start broadcasting
6. **Refresh** the advertising data every 60 seconds with the latest battery percentage
7. On exit (Ctrl+C): disable advertising and restore normal BT operation

A dedicated reader thread continuously listens for HCI events and signals command completion via a Win32 event object.

---

## Requirements

- **Device**: Lumia 520 Windows Phone 8.1
- **Driver**: `wp81controldevice` kernel driver must be present and startable via `sc start`
- **Tool**: [`wp81powertool`](https://github.com/fredericGette/wp81powertool) — used to power the BT radio on/off and query the battery percentage
- **Build**: Visual Studio with Windows Phone 8.1 SDK

---

## Usage

Run as administrator from a command prompt:

```
wp81BLEbroadcast.exe
```

Press **Ctrl+C** to stop broadcasting. The app will disable advertising and power down the BT radio cleanly.

### What nearby devices will see

| Field | Value |
|---|---|
| Advertisement type | `ADV_SCAN_IND` (scannable, non-connectable) |
| Service UUID | `0x180F` — Battery Service |
| Service Data | Battery level (0–100) |
| Local Name *(scan response)* | `WP81Battery` |
| TX Power | 0 dBm |
| Interval | 1000 ms |

---


### Key IOCTL codes (defined in `stdafx.h`)

| Constant | Code | Purpose |
|---|---|---|
| `IOCTL_CONTROL_WRITE_HCI` | `0x80002003` | Send a raw HCI command |
| `IOCTL_CONTROL_READ_HCI` | `0x80002007` | Read an HCI event |
| `IOCTL_CONTROL_CMD` | `0x8000200B` | Driver control (block/unblock Windows BT stack) |

---

## Deployment

- [Install a telnet server on the phone](https://github.com/fredericGette/wp81documentation/tree/main/telnetOverUsb#readme), in order to run the application.  
- Manually copy the executable from the root of this GitHub repository to the shared folder of the phone.
> [!NOTE]
> When you connect your phone with a USB cable, this folder is visible in the Explorer of your computer. And in the phone, this folder is mounted in `C:\Data\USERS\Public\Documents`

This program requires **the kernel drivers "wp81controldevice.sys" and "wp81hcifilter.sys"**  
See [wp81btmon](https://github.com/fredericGette/wp81btmon/tree/main?tab=readme-ov-file#installation-of-the-kernel-drivers-wp81controldevicesys-and-wp81hcifiltersys) for their installation.  


---

## Notes & Limitations

- The app takes **exclusive HCI control**, which means the normal Windows Bluetooth stack is blocked while it runs. BT is powered off on exit to restore a clean state.
- If the process crashes before clean exit, the BT stack may remain blocked until the `wp81controldevice` driver is stopped manually (`sc stop wp81controldevice`).
- Battery percentage is read by spawning `wp81powertool -q battery` and parsing its stdout.
- The advertising type is `ADV_SCAN_IND` (non-connectable). This device cannot be paired or connected to — it only broadcasts.

---
