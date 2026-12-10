# BlackBox-EDR

**Tamper-evident Event Data Recorder on STM32F407** that continuously buffers 3-axis acceleration in SRAM, freezes a 3-second window around impacts (`2.0 s` pre-shock + `1.0 s` post-shock), seals it with STM32 Hardware CRC-32 into external SPI NOR Flash, and streams waveforms over bidirectional MQTT to a Python desktop viewer.

Built on the **STM32F4DISCOVERY (STM32F407VGT6)** and **GlobalLogic Extension Board** using FreeRTOS and coreMQTT.

---

## What It Does

* Reads raw 3-axis acceleration from the **LSM9DS1** over I2C1 every `20 ms` into a static 150-sample circular buffer (`908 B` in `.bss`), keeping pre-impact history warm even while disarmed (disarmed mode does not record crashes even if the threshold is exceeded). Tracks consecutive I2C1 read errors and latches `IMU ERR` after 5 consecutive failures (`100 ms`).
* When armed and resultant acceleration exceeds the **2.5 g** threshold ($g^2 > 6.25$), a 3-state FreeRTOS FSM captures 50 additional post-impact samples (`1.0 s`), unrolls the ring buffer chronologically, and enters a `1.0 s` cooldown.
* Writes the packed **916-byte `CrashRecord`** to **Sector 0** of the external **SST25VF016B** SPI NOR Flash. Pulling the 12 V supply wipes SRAM, and the board recovers and verifies the stored record automatically on boot.
* Seals bytes `0..911` using the STM32F407's hardware CRC-32 unit (CRC-32/MPEG-2, polynomial `0x04C11DB7`). Pressing **SW4** flips a single LSB at the impact boundary (`samples[100].az ^= 0x0001`, a `0.244 mg` shift) in Flash without updating the checksum—turning ON the Red LED, switching the LCD to `TAMPER!`, and flagging `CRC:FAIL` over MQTT even across reboots.
* Operates fully offline via the 16×2 WH1602 LCD, D-pad buttons (`SW1`–`SW4`), and status LEDs (`PD12`/`PD14`), while also supporting remote `ARM`, `DISARM`, and `READ` commands and live waveform plotting in `viewer.py` (using `paho-mqtt` and `matplotlib`).

---

## System Architecture

```text
                       +-----------------------------------------------+
                       |        PC Viewer (viewer.py) / Broker         |
                       |   Sub: SBC/<ID>/edr/data   Pub: .../edr/cmd   |
                       +-----------------------+-----------------------+
                                               | Ethernet (RMII + KSZ8081)
                       +-----------------------v-----------------------+
                       |   Ethernet (FreeRTOS-Plus-TCP) <-> MqttClient |
                       |            (coreMQTT-Agent, port 1883)        |
                       +-----------------------+-----------------------+
                                               |
                       +-----------------------v-----------------------+
                       |          EdrMqtt (10 Hz Bridge Task)          |
                       +-----------------------+-----------------------+
                                               | flags & record()
+------------------+   +-----------------------v-----------------------+   +------------------+
| Keyboard (SW1-4) +-->|   Ui (10 Hz)   <---->  EdrController (50 Hz)  |<->|  HW CRC-32 Unit  |
+------------------+   |   WH1602 LCD           RingBuffer (150 x 6 B) |   |  (MPEG-2, ~5 us) |
                       |   LEDs PD12/14         CrashRecord (916 B)    |   +------------------+
                       +---------------------------+---------+---------+
                                         I2C1 (PB6/PB9)   SPI1 (PA5/PB4/PB5, PD7)
                                                   v         v
                                             LSM9DS1 (0x6B)  SST25VF016B NOR Flash (Sector 0)
```

All driver and service instances (including `RingBuffer`, `CrashRecord`, and MQTT payload buffers) are statically allocated in `.bss` SRAM inside `src/main.cpp`; FreeRTOS tasks are created once at startup with zero dynamic allocation in real-time paths.

### Repository Layout

| Path | Contents |
| :--- | :--- |
| `platform/stm32f407/` | Board Support Package: `board` (168 MHz clocks + bus isolation), `console` (`USART3`), `device_id` (96-bit UID), `i2c1_bus`, `imu_driver` (LSM9DS1), `blackbox_storage` (SST25VF016B SPI1), `keyboard`, `wh1602` (LCD). |
| `include/`, `src/` | Application layer: `ring_buffer.hpp`, `edr_controller`, `ui`, `ethernet`, `mqtt_client`, `mqtt_client_id`, `mqtt_transport`, `edr_mqtt`, `settings`, `main.cpp`. |
| `config/` | `FreeRTOSConfig.h`, `FreeRTOSIPConfig.h`, `core_mqtt_config.h`, `core_mqtt_agent_config.h`, `stm32f4xx_hal_conf.h`. |
| `third_party/` | Git submodules (`CMSIS Core/Device`, `STM32F4 HAL`, ST `lsm9ds1-pid`) and `svd/STM32F407.svd`. |
| `cmake/` | ARM cross-compiler toolchain and FetchContent dependencies (`FreeRTOS`, `FreeRTOS-Plus-TCP`, `coreMQTT` / `coreMQTT-Agent`, `eyalroz/printf`). |
| `viewer.py` | Python Matplotlib waveform viewer with `ARM`, `DISARM`, and `READ` controls. |

---

## Hardware & Pins

| Peripheral | Interface / Pins | Configuration |
| :--- | :--- | :--- |
| **LSM9DS1 IMU** | I2C1 (`PB6` SCL, `PB9` SDA) | 400 kHz Fast Mode, 7-bit addr `0x6B` (`WHO_AM_I` = `0x68`), accel-only `±8 g` (`0.244 mg/LSB`), BDU + auto-increment enabled. |
| **SST25VF016B Flash (U11)** | SPI1 (`PA5` SCK, `PB4` MISO, `PB5` MOSI, `PD7` CS0#) | 5.25 MHz Mode 0, JEDEC ID `0xBF 0x25 0x41`, 2 MB (512 × 4 KB sectors), boot unlock (`0x50` EWSR + `0x01 0x00` WRSR), RAII `CsGuard`. |
| **WH1602 16×2 LCD** | `GPIOE` (`PE7`, `PE9`–`PE15`) | 4-bit parallel mode, refreshed at 10 Hz with shadow-buffer diffing. |
| **Buttons** | `PC11` (`SW1`), `PA15` (`SW2`), `PC9` (`SW3`), `PC6` (`SW4`) | Debounced active-low inputs via `Keyboard`. |
| **Status LEDs** | `PD12` (Green `LD4`), `PD14` (Red `LD5`) | Green = `ARMED` / `POST_CAPTURE`; Red = `POST_CAPTURE` (1.0 s), latched `TAMPER!`, or `IMU ERR`. |
| **Ethernet** | RMII + KSZ8081 | Static IP `192.168.137.42/24`, gateway/DNS `192.168.137.1`. |
| **Bus Isolation** | `PD4` (LOW), `PE3` (HIGH) | `PD4` holds Discovery's unused CS43L22 Audio DAC (`0x4A`) in reset; `PE3` tri-states Discovery's unused onboard accelerometer off `PA5` (SPI1 SCK) and `PA7` (RMII `CRS_DV`). |

---

## Record Format & FSM Flow

1. **Pre-warming (`DISARMED`):** `EdrController` polls 6-byte raw samples (`int16_t ax, ay, az`) at 50 Hz into `RingBuffer` continuously.
2. **Trigger (`ARMED` → `POST_CAPTURE`):** On $g^2 > 6.25$ (`> 2.5 g`), latches `peak_g` and continues pushing 50 more samples (`1.0 s`), naturally evicting the oldest second so the buffer holds **100 pre-trigger + 50 post-trigger samples**.
3. **Commit (`save_crash()`):** Unrolls samples into `CrashRecord`, computes STM32 Hardware CRC-32 over the first 912 bytes (`5.4 µs` at 168 MHz), erases and byte-programs Flash **Sector 0** (`25–35 ms`), and signals `EdrMqtt` to publish.

### `CrashRecord` Layout (916 Bytes, Packed Struct)

| Offset | Field | Size | Purpose |
| :--- | :--- | :--- | :--- |
| `0` | `magic` | 4 B | `0xED4B1AC0` (fixed magic constant) distinguishes a valid record from erased `0xFF` Flash. |
| `4` | `event_id` | 4 B | Incident counter (preserved across reboots). |
| `8` | `peak_g` | 4 B | Peak G-force across all 150 raw 50 Hz samples (`float`). |
| `12` | `samples[150]` | 900 B | 150 × 6-byte `ImuSample` (`[0..99]` pre-shock, `[100..149]` post-shock). |
| `912` | `crc32` | 4 B | Hardware CRC-32 (polynomial `0x04C11DB7`, init `0xFFFFFFFF`) over bytes `0..911`. |

---

## Controls & Indicators (Local Board)

| Input / Indicator | Behaviour |
| :--- | :--- |
| **SW1 / SW3** | Cycle 3 LCD screens (live EDR status / G-force, Sector 0 saved event & peak, static IP & Ethernet/MQTT link status). |
| **SW2** | Toggle `ARMED` / `DISARM` locally on the board. |
| **SW4** | Flip 1 LSB in Flash Sector 0 (`samples[100].az ^= 0x0001`) to test CRC-32 tamper detection. Pressing `SW4` a second time flips the bit back; recording a new crash overwrites Sector 0 cleanly. |
| **Green LED (`PD12`)** | ON while `ARMED` (including `POST_CAPTURE`), OFF while `DISARMED`. |
| **Red LED (`PD14`)** | ON during the 1.0 s `POST_CAPTURE` window, while a stored record fails CRC-32 (`TAMPER!`), or during an I2C1 sensor fault (`IMU ERR`). |

---

## Build & Flash

### Prerequisites

* Ubuntu Linux with Arm GNU Toolchain (`arm-none-eabi-gcc` / `arm-none-eabi-g++`), CMake (`>= 3.24`), Ninja, OpenOCD, ST-Link tools, PulseView (optional, for debugging/verification).
* Python 3 with `paho-mqtt`, `matplotlib`, and `python3-tk` (for `viewer.py`).
* **STM32F4DISCOVERY (STM32F407VGT6)** with USB and separate 12 V @ 1 A DC power supply for the extension board + Ethernet cable bridged/shared to internet (`192.168.137.1/24` on the host side so the board at `192.168.137.42` reaches `test.mosquitto.org:1883`).

### Compile & Flash

```bash
git submodule update --init --recursive
cmake --preset debug
cmake --build --preset debug
```

Flash and debug `build/debug/embedded_workshop.elf` over ST-Link via VS Code (`F5` using `.vscode/launch.json`) or OpenOCD.

> **NOTE:** For power-pull testing, unplug the ST-Link USB cable (`CN1`) before pulling the 12 V barrel jack; otherwise USB 5 V back-powers the STM32 and prevents a true reboot.

---

## MQTT Protocol & Python Viewer

Each Discovery board derives a permanent 24-character hex `<DEVICE_ID>` from the STM32's 96-bit factory UID (`0x1FFF7A10`), printed on `USART3` at boot and used to namespace its topics on `test.mosquitto.org:1883`:

* **Telemetry (`SBC/<DEVICE_ID>/edr/data`):**
  ```text
  ID:3,PEAK:2.82,CRC:OK,G:1.00,0.98,...,2.64,...,1.04
  ```
  Publishes automatically on shock capture and on-demand on a `READ` request. The 150 samples (50 Hz) are downsampled 2:1 to 75 resultant G-force points (25 Hz) so the ~450 B payload fits comfortably inside the `640 B` formatter buffer and `1024 B` coreMQTT network buffer in a single TCP segment, while `PEAK` reports the true 50 Hz maximum. Returns `EMPTY` if Sector 0 has no stored event.
* **Commands (`SBC/<DEVICE_ID>/edr/cmd`):**
  Plain-text payloads: `ARM`, `DISARM`, `READ`.

### Launch the Forensic Viewer

```bash
python3 -m venv ~/edr-venv
source ~/edr-venv/bin/activate
pip install paho-mqtt matplotlib

python3 viewer.py <24_CHAR_DEVICE_ID>
```

---

## Hardware Verification

* Probed `PB6` (`SCL`) and `PB9` (`SDA`) at `4 MHz` using an 8-channel USB logic analyzer (`fx2lafw`). Verified steady `50 Hz` (`20.0 ms`) polling and decoded `Address read: 6B` 6-byte bursts completing in `~220 µs` (`~1.1%` bus duty cycle), with raw desk-idle readings matching `+1.00 g` on the Z-axis.
* Verified remote/local arming, `> 2.5 g` impact capture, full 12 V power-pull survival with Flash Sector 0 recovery (`CRC:OK`), and persistent 1-bit tamper detection via `SW4` (`TAMPER!` / `CRC:FAIL`) across both the local LCD/LEDs and `viewer.py` over MQTT.