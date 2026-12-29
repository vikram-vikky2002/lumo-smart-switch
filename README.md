# Lumo smart switch

Control a normal light from your phone with an ESP32-C3 and a 5V solid state relay (SSR). The old wall switch keeps working, even without Wi-Fi.

> **Danger: 230V mains can kill.** Have an electrician do the AC wiring. Switch the breaker off and test before touching anything. The `1A` fuse goes first on the live wire, before it splits to the relay and the 5V supply.

## What's inside

| Folder or file | What it is |
|---|---|
| `home_relay/` | The ESP32-C3 firmware. **Use this one.** |
| `home_control_code/` | An earlier version of the firmware, kept for reference |
| `google-bridge/` | Small server for Google Home control (optional) |
| `SMART_SWITCH_GUIDE.md` / `.html` | Parts list, wiring and safety checklist |
| `docs/` | Wiring diagrams. Start with `ssr_stabilized_wiring.png` |
| `enclosure/` | 3D-printable box |
| `lumo_test.html` | Test page for Bluetooth and MQTT |

## Put in your own values

No real passwords are in this project. Fill in these placeholders:

| Where | Placeholders |
|---|---|
| Copy `home_relay/mqtt_secrets.example.h` to `home_relay/mqtt_secrets.h` | `YOUR_WIFI_NAME`, `YOUR_WIFI_PASSWORD`, `YOUR_MQTT_USERNAME`, `YOUR_MQTT_PASSWORD` |
| `home_relay/home_relay.ino` | `YOUR_BROKER_ADDRESS` |
| `lumo_test.html` | `YOUR_BROKER_ADDRESS` |
| Copy `google-bridge/.env.example` to `google-bridge/.env` | Broker address, MQTT login, bridge login and Google OAuth values |

`mqtt_secrets.h` and `.env` are in `.gitignore`, so Git will not upload them.

The certificate in `mqtt_secrets.example.h` is a public one (DigiCert Global Root G2), used by EMQX Cloud. Replace it if your broker uses another.

## Upload the firmware

1. Open `home_relay/home_relay.ino` in the Arduino IDE.
2. Install the `PubSubClient` library and the `esp32` boards package.
3. Choose **ESP32C3 Dev Module**, **USB CDC On Boot: Enabled** and **Partition Scheme: Huge APP**.
4. Relay signal is `GPIO 3` and the wall switch is `GPIO 4`.
5. If your SSR turns on with a HIGH signal, set `ACTIVE_LOW = false`.
6. Unplug the mains before connecting USB, then upload.
