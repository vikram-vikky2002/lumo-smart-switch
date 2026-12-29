# ESP32-C3 Smart Light Switch — Hardware & Wiring Guide

Complete beginner-friendly documentation for building a smart AC light switch using an **ESP32-C3 SuperMini**, a **Black 2-Channel 5V Optocoupler Relay Module** (using `JD-VCC` split power for clean 3.3V logic), an **existing manual wall switch** (converted to safe low-voltage DC sensing), and an **`HLK-3M05B` 5V AC-DC power supply** on a `5×7 cm` perfboard.

> [!CAUTION]
> **AC Mains Safety Warning:**
> * Always **turn OFF the main circuit breaker** and verify with a neon mains tester before touching any house AC wire.
> * **Completely disconnect the manual wall switch from AC mains** before connecting it to the ESP32-C3 (`GPIO 4` and `G`).
> * **Never plug a USB-C cable into your computer while the `HLK-3M05B` is connected to AC mains.** Always turn OFF the breaker / disconnect AC before flashing firmware over USB.

> [!WARNING]
> **Mechanical Relay Welding Risk on LED Lights:**
> Standard 10A mechanical relays (`SRD-05VDC-SL-C`) can **weld their `COM`–`NO` contacts permanently shut** after just a few switches when driving outdoor LED lights or floodlights (e.g., 20W IP65 LED drivers) without inrush limiting. The driver's internal capacitor creates a brief high-current arc when the contacts close mid-AC-cycle, leaving the light stuck **always ON** even when the relay LED toggles.
> * **Recommended fix:** Use a **5V Zero-Cross Solid State Relay (SSR)** (e.g., Omron `G3MB-202P`, see Section 2B below).
> * **If keeping a mechanical relay:** Add an **`NTC 5D-9`** inrush current limiter in series on `NO1 → Light` (see [docs/complete_stabilized_wiring.png](docs/complete_stabilized_wiring.png)).

---

## 1. Components List (Bill of Materials)

| # | Component | Specification / Notes | Qty | Soldering Needed? |
|---|---|---|---|---|
| 1 | **ESP32-C3 SuperMini** | 32-bit RISC-V, Wi-Fi + BLE 5.0, USB-C, onboard LED on `GPIO 8`, 2× 8-pin headers | 1 | **Yes** (solder the two 8-pin male headers onto the board) |
| 2 | **5V Zero-Cross Solid State Relay (SSR)** *(Recommended)* | **Omron `G3MB-202P` (`2A 240VAC`)** 5V module — zero moving contacts, no contact welding on LED lights. *(Legacy option: `SRD-05VDC-SL-C` mechanical relay + `NTC 5D-9`)* | 1 | **No** (screw terminals + 3-pin DC header) |
| 3 | **`HLK-3M05B` 5V Power Supply Module** | Isolated AC-to-DC module (`100–240V AC`, `50–60 Hz` input $\rightarrow$ `5V 600 mA / 3W` DC output) | 1 | **Yes** (solder onto perfboard) |
| 4 | **`5×7 cm` FR4 Perfboard (Zero-PCB)** | Double-sided prototype board (`2.54 mm` pitch, rows `01–22`, cols `A–Z`) | 1 | **Yes** (holds `HLK-3M05B`, AC terminal, DC male pins) |
| 5 | **2-Pin PCB Screw Terminal Block (`5.08 mm`)** | Green screw terminal on the **left** edge for `230V AC IN` (`L` & `N`). *(Optional 2nd green terminal can be used on an empty corner for the Manual Wall Switch—see Step 3.3 Way 2!)* | 1–2 | **Yes** (soldered onto perfboard) |
| 6 | **Female Header Strips (`2.54 mm`, 2× 8-pin)** | Soldered onto perfboard so the **ESP32-C3 SuperMini** plugs in and can be removed anytime for USB-C flashing *(plus optional 3-pin header for SSR)* | 2 strips | **Yes** (soldered onto perfboard) |
| 7 | **Panel-Mount / Inline Fuse Holder + `1A` Fuse** | Black cylindrical holder with red cap + **`1A` `250V` glass cartridge fuse** wired inline on `AC Live (L)` *before* it splits to the relay and perfboard | 1 | **Yes/Crimp** (lug joints insulated with heat-shrink/tape) |
| 8 | **`HLK-3M05B` 5V Output Filter Capacitors** | **1× `470 µF 16V` electrolytic** (`+` to `+Vo`, `-` to `-Vo`) + **1× `100 nF (0.1 µF)` ceramic** in parallel | 1 pair | **Yes** (soldered on perfboard 5V output) |
| 9 | **ESP32 `3.3V` Decoupling Capacitors** | **1× `100 µF 10V` electrolytic** (`+` to `3.3V`, `-` to `G`) + **1× `100 nF (0.1 µF)` ceramic** close to ESP32 pins (prevents Wi-Fi brownouts) | 1 pair | **Yes** (soldered on female header pins) |
| 10 | **Wall Switch EMI Filter (`GPIO 4`)** | **1× `4.7 kΩ` resistor** (`GPIO 4` $\rightarrow$ `3.3V`) + **1× `100 nF` ceramic cap** (`GPIO 4` $\rightarrow$ `G`) to block AC EMI false triggers | 1 pair | **Yes** (soldered near `GPIO 4` header pin) |
| 11 | **`10D471K` MOV Varistor** | Surge protection across post-fuse `AC L` and `AC N` before `HLK-3M05B` | 1 | **Yes** (on perfboard AC side) |
| 12 | **Manual Wall Switch** | Your existing house rocker switch (must have **all AC mains wires removed**) | 1 | **No** (existing brass screw terminals) |
| 13 | **3-Way WAGO 221 Lever Connectors** *(or terminal strip)* | Used to split `LIVE (L)` and `NEUTRAL (N)` cleanly without twisted tape | 2–3 | **No** (tool-free lever clamp) |
| 14 | **Perfboard DC & Signal Soldering Wire** | **`22 AWG` solid-core tinned copper wire** for perfboard `+5V`/`GND` bus traces + **`22–24 AWG` hookup wire** for SSR signal | ~1 m | **Yes** (soldered flat on perfboard) |
| 15 | **Rosin-Core Solder Wire** | **`60/40` or `63/37` leaded rosin-core solder (`0.8 mm`)** at `320°C–350°C` | 1 roll | **Yes** |
| 16 | **Low-Voltage Switch Wire** | **`0.5 mm²` (`22 AWG`)** flexible PVC-insulated copper wire for wall switch screws | ~0.5 m | **No** (screw terminals) |
| 17 | **AC Mains Wire** | **`1.0 mm²` (`17 AWG`) or `0.75 mm²`** mains-rated FRLS/PVC copper house wire (`250V–1100V`) — **never** use Dupont jumpers on AC | ~1–2 m | **No** (screw terminals & WAGO clamps) |
| 18 | **Insulated Plastic Project Box** | Flame-retardant ABS junction box to enclose all boards safely (keep `6–8 mm` AC/DC clearance) | 1 | **No** |

---

## 2. Complete Circuit Diagram

![ESP32-C3 + 2-CH 5V Optocoupler Relay + HLK-3M05B Smart Switch](docs/smart_switch_circuit.png)

> **Older picture:** it shows the fuse on the power supply wire only. Put the `1A` fuse **first**, before `LIVE` splits, so it protects the relay and light too. Follow the [SSR wiring diagram](docs/ssr_stabilized_wiring.png).

> [!IMPORTANT]
> **Remove the Yellow `JD-VCC`–`VCC` Jumper Cap** on the bottom-right 3-pin block of your 2-channel relay module before wiring! This lets the 5V relay coils run on **5V** (`JD-VCC`) while the optocoupler inputs run cleanly on **3.3V** (`VCC`).

### Quick Pin Mapping Summary (100% Plug-and-Play DC Side)

| Source Pin | Destination Pin | Connection Type | Wire Type |
|---|---|---|---|
| **Yellow Jumper Cap (`JD-VCC`–`VCC`)** | **Removed** *(leave middle `VCC` pin open)* | — | — |
| Perfboard **`+5V`** (pin 1) | ESP32-C3 **`5V`** | Plug-in | 24–26 AWG F-F Dupont jumper |
| Perfboard **`+5V`** (pin 2) | Relay bottom-right **`JD-VCC`** | Plug-in | 24–26 AWG F-F Dupont jumper |
| ESP32-C3 **`3.3`** (`3.3V`) | Relay top-right **`VCC`** | Plug-in | 24–26 AWG F-F Dupont jumper |
| ESP32-C3 **`3`** (`GPIO 3`) | Relay top-right **`IN1`** *(leave `IN2` empty)* | Plug-in | 24–26 AWG F-F Dupont jumper |
| Perfboard **`G`** (pin 1) | ESP32-C3 **`G`** (`GND`) | Plug-in | 24–26 AWG F-F Dupont jumper |
| Perfboard **`G`** (pin 2) | Relay top-right **`GND`** | Plug-in | 24–26 AWG F-F Dupont jumper |
| Manual Wall Switch **Terminal 1** | ESP32-C3 **`4`** (`GPIO 4`) | Screw + Way 1 or Way 2 | 0.5 mm² wire + F-F Dupont |
| Manual Wall Switch **Terminal 2** | Perfboard **`G`** (pin 3) | Screw + Way 1 or Way 2 | 0.5 mm² wire + F-F Dupont |
| AC Mains **`LIVE (L)`** | **`1A` Fuse first**, then split to Relay **`COM1`** & Perfboard **`L`** | Fuse holder + WAGO split + Screw | 1.0 mm² mains-rated copper wire |
| Relay **`NO1`** | House Light Bulb **Terminal 1** | Screw terminal | 1.0 mm² mains-rated copper wire |
| AC Mains **`NEUTRAL (N)`** | House Light Bulb **Terminal 2** & Perfboard **`N`** | WAGO split + Screw | 1.0 mm² mains-rated copper wire |
| Relay **`NC1`**, **`NO2`**, **`COM2`**, **`NC2`** | *(Unconnected)* | — | Leave empty |

---

### 2B. Recommended Stabilized Setup: 5V Zero-Cross SSR (`G3MB-202P`)

![5V Zero-Cross SSR Stabilized Wiring Diagram](docs/ssr_stabilized_wiring.png)

![Beginner Soldering & Wire Specification Diagram](docs/ssr_wire_specs_diagram.png)

Replacing the mechanical relay with a **5V Zero-Cross SSR** (such as an **Omron G3MB-202P**, rated 2A) eliminates contact welding because there are no moving contacts and the TRIAC turns on only when the AC sine wave crosses `0V`.

* **SSR Connections:**
  * `DC+` $\rightarrow$ **`+5V`** (from `HLK-3M05B` `+Vo`)
  * `DC-` $\rightarrow$ **`GND`** (from `HLK-3M05B` `-Vo`)
  * `CH1` $\rightarrow$ **ESP32-C3 `GPIO 3`**
  * `AC IN` $\rightarrow$ Post-fuse **230V Live (`L`)**
  * `AC OUT` $\rightarrow$ **Gate Light Live (`L`)** *(no `NTC 5D-9` needed for a 20W LED load; Neutral `N` goes straight to the light)*
* **Perfboard Stabilization & Removable ESP32:**
  * Mount the **ESP32-C3 SuperMini** in **2× 8-pin female headers** so you can unplug it anytime for USB-C flashing without desoldering.
  * Solder **`470 µF 16V` + `100 nF`** across `HLK-3M05B` `+Vo`/`-Vo`, and **`100 µF 10V` + `100 nF`** across ESP32 `3.3V`/`G` (this prevents Wi-Fi TX brownouts so you can run full TX power).
  * Solder **`MOV 10D471K`** across `L` and `N` after the `1A` fuse for surge protection.
  * Solder **`4.7 kΩ`** (`GPIO 4` $\rightarrow$ `3.3V`) + **`100 nF`** (`GPIO 4` $\rightarrow$ `G`) to stop AC EMI from false-triggering the manual wall switch.
* **Firmware note (`ACTIVE_LOW`):** Check whether your SSR module is **Low-Level Trigger** (`ACTIVE_LOW = true`, no code change needed) or **High-Level Trigger** (set `const bool ACTIVE_LOW = false;` in [home_relay/home_relay.ino](home_relay/home_relay.ino#L44)).

---

## 3. Detailed 3-Part Wiring Instructions

### Part 1: ESP32-C3, 2-Channel Relay & Manual Wall Switch Setup (Low-Voltage Signals)

Everything in Part 1 operates at safe **3.3V DC**.

#### 1A. Solder ESP32-C3 Header Pins (Required Soldering)
* Have the two 8-pin male headers soldered neatly into the ESP32-C3 SuperMini pads (with USB-C on the left, top row left $\rightarrow$ right is `5V, G, 3.3, 4, 3, 2, 1, 0`; bottom row is `5, 6, 7, 8, 9, 10, 20, 21`).
* Check carefully that no solder blobs bridge neighboring pins.

#### 1B. ESP32-C3 $\leftrightarrow$ 2-Channel Relay (`IN1` & `GND`)
* **Pull off the yellow jumper cap** on the bottom-right 3-pin block (`GND | VCC | JD-VCC`).
* **Connection type:** **Plug-in** using **24–26 AWG F-F Dupont jumper cables**.
* `ESP32-C3` pin **`3`** (`GPIO 3`) $\rightarrow$ `Relay` top-right **`IN1`** *(controls Relay 1: `NO1` / `COM1` / `NC1`)*.
* `Relay` top-right **`GND`** $\rightarrow$ Perfboard **`G`** (pin 2).
* Leave `IN2` empty (unless expanding later to 2 lights using `NUM_CHANNELS 2` and `GPIO 5` $\rightarrow$ `IN2`).

#### 1C. Manual Wall Switch $\leftrightarrow$ ESP32-C3 Male Pins (How to Connect Normal Wire)

![How to Connect Normal Wire from Manual Wall Switch to ESP32-C3 Male Pins](docs/manual_switch_to_esp32_diagram.png)

* **First:** Turn OFF the breaker and **remove all 230V AC wires** from the manual wall switch.
* At the back of the wall switch, strip ~8 mm off two pieces of normal **`0.5 mm²` flexible copper wire** and clamp them tightly under the two brass screws (**Terminal 1** and **Terminal 2**). *(Do not clamp thin Dupont metal pin tips under big wall-switch screws—they crush easily.)*
* Choose **one** of these two clean ways to connect those two normal wires to ESP32 **`4`** and Perfboard **`G`**:
  * **Way 1 (Easiest at home — Zero Extra Soldering):**
    1. Cut **one end** off **2 F-F Dupont jumper cables** (keep the black female sockets on the other ends intact).
    2. Strip the cut ends and join each one to a normal wall switch wire using a **2-way screw terminal block / WAGO clamp** (or twist firmly + insulate well with electrical tape).
    3. Plug the black female sockets onto **ESP32-C3 `4` (`GPIO 4`)** and **Perfboard `G` (pin 3)**.
  * **Way 2 (Zero Cut Jumpers — Using Your Spare Green 2-Pin Screw Terminal):**
    1. Have the soldering shop mount your **spare green 2-pin screw terminal** on an empty corner of the perfboard, alongside **1 extra male header pin (`SW`)** (or `2` pins: `SW` and `G`).
    2. Link the top green screw underneath to **`SW`**, and link the bottom green screw underneath to the perfboard **`G` (`GND`)** rail.
    3. Screw your two normal wall switch wires straight into that green block, and run **1 intact F-F jumper** from **`SW`** $\rightarrow$ **ESP32-C3 `4` (`GPIO 4`)**.

---

### Part 2: Power for the ESP32-C3 and Relay (`HLK-3M05B` Perfboard + Split 5V / 3.3V)

The **`HLK-3M05B`** converts `220–240V AC` into regulated `5V DC` (`600 mA` max). It feeds **5V** to the ESP32-C3 (`5V` pin) and the relay coils (`JD-VCC`), while the ESP32-C3's `3.3` pin feeds **3.3V** to the relay's optocoupler logic (`VCC`).

#### 2A. Soldering Your Exact `5×7 cm` Perfboard + `HLK-3M05B` + Fuse Holder

![How to Connect Your Exact HLK-3M05B + Perfboard + Fuse Holder](docs/hlk_3m05b_perfboard_layout.png)

* **Left Side (`230V AC Input` — Green Screw Terminal):**
  * Mount the `HLK-3M05B` in the middle (`AC` pins facing left, `-Vo`/`+Vo` facing right) and solder the **green 2-pin screw terminal** on the left edge.
  * Underneath: link **Top Screw (`L`)** $\rightarrow$ `HLK-3M05B` upper **`• AC`** pin (around row `11`), and **Bottom Screw (`N`)** $\rightarrow$ `HLK-3M05B` lower **`• AC`** pin (around row `08`).
* **Panel-Mount Fuse Holder (External Inline on `LIVE`):**
  * Verify a **`1A` `250V` glass cartridge fuse** is seated inside the red screw-in cap.
  * Do **not** force the fuse holder into the perfboard holes—wire it **inline** on the `LIVE (L)` wire *before* it splits (`House L` $\rightarrow$ `Fuse Lug 1` $\rightarrow$ `Fuse Lug 2` $\rightarrow$ `LIVE` WAGO $\rightarrow$ `Left Terminal Top Screw` and relay), and wrap exposed lugs with heat-shrink/tape.
* **Right Side (`5V DC Output` — 5 Male Header Pins for Clean F-F Jumpers):**
  * Instead of soldering the 2nd green screw terminal on the right output, snap **5 pins** from your spare black male header strip and solder them along the right edge (`Column Z`) with a wide gap between `GND` and `+5V`:
    * **Rows `15, 14, 13` (3 pins):** Linked underneath to `HLK-3M05B` **`-Vo` (`GND`)** $\rightarrow$ **`G, G, G`**
    * *(Leave Rows `12, 11, 10, 09` empty)*
    * **Rows `08, 07` (2 pins):** Linked underneath to `HLK-3M05B` **`+Vo` (`+5V`)** $\rightarrow$ **`+5V, +5V`**
  * *(Recommended)* Solder a **`470 µF` (10V/16V) electrolytic** + **`0.1 µF` ceramic capacitor** across `+Vo` and `-Vo` (long `+` leg of `470 µF` to `+Vo`, striped `-` leg to `-Vo`).
* **Critical Soldering Checks:**
  * Keep a **wide empty gap** under the middle of `HLK-3M05B` (no solder traces crossing from AC left to DC right).
  * Test with a multimeter that the output measures a steady **5.0V DC** before connecting your ESP32-C3 or Relay.

#### 2B. Plug-and-Play 5V & 3.3V Connections (F-F Dupont Jumpers)

![Connecting 5V Output to ESP32-C3 and 2-CH Relay](docs/esp_relay_5v_output_wiring.png)

* **Perfboard `+5V` (pin 1)** $\rightarrow$ **ESP32-C3 `5V`**
* **Perfboard `+5V` (pin 2)** $\rightarrow$ **Relay `JD-VCC`** *(powers the `5V` relay coils)*
* **Perfboard `G` (pin 1)** $\rightarrow$ **ESP32-C3 `G`**
* **Perfboard `G` (pin 2)** $\rightarrow$ **Relay `GND`**
* **ESP32-C3 `3.3`** $\rightarrow$ **Relay `VCC`** *(runs optocouplers at `3.3V` so `HIGH = 3.3V` turns the relay cleanly OFF)*

*(Note: Never plug a USB-C cable into your laptop while `HLK-3M05B` is connected to AC mains!)*

---

### Part 3: The Light and AC Mains Connection Part (`220–240V AC`)

![Light Bulb Wiring: BEFORE vs AFTER Inside Your Wall Switchboard](docs/light_bulb_before_after_wiring.png)

> **Older picture:** it shows the fuse on the power supply wire only. Put the `1A` fuse **first**, before `LIVE` splits, so it protects the relay and light too. Follow the [SSR wiring diagram](docs/ssr_stabilized_wiring.png).

> **Turn OFF the main circuit breaker** and verify with a neon tester that the wires are dead before starting Part 3.

1. **Wire & Connector Types:**
   * **Wire type:** **1.0 mm² (or 0.75 mm²) mains-rated FRLS/PVC copper house wire** (`250V–1100V`). **Never use Dupont jumper cables on any AC terminal.**
   * **Connectors:** Two **3-way WAGO 221 lever connectors** (or a **2-way plastic screw terminal block**) to split `LIVE` and `NEUTRAL` safely—avoid twisting bare wires with electrical tape.
2. **Fuse, Then Split `LIVE (L)` and Connect Relay Channel 1 Contacts:**
   * Connect house **`LIVE (L)`** $\rightarrow$ **Inline `1A` Fuse Holder** $\rightarrow$ the first 3-way WAGO connector, to split into two wires:
     * **Wire A** $\rightarrow$ Relay **`COM1`** (middle screw terminal of Channel 1).
     * **Wire B** $\rightarrow$ Perfboard left green terminal **`L`** (top screw).
   * Connect Relay **`NO1`** (top screw terminal of Channel 1) $\rightarrow$ **House Light Bulb Terminal 1** (`Switched Live`).
   * Leave Relay **`NC1`** and all of Channel 2 (**`NO2`**, **`COM2`**, **`NC2`**) **empty**.
3. **Split `NEUTRAL (N)`:**
   * Clamp house **`NEUTRAL (N)`** into the second 3-way WAGO connector to split into two wires:
     * **Wire A** $\rightarrow$ **Directly to House Light Bulb Terminal 2** (never touches the relay).
     * **Wire B** $\rightarrow$ Perfboard left green terminal **`N`** (bottom screw).
4. **No External Resistors Needed:**
   * Do **not** insert any resistors on the AC mains side or light bulb wires.

---

## 4. Firmware & Testing Reference

* **Sketch:** [home_relay/home_relay.ino](home_relay/home_relay.ino) (already configured & compiled for `GPIO 3` Relay 1, `ACTIVE_LOW = true`, and debounced `GPIO 4` manual wall switch toggle).
* **Board Settings (Arduino IDE / `arduino-cli`):**
  * **Board:** `ESP32C3 Dev Module` (`esp32:esp32:esp32c3`)
  * **USB CDC On Boot:** `Enabled` (`CDCOnBoot=cdc`)
  * **Partition Scheme:** `Huge APP (3MB No OTA/1MB SPIFFS)` (`PartitionScheme=huge_app`)
  * **Required Library:** `PubSubClient` (by Nick O'Leary)
* **Local Chrome Web Bluetooth + MQTT Tester:** [lumo_test.html](lumo_test.html)
* **MQTT Security Note:** Before permanent wall installation, update the `home/esp32/` topic prefix in `home_relay/home_relay.ino` to a unique secret prefix (or point to a private authenticated MQTT broker).

---

## 5. Pre-Power-On Safety Checklist

- [ ] Main breaker is OFF while wiring all AC connections.
- [ ] Yellow **`JD-VCC`–`VCC`** jumper cap on the 2-channel relay is **removed**.
- [ ] `1A` `250V` glass fuse is inside the red-cap fuse holder on the `LIVE (L)` line, **before** it splits to the relay and `HLK-3M05B`.
- [ ] Perfboard AC and DC sides have zero solder bridges between them and measure a clean `5.0V DC` on output before plugging in the ESP32-C3.
- [ ] Manual wall switch has **zero** AC mains wires connected to it (`GPIO 4` and `G` only).
- [ ] Every screw terminal (`COM1`, `NO1`, `L`, `N`, Bulb, Switch) is tight with no stray bare copper strands exposed.
- [ ] USB-C cable is **unplugged** from the ESP32-C3 before turning AC mains ON.
- [ ] All boards (`ESP32-C3`, `2-CH Relay`, `HLK-3M05B` perfboard, fuse holder, WAGO connectors) are secured inside an **insulated plastic enclosure** with AC wires kept clear of low-voltage Dupont jumpers.
