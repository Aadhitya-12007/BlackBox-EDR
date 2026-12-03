# BlackBox-EDR

**Tamper-evident Event Data Recorder on STM32F407** — continuously buffers 3-axis acceleration in SRAM, freezes a 3-second forensic window around impacts (`2.0 s` pre-shock + `1.0 s` post-shock), seals it with STM32 Hardware CRC-32 into external SPI NOR Flash, and streams waveforms over bidirectional MQTT to a Python desktop viewer.

Built on the **STM32F4DISCOVERY (STM32F407VGT6)** and **GlobalLogic Extension Board** using FreeRTOS, FreeRTOS-Plus-TCP, and coreMQTT.

---

## What It Does

* **Continuous 50 Hz Pre-Trigger Buffering:** Reads raw 3-axis acceleration from the **LSM9DS1** over I2C1 every `20 ms` into a static 150-sample circular buffer (`908 B` in `.bss`), keeping 2 seconds of pre-impact history warm even while disarmed.
* **Deterministic Shock Capture:** When armed and resultant acceleration exceeds **2.5 g** ($g^2 > 6.25$), a 3-state FreeRTOS FSM captures 50 additional post-impact samples (`1.0 s`), unrolls the buffer chronologically, and enters a `1.0 s` cooldown.
* **Power-Loss Persistence:** Writes the packed **916-byte `CrashRecord`** to **Sector 0** of the external **SST25VF016B** SPI NOR Flash. Pulling the 12 V supply wipes SRAM, and the board recovers and verifies the stored record automatically on boot.
* **Hardware CRC-32 Tamper Detection:** Seals bytes `0..911` using the STM32F407's hardware CRC-32 unit (`0x04C11DB7`, MPEG-2). Pressing **SW4** flips a single LSB at the impact boundary (`samples[100].az ^= 0x0001`, a `0.244 mg` shift) in Flash without updating the checksum—latching the Red LED, switching the LCD to `TAMPER!`, and flagging `CRC:FAIL` over MQTT even across reboots.
* **Standalone Local HMI + Bidirectional MQTT:** Operates fully offline via the 16×2 WH1602 LCD, D-pad buttons (`SW1`–`SW4`), and status LEDs (`PD12`/`PD14`), while also supporting remote `ARM`, `DISARM`, and `READ` commands and live waveform plotting in `tools/viewer.py`.

---

## System Architecture

```text
                       +-----------------------------------------------+
                       |        PC Viewer (tools/viewer.py) / Broker   |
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
                                               | lock-free flags & record()
+------------------+   +-----------------------v-----------------------+   +------------------+
| Keyboard (SW1-4) +-->|   Ui (10 Hz)   <---->  EdrController (50 Hz)  |<->|  HW CRC-32 Unit  |
+------------------+   |   WH1602 LCD           RingBuffer (150 x 6 B) |   |  (MPEG-2, ~5 us) |
                       |   LEDs PD12/14         CrashRecord (916 B)    |   +------------------+
                       +---------------------------+---------+---------+
                                         I2C1 (PB6/PB9)   SPI1 (PA5/PB4/PB5, PD7)
                                                   v         v
                                             LSM9DS1 (0x6B)  SST25VF016B Flash (Sector 0)
```

All drivers and FreeRTOS service objects are statically allocated in `.bss` SRAM inside `src/main.cpp` using two-phase initialization—avoiding dynamic heap allocation in real-time paths.

### Repository Layout

| Path | Contents |
| :--- | :--- |
| `platform/stm32f407/` | Board Support Package: `board` (168 MHz clocks + bus isolation), `console` (`USART3`), `device_id` (96-bit UID), `i2c1_bus`, `imu_driver` (LSM9DS1), `blackbox_storage` (SST25VF016B SPI1), `keyboard`, `wh1602` (LCD). |
| `include/`, `src/` | Application layer: `ring_buffer.hpp`, `edr_controller`, `ui`, `ethernet`, `mqtt_client`, `mqtt_client_id`, `mqtt_transport`, `edr_mqtt`, `settings`, `main.cpp`. |
| `config/` | `FreeRTOSConfig.h`, `FreeRTOSIPConfig.h`, `core_mqtt_config.h`, `core_mqtt_agent_config.h`, `stm32f4xx_hal_conf.h`. |
| `third_party/` | STM32F4 HAL, ST `lsm9ds1-pid`, FreeRTOS, FreeRTOS-Plus-TCP, coreMQTT / coreMQTT-Agent, `eyalroz/printf`. |
| `tools/viewer.py` | Python Matplotlib forensic waveform viewer with `ARM`, `DISARM`, and `READ` controls. |

---

## Hardware & Pin Mapping

| Peripheral | Interface / Pins | Configuration / Notes |
| :--- | :--- | :--- |
| **LSM9DS1 IMU** | I2C1 (`PB6` SCL, `PB9` SDA) | 400 kHz Fast Mode, 7-bit addr `0x6B` (`WHO_AM_I` = `0x68`), accel-only `±8 g` (`0.244 mg/LSB`), BDU + auto-increment enabled. |
| **SST25VF016B Flash (U11)** | SPI1 (`PA5` SCK, `PB4` MISO, `PB5` MOSI, `PD7` CS0#) | 5.25 MHz Mode 0, JEDEC ID `0xBF 0x25 0x41`, 2 MB (512 × 4 KB sectors), boot unlock (`0x50` EWSR + `0x01 0x00` WRSR), RAII `CsGuard`. |
| **WH1602 16×2 LCD** | `GPIOE` (`PE7`, `PE9`–`PE15`) | 4-bit parallel mode, refreshed at 10 Hz. |
| **D-Pad Buttons** | `PC11` (`SW1`), `PA15` (`SW2`), `PC9` (`SW3`), `PC6` (`SW4`) | Debounced active-low inputs via `Keyboard`. |
| **Status LEDs** | `PD12` (Green `LD4`), `PD14` (Red `LD5`) | Green = `ARMED`; Red = `POST_CAPTURE` (1.0 s) or latched `TAMPER!`. |
| **Ethernet PHY** | RMII + KSZ8081 | Static IP `192.168.137.42/24`, gateway/DNS `192.168.137.1`. |
| **Bus Isolation** | `PD4` (LOW), `PE3` (HIGH) | `PD4` holds Discovery's unused CS43L22 Audio DAC (`0x4A`) in reset; `PE3` tri-states Discovery's unused onboard accelerometer off `PA5`/`PA7`. |

---

## Record Format & FSM Flow

1. **Pre-warming (`DISARMED`):** `EdrController` polls 6-byte raw samples (`int16_t ax, ay, az`) at 50 Hz into `RingBuffer` continuously.
2. **Trigger (`ARMED` → `POST_CAPTURE`):** On $g^2 > 6.25$ (`> 2.5 g`), latches `peak_g` and continues pushing 50 more samples (`1.0 s`), naturally evicting the oldest second so the buffer holds **100 pre-trigger + 50 post-trigger samples**.
3. **Commit (`save_crash()`):** Unrolls samples chronologically into `CrashRecord`, computes STM32 Hardware CRC-32 over the first 912 bytes (228 words, ~`5.4 µs` at 168 MHz), erases and byte-programs Flash **Sector 0** (~`25–35 ms`), and signals `EdrMqtt` to publish.

### `CrashRecord` Layout (916 Bytes, Packed)

| Offset | Field | Size | Purpose |
| :--- | :--- | :--- | :--- |
| `0` | `magic` | 4 B | `0xED4B1AC0` — distinguishes a valid record from erased `0xFF` Flash. |
| `4` | `event_id` | 4 B | Monotonic incident counter (preserved across reboots). |
| `8` | `peak_g` | 4 B | Peak resultant G-force across all 150 raw 50 Hz samples (`float`). |
| `12` | `samples[150]` | 900 B | 150 × 6-byte `ImuSample` (`[0..99]` pre-shock, `[100..149]` post-shock). |
| `912` | `crc32` | 4 B | Hardware CRC-32 (poly `0x04C11DB7`, init `0xFFFFFFFF`) over bytes `0..911`. |

---

## Controls & Indicators

| Input / Indicator | Behavior |
| :--- | :--- |
| **SW1 / SW3** | Cycle 16×2 LCD screens (EDR status/event vs. Ethernet/MQTT link status). |
| **SW2** | Toggle `ARMED` / `DISARM` locally. |
| **SW4** | Flip 1 LSB in Flash Sector 0 (`samples[100].az ^= 0x0001`) to test CRC-32 tamper detection. Pressing `SW4` a second time flips the bit back; recording a new crash overwrites Sector 0 cleanly. |
| **Green LED (`PD12`)** | ON while `ARMED`, OFF while `DISARMED`. |
| **Red LED (`PD14`)** | Solid ON during the 1.0 s `POST_CAPTURE` window; latched solid ON while a stored record fails CRC-32 (`TAMPER!`). |

---

## Build & Flash

### Prerequisites

* Arm GNU Toolchain (`arm-none-eabi-gcc` / `arm-none-eabi-g++`), CMake (`>= 3.24`), Ninja, OpenOCD, ST-Link tools
* Python 3 with `paho-mqtt`, `matplotlib`, and `python3-tk` (for `tools/viewer.py`)
* 12 V @ 1 A DC power supply for the extension board + Ethernet cable bridged/shared to internet (`192.168.137.1/24` on the host side so the board at `192.168.137.42` reaches `test.mosquitto.org:1883`)

### Compile & Flash

```bash
git submodule update --init --recursive
cmake --preset debug
cmake --build --preset debug
```

Flash and debug `build/debug/embedded_workshop.elf` over ST-Link via VS Code (`F5` using `.vscode/launch.json`) or OpenOCD.

> **Power-pull testing note:** Unplug the ST-Link Mini-USB cable (`CN1`) before pulling the 12 V barrel jack, otherwise USB 5 V back-powers the STM32 and prevents a true cold reboot.

---

## MQTT Protocol & Python Viewer

Each board derives a permanent 24-character hex `<DEVICE_ID>` from the STM32's 96-bit factory UID (`0x1FFF7A10`), printed on `USART3` at boot and visible in the MQTT topic path.

* **Telemetry (`SBC/<DEVICE_ID>/edr/data`):**
  ```text
  ID:3,PEAK:2.82,CRC:OK,G:1.00,0.98,...,2.64,...,1.04
  ```
  Publishes automatically on shock capture, tamper simulation, or `READ` request. The 150 samples (50 Hz) are downsampled 2:1 to 75 resultant G-force points (25 Hz) to fit comfortably in a single packet, while `PEAK` reports the true 50 Hz maximum. Returns `EMPTY` if Sector 0 has no stored event.
* **Commands (`SBC/<DEVICE_ID>/edr/cmd`):**
  Plain-text payloads: `ARM`, `DISARM`, `READ`.

### Launch the Forensic Viewer

```bash
python3 -m venv ~/edr-venv
source ~/edr-venv/bin/activate
pip install paho-mqtt matplotlib

python3 tools/viewer.py <24_CHAR_DEVICE_ID>
```

### Quick CLI Verification

```bash
# Watch live EDR traffic
mosquitto_sub -h test.mosquitto.org -t 'SBC/+/edr/#' -v

# Send remote commands
mosquitto_pub -h test.mosquitto.org -t 'SBC/<DEVICE_ID>/edr/cmd' -m 'ARM'
mosquitto_pub -h test.mosquitto.org -t 'SBC/<DEVICE_ID>/edr/cmd' -m 'READ'
mosquitto_pub -h test.mosquitto.org -t 'SBC/<DEVICE_ID>/edr/cmd' -m 'DISARM'
```

---

## Hardware Verification

* **Logic Analyzer (`I2C1` via PulseView):** Probed `PB6` (`SCL`) and `PB9` (`SDA`) at `4 MHz` using an 8-channel USB logic analyzer (`fx2lafw`). Verified steady `50 Hz` (`20.0 ms`) polling and decoded `Address read: 6B` 6-byte bursts completing in `~220 µs` (`~1.1%` bus duty cycle), with raw desk-idle readings matching `+1.00 g` on the Z-axis.
* **End-to-End Hardware Tests:** Verified remote/local arming, `> 2.5 g` impact capture, full 12 V power-pull survival with Flash Sector 0 recovery (`CRC:OK`), and persistent 1-bit tamper detection via `SW4` (`TAMPER!` / `CRC:FAIL`) across both the local LCD/LEDs and `tools/viewer.py`.
