## Software

The host-side Python client reads live values from AZSensorSuite over BLE and exports ToF and ambient logs to CSV.

> [!WARNING]
> This client was written quickly to test the firmware and is due for a rewrite. Please expect and report bugs.

## azss_client.py

### Setup

Use Python 3.10 or newer for the current [Bleak dependency](https://pypi.org/project/bleak/). Run these commands from the `software` directory.

```bash
python -m pip install -r requirements.txt
```

> [!NOTE]
> `connect` requires a Bluetooth MAC address. On macOS, Bleak returns a CoreBluetooth UUID, which the current client rejects. Use the client on a host where Bleak exposes MAC addresses.

### Usage
```bash
python azss_client.py
```

The client runs as an interactive shell. Type `help` for a list of commands 
or `exit` to quit.

### Commands

| Command | Requires Connection | Description |
|---|---|---|
| `scan` | No | Scan for nearby BLE devices |
| `connect` | No | Connect to a device by Bluetooth MAC address |
| `disconnect` | No | Disconnect from the current device |
| `read count` | Yes | Read the number of retained ToF events |
| `watch count` | Yes | Print the receipt time and retained count for each live crossing notification |
| `unwatch count` | Yes | Stop receiving live crossing notifications |
| `read temperature` (`read temp`) | Yes | Read temperature (returns °C, °F, and K) |
| `read humidity` | Yes | Read relative humidity |
| `read ambient` | Yes | Display the latest cached temperature and relative humidity |
| `sample ambient` | Yes | Request a fresh SHT30 reading and display temperature and relative humidity |
| `read time` | Yes | Read the current device timestamp in milliseconds |
| `write` | Yes | Send a raw hex command byte to the Command characteristic |
| `write time` | Yes | Sync device base timestamp to system time |
| `write time custom` | Yes | Write a custom base timestamp in milliseconds |
| `download` | Yes | Download the ToF and ambient logs |
| `demo` | No | Start the local presentation display in notification mode |
| `demo poll` | No | Start the display with the 2 Hz Count polling fallback |
| `demo reset` | No | Reset the presentation pass counter |
| `demo stop` | No | Close the display server |

Live crossing notifications require firmware with Count notifications and `CONFIG_APP_VL53_PAUSE_ON_BLE_CONNECTION=n`. The watch runs alongside other CLI commands and ends when the connection closes.

### Live demonstration

Run `demo` in the CLI, open the local URL it prints in a browser, and select **Full screen**. Connect to the sensor from the same CLI. The display follows the connection and retains its session count across reconnects. Each valid Count notification increments the display by one, including notifications carrying the same retained count. `watch count` can print those notifications in the terminal at the same time.

The display shows Active for 10 seconds after the latest received crossing, then returns to Idle. Further crossings extend that window. The display uses the schedule commands (`0x30`–`0x35`) issued from this CLI session and the sensor's UTC clock to infer scheduled sleep. If the board already has a saved schedule, issue the relevant commands from the CLI to tell the display what is configured.

Temperature and humidity show the latest cached readings. The demo reads them on connection and every three minutes. `sample ambient` refreshes the display immediately. To keep the cache updating during BLE connections, use `CONFIG_APP_SHT_PAUSE_ON_BLE_CONNECTION=n` and choose an appropriate `CONFIG_APP_SHT_READ_INTERVAL_MS` in the firmware build.

Use `demo poll` as a fallback if notifications are unavailable. It reads Count twice a second and adds positive changes to the pass total. The fallback re-establishes its baseline after a disconnect or download.

### Download Output

The client creates `csvs/` in the current working directory and overwrites the two output files on each download. Copy or rename any files you want to keep before downloading again. The firmware drains entries that are still in RAM during a download, so save the CSVs if you need those entries later.

**`stamps.csv`** — ToF event log

| Column | Description |
|---|---|
| `row` | Row index |
| `seq` | BLE packet sequence number |
| `delta_i32` | Time delta from previous event in seconds |
| `cumulative_i64` | Cumulative elapsed seconds since base timestamp |
| `real_i64` | Absolute Unix timestamp in seconds |

**`ambient.csv`** — Temperature and humidity log. The client estimates timestamps from the base timestamp using a fixed 15-minute interval. Pauses in sampling or a custom firmware sampling interval can make these timestamps differ from the actual sample times.

| Column | Description |
|---|---|
| `row` | Row index |
| `seq` | BLE packet sequence number |
| `temp_i8` | Temperature in °C |
| `humidity_u8` | Relative humidity as a percentage |
| `real_i64` | Estimated Unix timestamp in seconds |
