## Firmware

The current firmware on `main` has been tested with **PCB v1.20**. Firmware **v1.1** is upcoming. The latest tagged release is **v1.0.0**.

See the [build and flash guide](../README.md#example-quickstart-guide) and the [firmware upgrade instructions](../README.md#firmware-upgrade-process).

For a PCB with the Y1 crystal unpopulated, add [`lf-rc.conf`](lf-rc.conf) under **Extra Kconfig fragments** in nRF Connect for VS Code. The fragment adds the calibrated internal low-frequency RC oscillator configuration to `prj.conf`.

### Implementation Status

| Feature | Status |
|---|---|
| VL53L4CD ToF detection | Complete |
| SHT30 temperature / humidity | Complete |
| BLE service | Complete |
| NVM storage | Complete |
| Dynamic ToF interval and one log entry per qualifying crossing | Complete |
| LIS2DUX12 accelerometer (PCB v1.20) | Firmware support pending beyond v1.1 |
| SAADC VCC monitoring | Planned |

### BLE Service

The device exposes a custom BLE service with the following characteristics:

**Service UUID:** `229a0001-ad33-4a06-9bce-c34201743655`

| Characteristic | UUID | Properties | Encryption | Description |
|---|---|---|---|---|
| Count | `229a0002-ad33-4a06-9bce-c34201743655` | Notify, Read | None | Returns the number of retained ToF events and notifies subscribers after each recorded crossing |
| Temperature | `229a0003-ad33-4a06-9bce-c34201743655` | Notify, Read | None | Returns last good temperature |
| Humidity | `229a0004-ad33-4a06-9bce-c34201743655` | Notify, Read | None | Returns last good humidity |
| Bulk Download | `229a0005-ad33-4a06-9bce-c34201743655` | Notify | Level 2 for the start command | Streams ToF and ambient logs |
| Current Timestamp | `229a0006-ad33-4a06-9bce-c34201743655` | Read | None | Returns current timestamp |
| Base Timestamp | `229a0007-ad33-4a06-9bce-c34201743655` | Write, Read | Level 2 | Used to write base timestamp |
| Command | `229a0008-ad33-4a06-9bce-c34201743655` | Write, Read | Level 2 | Used to call one of many commands |

### 'Command' Commands

| Command | Hex | Return | Description |
|---|---|---|---|
| Connection Interval 20 ms | `0x00` | `0` queued, `1` during download | Requests a new connection interval |
| Connection Interval 100 ms | `0x01` | `0` queued, `1` during download | Requests a new connection interval |
| Connection Interval 512 ms | `0x02` | `0` queued, `1` during download | Requests a new connection interval |
| Connection Interval 1024 ms | `0x03` | `0` queued, `1` during download | Requests a new connection interval |
| Download Start | `0x10` | `0` | Starts the ToF and ambient log stream |
| Download Stop | `0x11` | `0` | Stops the log stream |
| Clear Logs | `0x13` | `0` after handling the command | Clears ToF and ambient logs in RAM and nonvolatile storage |
| Firmware Version | `0x20` | One byte (`10` for v1.0) | Returns the encoded major/minor version |
| Sample Ambient | `0x21` | `2` pending, `4` failed, `5` unavailable | Queues a fresh temperature and humidity measurement |
| Ambient Sample Status | `0x22` | `0` idle, `2` pending, `3` complete, `4` failed, `5` unavailable | Reports the status of the manual measurement |
| Active Period 08-16 | `0x30` |  0 on success | Sets the device to only detect <sup>¶</sup> between 08:00 and 16:00 |
| Active Period 08-18 | `0x31` |  0 on success | Sets the device to only detect between 08:00 and 18:00 |
| Active Period 09-21 | `0x32` |  0 on success | Sets the device to only detect between 09:00 and 21:00 |
| Active Period 00-24 | `0x33` | 0 on success | Enables detection at all hours on days allowed by the weekend setting |
| Inactive Weekend | `0x34` | 0 on success | Disables ToF detection on weekends |
| Active Weekend | `0x35` | 0 on success | Applies the active hours on weekends |

*¶ Detect refers to ToF detection.*

### Data Collection
The device logs qualifying ToF crossings during the active period. Set the schedule with commands `0x30`–`0x35`. The firmware stores the schedule in nonvolatile memory and evaluates it against the device clock. Sync the clock before relying on the schedule. The Python client's `write time` command sets it from Unix time, so the schedule uses UTC.

For live crossings, build with `CONFIG_APP_VL53_PAUSE_ON_BLE_CONNECTION=n` and subscribe to Count from the Python client or nRF Connect for Mobile on iOS. Each notification carries the four-byte little-endian retained count. Notifications are best effort, and recorded crossings remain available through the log download.

Ambient sampling runs outside the ToF schedule when `CONFIG_APP_SHT_ENABLE=y`. By default, it pauses during BLE connections and resumes on disconnect. Set `CONFIG_APP_SHT_PAUSE_ON_BLE_CONNECTION=n` to keep periodic sampling and logging active while connected. The checked-in configuration samples every 15 minutes under normal operation.

For a fresh ambient reading while connected, write `0x21` to Command, then write `0x22` and read Command to check its status. Repeat the status query while it returns `2`. Once it returns `3`, read Temperature and Humidity. Manual samples refresh the cached values independently of the periodic log and its schedule.

### Logging

*Logging described in this section is independent of sensor logging*

RTT logging is enableable in `prj.conf`. Connect via the nRF Connect for Desktop 
terminal or a J-Link RTT Viewer.

### Kconfig Options
All Kconfig options can be adjusted in `firmware/prj.conf`. If changes are not being applied, ensure `prj.conf` is included in the build config.

#### System Level
<details>
<summary>For lowest current consumption disable all logging, this will reduce current consumption by approximately 200 µA</summary>

  
```
CONFIG_USE_SEGGER_RTT=n
CONFIG_SERIAL=n

CONFIG_LOG=n
CONFIG_LOG_BACKEND_RTT=n
CONFIG_LOG_BACKEND_UART=n

CONFIG_PRINTK=n
CONFIG_BOOT_BANNER=n

CONFIG_UART_CONSOLE=n
CONFIG_RTT_CONSOLE=n
```

</details>
<details>
<summary>Bluetooth options such as device name and default connection interval are available to be defined statically.</summary>
  
```
CONFIG_BT_DEVICE_NAME="AZSensorSuite"
```
</details>

#### Application Level

Application specific Kconfig option descriptions can be viewed in the visual kconfig editor, in the nRF  Connect SDK. Below are some key options.

- `CONFIG_APP_VL53_IDLE_DETECTION_INTERVAL_MS` and `CONFIG_APP_VL53_ACTIVE_DETECTION_INTERVAL_MS` set the ToF measurement intervals. The checked-in values are 480 ms at idle and 120 ms during activity. `CONFIG_APP_VL53_INACTIVITY_TIMEOUT_MS` controls the return to idle.

- `CONFIG_APP_CONSEC_DETECT_THRESHOLD_IDLE` and `CONFIG_APP_CONSEC_DETECT_THRESHOLD_ACTIVE` set the number of detections required to log a crossing. The checked-in values are one at idle and two during activity.
- `CONFIG_APP_VL53_PAUSE_ON_BLE_CONNECTION` controls whether a connection pauses ToF ranging. The checked-in configuration sets it to `n`, so ranging continues when the schedule allows it.
- `CONFIG_APP_SHT_ENABLE` controls SHT3x readings and ambient logging. The sensor remains powered if it is populated. `CONFIG_APP_SHT_READ_INTERVAL_MS` sets the interval between readings.
- Select `CONFIG_APP_LOG_OVERWRITE_OLDEST` or `CONFIG_APP_LOG_STOP_WHEN_FULL` to control what happens when log storage fills.
- Set `CONFIG_APP_BOARD_IS_PROD=n` for the nRF54L15 DK to use its LED pin mapping.
