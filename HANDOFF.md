# SplashShot handoff: everything you need to take over

Written Dec 2, 2026. The working code is on the **`wifi-mqtt`** branch of
https://github.com/IKnowUCantPvp/splashshot. The hardware wiring reference is the team's
`SplashShot_Project_Log.md`: pins, load cell colours, ULN2003 LED driver, launcher power.

---

## 1. Get set up (about 15 min)

```bash
git clone https://github.com/IKnowUCantPvp/splashshot.git
cd splashshot
git checkout wifi-mqtt
```

**Arduino tools**, either one:
- **Arduino IDE:** install the *Arduino UNO R4 Boards* package from Boards Manager. Then install these
  from Library Manager: **HX711 Arduino Library** (by Bogdan Necula, *not* Rob Tillaart's "HX711"),
  **ArduinoMqttClient** and **Servo**.
- **arduino-cli (Mac):**
  ```bash
  brew install arduino-cli
  arduino-cli core install arduino:renesas_uno
  arduino-cli lib install "HX711 Arduino Library" "ArduinoMqttClient" "Servo"
  ```
  On Apple Silicon also run `softwareupdate --install-rosetta --agree-to-license`.

**Wi-Fi password:** get it from Nathan privately. It is **not** in the repo, because Penn asks
that it not be posted publicly and this repo is public. Put it in **both** of these files, on the
`WIFI_PASS_1` line:
- `tray_wifi/arduino_secrets.h`
- `launcher_wifi/arduino_secrets.h`

Then stop git from ever committing those two files:
```bash
git update-index --skip-worktree tray_wifi/arduino_secrets.h launcher_wifi/arduino_secrets.h
```

---

## 2. How it fits together

```
 Tray A (cups 1-3) ─┐
 Tray B (cups 4-6) ─┼─► AirPennNet-Device ─► internet ─► broker.hivemq.com ◄─ app (any browser, any network)
 Launcher          ─┘                                     (free public MQTT)
```

- All three boards are **Arduino UNO R4 WiFi**. Each joins Wi-Fi by itself on power-up and
  connects **out** to a free public MQTT broker. The app does the same.
- Nothing connects directly to a board. That matters because AirPennNet-Device doesn't let
  devices see each other.
- Everything lives under the topic **`splashshot/t01-3ec2e5`**. That string is `TOPIC_ROOT` in
  both `arduino_secrets.h` files, and it's the **Topic** on the app's Setup tab. They must match.
- **The app is the scorekeeper.** A tray says "cup 4 hit". The app scores it and sends back which
  cups should be green. If no app is open for 10 s, the trays light their own LEDs (old local mode).
- USB is only needed to upload code or read the Serial Monitor. After that the boards run on
  their power banks.

| Folder | Goes on | Notes |
|---|---|---|
| `tray_wifi/` | **both** tray boards | Board B is set to cups 4-6 (`n4`, saved in EEPROM, already done) |
| `launcher_wifi/` | launcher | Turret, flywheels, pusher servo on D11 |
| `mac_address/` | any new board, once | Prints its MAC for Penn registration |
| `app/index.html` | open in Chrome | Double-click it; no server needed |
| `app/sim.html` | open in a 2nd tab | Fake boards, for testing the app with no hardware |

`net.h` and `arduino_secrets.h` are **copied** into both firmware folders, because Arduino needs
each sketch's files in its own folder. Change one, copy it to the other.

---

## 3. Wi-Fi (AirPennNet-Device)

| Board | MAC (registered) | USB serial number |
|---|---|---|
| Tray A, cups 1-3 | `90:70:69:26:24:88` | `9070692624882` |
| Tray B, cups 4-6 | `90:70:69:25:6C:60` | `907069256C602` |
| Launcher | `F4:12:FA:9C:96:CC` | `F412FA9C96CC2` |

- All three are registered on https://device.upenn.edu under **Nathan's PennKey**, valid until
  Dec 1, 2030. You can't edit them from your account. That's fine, they just work.
- **Adding or replacing a board:** register its MAC under your own PennKey at device.upenn.edu, with
  colons, not dashes. The password is shown behind the "?" next to *How do I connect my device?*.
  It can take about 15-30 min to start working. Shortcut: a board's USB serial number (Arduino IDE →
  Tools → Get Board Info, or `arduino-cli board list`) is its MAC plus one extra digit. To be sure,
  upload `mac_address/`.
- **Backup network:** put a phone hotspot in `WIFI_SSID_2` / `WIFI_PASS_2`. The boards try Penn
  first, then the hotspot. On iPhone turn on **Maximize Compatibility**, because the R4 is 2.4 GHz only.
- Signal in the lab is weak (-76 to -88 dBm) but holds. If a board keeps dropping, move it.
- The Serial Monitor shows `Wi-Fi: connected ... IP ...` then `MQTT: connected`. Tray boards
  print at **9600** baud, the launcher at **115200**.

---

## 4. Uploading

**Arduino IDE:** open the `.ino`, choose *Arduino UNO R4 WiFi* and its port, then Upload.

**arduino-cli:** find the port with `arduino-cli board list`. The serial numbers above tell you
which board is which. Then, for example:
```bash
arduino-cli compile -b arduino:renesas_uno:unor4wifi -u -p /dev/cu.usbmodem907069256C602 tray_wifi
```

Uploading doesn't erase saved settings (thresholds, `n4`, launcher limits). They live in EEPROM.

---

## 5. Where things stand (Dec 2)

### Tray: working
- All 6 load cells are found and quiet. Thresholds were set from real ball tests and are saved on
  the boards. All 6 count **rises only** (`t<cup> <thr> +`):

  | Cup | Puck | Ball adds | Threshold |
  |---|---|---|---|
  | 1 | Grey | about +1,200 | 500 |
  | 2 | Blue | +600 to +900 | 350 |
  | 3 | Purple | about +1,190 | 600 |
  | 4 | White | about +1,160 | 580 |
  | 5 | Green | about +1,470 | 730 |
  | 6 | Yellow | about +1,100 | 550 |

- **Blue was noisy** (±1,000) until its HX711's VCC was moved onto the same 5V as the other five.
  If a cup gets noisy, check its HX711 power first.
- **Tray B's 5V powers all six HX711s.** If Tray B loses power, Tray A's cups show "stopped answering".
  Fix with **Tray → Re-find load cells**.
- **Mechanical, still worth checking:** Grey and Yellow were touching, and a ball on Grey moved Yellow.
  Green sticks about +450 high after a ball. Pucks must not touch each other, the lid or the walls,
  and no wire may press on them.
- After testing, press **Start game**. It clears the greens and re-zeroes. Zero tray only re-zeroes.

### Launcher: partly done
- **Turret:** works. Stepping runs on a hardware timer, about 9°/s, 4 ms per step. `v 3000` is faster;
  if it buzzes or skips, go back to `v 4000`. Before each session: jog straight at the tray, then
  **Set this as 0°**.
- **Flywheels: the main open problem.** Even the lowest speed the ESCs can run is too fast. Motor 1
  starts turning at speed 2.1, just above off, and it's already fast. That's a limit of sensorless
  brushless ESCs, not the code. Options, best first:
  1. **Lower the motor voltage.** 12 V → 9 V is about 25% slower, 7.4 V about 40%. Use the PD trigger
     board set to 9 V, or a buck converter.
  2. **Pulse mode:** app → Flywheels → Step 3 → Pulse, then try 30-40% on-time.
  3. Swap the 2200 KV motor for a second 1000 KV, or use a steeper launch angle.
- **Speed sensors** (IR, D2/D3) aren't mounted yet. RPM reads 0 and Hold RPM won't work until they are.
- **Pusher servo** (D11): code is done but untested. Set rest/push angles on the Launcher tab.
- **Auto mode:** needs real numbers on the Calibrate tab. Measure launcher → nearest cup and the cup
  spacing (the defaults of 150 cm and 10 cm are guesses). Then test-shoot each cup and press
  **Use current aim**.

### App tabs
Game (score, cup map, Start game, Zero, Manual/Auto) · Launcher (arrows, go-to-angle, fire) ·
Flywheels (find slowest, one-motor-at-a-time speed finder, steady/pulse/hold) · Calibrate (per-cup aim) ·
Tray (thresholds, Ball cal, LED check, re-find) · **Debug** (live 10/s weight graph and raw values per
cup, the best tool for any load-cell problem) · Log · Setup (broker, topic, each board's MAC/IP/signal).

---

## 6. Command reference

Type these in the Serial Monitor, or send them from the app (Launcher tab → Advanced).
Several launcher commands can go in one line, separated by `;`.

**Tray** (both boards get the same commands from the app; cup numbers are 1-6):

| Command | Does |
|---|---|
| `r` | new game: clear hits, re-zero |
| `z` / `z2` | re-zero all / just cup 2 |
| `t2 400 +` | cup 2 threshold 400, count rises only (`-` = drops only, none = keep) |
| `b2` | ball calibration for cup 2 (sets threshold and direction) |
| `c2` | swap cup 2's LED colours |
| `h2 1` / `h2 0` | mark cup 2 hit / not hit |
| `i` | LED check |
| `d` | re-find load cells |
| `w` | watch live numbers (Serial only) |
| `n4` | make this board cups 4-6 (restarts itself) |
| `s`, `?`, `m` | status, help, print MAC |

**Launcher:**

| Command | Does |
|---|---|
| `a 10`, `j 2`, `h`, `z` | aim to 10°, jog 2°, go to 0°, set here as 0° |
| `m1 1050`, `m2 1050`, `b 1050` | wheel 1 / 2 / both steady (1000 = off, 2000 = full) |
| `p1 40`, `pb 40` | pulse at 40% on-time |
| `t1 1500`, `tb 1500` | hold RPM (needs speed sensors) |
| `r1 1021`, `c1 1300` | slowest reliable value / safety cap (saved) |
| `off` | wheels off |
| `fire` | push one ball |
| `shoot 8 2500 1` | aim to 8°, wait until the wheels have spun 2.5 s, fire, then stop the wheels |
| `servo 20 110 350` | pusher rest°, push°, push time ms (saved) |
| `v 4000`, `l 25`, `f` | step delay µs, turret limit°, flip turret direction (saved) |
| `x` | STOP everything |

**MQTT topics** (all under `splashshot/t01-3ec2e5/`): `tray/cmd`, `tray/leds`, `tray/A|B/state`,
`tray/A|B/event`, `tray/A|B/log`, `tray/A|B/live`, `launcher/cmd`, `launcher/state`,
`launcher/event`, `launcher/log`, `app/hb`, `app/game`, `app/cal`.

---

## 7. Heads-up

- **The topic is public.** It's in this repo, and the broker is open, so anyone who opens the app
  from GitHub can control the launcher, including the flywheels. Before a public demo, change
  `TOPIC_ROOT` to a new random string in both `arduino_secrets.h` files, re-upload all 3 boards, and
  enter the same string on the app's Setup tab.
- The launcher stops its wheels if the app that started them goes quiet for 10 s.
- The older single-board version (`tray/`, `web/`, `tools/`) is kept for reference only. Don't use it.
