<p align="center">
  <img src="assets/opis-banner.png" alt="OPIS" width="100%">
</p>

<h1 align="center">OPIS for Android</h1>

<p align="center">
  <b>Open, right-to-repair diagnostics for VW Group cars, on your phone.</b><br>
  Volkswagen, Audi, Škoda, SEAT, CUPRA and VW commercial vehicles, over a Tactrix OpenPort 2.0, an ELM327 / vLinker or
  Ethernet (DoIP).
</p>

<p align="center">
  <a href="https://github.com/brstic/opis-android/releases/latest"><b>⬇ Download the app (APK)</b></a> ·
  <a href="docs/VEHICLE_DATA.md"><b>📖 First time? Build your vehicle data, step by step</b></a>
</p>

<p align="center">
  <img alt="platform" src="https://img.shields.io/badge/Android-8.0%2B-3DDC84">
  <img alt="adapter" src="https://img.shields.io/badge/adapter-OpenPort%202.0%20·%20ELM327%20·%20vLinker%20·%20DoIP-00D4E6">
  <img alt="license" src="https://img.shields.io/badge/license-MIT-5BC8FF">
  <img alt="status" src="https://img.shields.io/badge/status-development%20preview-F5A524">
</p>

---

> **Development preview.** Everything below runs and is tested against simulated cars built from real vehicle data,
> but OPIS has **not been tried on a real VW Group car yet**. The diagnostic engine underneath is the one from
> [OWIS](https://github.com/brstic/owis-android), which has. Please report back (see [Reporting a problem](#reporting-a-problem)).

## Screenshots

<p align="center">
  <img src="docs/screenshots/home.png" width="24%" alt="Home">
  <img src="docs/screenshots/check.png" width="24%" alt="Check">
  <img src="docs/screenshots/fault.png" width="24%" alt="Fault detail">
  <img src="docs/screenshots/live.png" width="24%" alt="Live data">
</p>
<p align="center">
  <img src="docs/screenshots/coding.png" width="24%" alt="Coding">
  <img src="docs/screenshots/emissions.png" width="24%" alt="Emissions (OBD-II)">
  <img src="docs/screenshots/service.png" width="24%" alt="Guided jobs">
  <img src="docs/screenshots/connect.png" width="24%" alt="Connect">
</p>

<p align="center"><sub>Home · check of every control unit · a fault with what was recorded when it happened · live data ·
coding, setting by setting · emissions (readiness, codes) · guided service jobs · choosing the adapter.
A real phone (Moto G60, Android 12) in demo mode: a simulated car with a made-up VIN.</sub></p>

## Quick start

1. **Get the app**: download `opis-android-<version>.apk` from the
   [latest release](https://github.com/brstic/opis-android/releases/latest) on an Android 8+ phone and open it
   (allow *Install unknown apps* for your browser or file manager when Android asks).
2. **Build your vehicle data** once on a computer, from your own licensed diagnostic installation, and import it:
   **[step-by-step guide](docs/VEHICLE_DATA.md)**.
3. **Connect the adapter** (see [Adapters](#adapters)): tap *Not connected* at the top and pick it.
4. Ignition on: OPIS reads the VIN, picks the vehicle line, and you can **check the car**, clear faults, watch live
   data, code a unit or run a service job. No adapter yet? Tap *Not connected* ▸ **Try demo mode**: everything runs
   against a simulated car.

## What it does

| | |
|---|---|
| **Check the car** | every control unit with its faults, what was recorded when each fault happened (mileage, date, counters) and snapshot values, plus the emission check; HTML and text report you can share |
| **Faults** | read and clear per unit or for the whole car; UDS codes as `P0301 00`, older units as 5-digit VW codes |
| **Live data** | measured values of each unit, several at a time, with graphs and CSV export; VW measuring blocks on older (TP 2.0) units |
| **Output tests** | switch actuators on and hand control back to the unit |
| **Basic settings and routines** | started and followed until the unit reports the end, with unmet conditions listed |
| **Adaptations and coding** | the current value first, then written and read back; long coding field by field (switches, choices, numbers, text such as a battery serial number), or the whole coding at once with a preview of what changes; security access with the unit's login code |
| **Guided jobs** | service reset, parking brake service position, brake bleeding, steering angle sensor, headlight aim, gearbox, windows, sunroof, particulate filter, parts replaced (lambda sensor, turbocharger, EGR valve, glow plugs, SCR), A/C compressor run-in, battery replacement, transport mode, as far as the car's data has them |
| **Coding backup** | the coding of every unit in one file; compare it with the car later and put any coding back |
| **Gateway installation list** | which units the gateway is coded for; a unit that is coded but does not answer shows up in the check |
| **Online authorization (SFD)** | for units that take coding only after the manufacturer's online unlock: OPIS hands the unit's challenge to **your own** account and gives the unit the token you get back ([docs/SFD.md](docs/SFD.md)). OPIS never makes or keeps tokens |
| **Emissions (OBD-II)** | the public SAE J1979 functions: warning lamp, readiness monitors, stored / pending / permanent codes, freeze frame, VIN / calibration IDs / CVN, standard live values, clearing |
| **Identification** | part numbers, software and hardware versions, data variant |
| **Vehicle detection** | from the VIN (model code), or from the units' part numbers |
| **Record and replay** | record a session with the car and play it back later without the car |

## Vehicle lines

As many as your installation has. A full installation gives about **87 vehicle lines**:

| Brand | Lines | For example |
|---|---|---|
| **Volkswagen** | 35 | Polo, Golf 5 / 7 / 8, Jetta, Passat B8 / B9, Arteon, T-Roc, Tiguan, Touareg, Atlas, ID.3 / ID.4 / ID.7 |
| **Audi** | 14 | A1, A3 8V / 8Y, A4 / A5 B9, A5 / A6 (new generation), Q2, Q3, Q4 / Q6 e-tron |
| **Škoda** | 13 | Fabia, Scala / Kamiq, Octavia III / IV, Superb III / IV, Karoq, Kodiaq, Enyaq, Elroq |
| **SEAT / CUPRA** | 9 | Ibiza / Arona, Leon, Ateca, Tarraco, Formentor, Born, Tavascan, Terramar |
| **VW Commercial Vehicles** | 9 | Caddy 5, T6 / T6.1, T7 Multivan, Crafter / e-Crafter, ID. Buzz |
| **Bentley, Lamborghini, Bugatti, MAN** | 7 | Bentayga, Continental, Flying Spur, Urus, Huracán, Aventador, Chiron, TGE |

**Older and newer cars.** Units on VW TP 2.0 (most VW Group cars until about 2013) are reached through the
OpenPort 2.0. Newer lines (Golf 8, ID. models, Audi A3 8Y, Enyaq …) put many units on 29-bit CAN addresses, which
every adapter handles, and some units only on Ethernet: connect with DoIP to reach those. After a check, OPIS lists
the units the chosen adapter cannot reach, and why.

## Adapters

| Adapter | Link | Reaches |
|---|---|---|
| **Tactrix OpenPort 2.0** | USB-OTG cable | everything on CAN, including the units behind the gateway on older cars (VW TP 2.0) |
| **vLinker** (Vgate), **OBDLink** (STN chip) | USB, Bluetooth (classic or BLE), Wi-Fi | the diagnostic CAN (11 and 29-bit) and the K-line; long requests (some coding, service resets) |
| plain **ELM327** | USB, Bluetooth (classic or BLE), Wi-Fi | the diagnostic CAN and the K-line; requests up to 7 bytes, the app says when one is longer |
| **Ethernet (DoIP, ISO 13400)** | ENET cable + USB Ethernet adapter, or a Wi-Fi bridge | every unit through the gateway on the newer cars; the car is found on the network by itself |

If the adapter answers but sees no car (`CAN ERROR`: not plugged in, or ignition off) the app says so. Ignition on,
engine off, and a battery charger for long jobs.

## How it works

```
  Jetpack Compose UI  (Kotlin)
          │
   MainViewModel ──► Native (JNI)  ──►  libopis.so
          │                               │  engine/*.h   scan, jobs, coding, SFD, OBD-II, ISO-TP, TP 2.0
          │                               │  op2_bus.h    OpenPort 2.0: raw CAN frames
          │                               │  elm_bus.h    ELM327 / STN: AT commands
          │                               │  doip_bus.h   DoIP: routing activation, diagnostic messages
   Op2Usb   ◄─── USB bulk ────────────────┤
   ElmLinks ◄─── USB-serial · Bluetooth SPP / BLE · Wi-Fi TCP
   DoipLink ◄─── TCP 13400 (+ UDP vehicle identification)
          │
   adapter / cable → diagnostic socket → car
```

- **`app/src/main/cpp/engine/`**: the portable diagnostic engine (C++17, no dependencies): transports (ISO-TP over
  11/29-bit CAN, VW TP 2.0, DoIP), UDS and KWP 2000, data pack decoding, fault scan, functions and guided jobs,
  coding, security access, online authorization, OBD-II, and a simulated car for tests and demo mode.
- **`app/src/main/cpp/op2lib/`**: the vendored [roffe/libj2534_openport2](https://github.com/roffe/libj2534_openport2)
  library (Apache-2.0), with only its byte I/O replaced by Android USB bulk transfers.
- **`app/src/main/java/com/opis/diag/`**: the Android app (Kotlin, Jetpack Compose); `usb/` holds the adapter links.
- **`tools/packs/`**: converts the vehicle projects of your diagnostic installation into OPIS data packs.
- **`tools/engine_test/`**, **`tools/elm-sim/`**: engine tests, and an ELM327 / DoIP emulator in front of the simulated car.

## Vehicle data

The app **ships no manufacturer data**. You build it once on a computer from **your own licensed** VW Group diagnostic
installation (Python 3, a minute or two per vehicle line), copy it to the phone and tap **Import data folder**.

> ### 📖 [Step-by-step guide: build your vehicle data](docs/VEHICLE_DATA.md)

```sh
cd tools/packs
python3 -I build_data.py <installation>/MCD-Projects/VWMCD <output folder>             # every vehicle line
python3 -I build_data.py <installation>/MCD-Projects/VWMCD <output folder> VW37X AU49X # only these
```

Without data, the app explains what to add; in the meantime demo mode shows every screen.

## Build

Ready-made APKs are on the [releases page](https://github.com/brstic/opis-android/releases). To build it yourself you
need Android Studio (or the command-line tools) with **JDK 17**, **NDK 27** and **CMake 3.22**.

```sh
./gradlew :app:assembleDebug        # app/build/outputs/apk/debug/app-debug.apk
adb install -r app/build/outputs/apk/debug/app-debug.apk
./gradlew :app:assembleRelease      # signed when a keystore.properties (storeFile, storePassword, keyAlias,
                                    # keyPassword) sits next to settings.gradle.kts; never commit it
```

Tests, on the computer, without a car or an adapter:

```sh
tools/engine_test/run.sh                      # demo car + demo data -> "ALL ENGINE TESTS PASSED"
tools/engine_test/run_pack.sh <packs>/*.json  # your own packs: every guided job (CAN and DoIP), coding backup /
                                              # restore, online authorization -> "ALL PACK TESTS PASSED"
tools/elm-sim/run.sh 35000 --stn              # a Wi-Fi ELM327 on your computer; add --pack <pack.json> for that car
tools/elm-sim/run.sh --doip --pack <pack>     # the car's DoIP gateway on port 13400 (found by the app's search)
tools/run-engine-tests.sh                     # the engine tests on a phone connected with adb
tools/op2-cli/build.sh && ./op2-cli /dev/cu.usbmodemXXXX ident   # a real OpenPort 2.0 from a computer: VIN, main units
```

## What is verified

- **Engine tests** (`tools/engine_test/run.sh`): scan, fault and environment decode, live data, output tests,
  routines, coding writes with security access, guided jobs, VW TP 2.0, K-line, the ELM327 path through an emulator
  (STN and a cheap clone), DoIP framing and a DoIP scan, OBD-II, record and replay. All against the simulated car,
  on the computer and, built with the NDK, on the phone itself (`tools/run-engine-tests.sh`).
- **Every vehicle line of a full installation** (87 packs, `tools/engine_test/run_pack.sh`): a simulated car is
  built from each pack and every guided job is run against it (about 1500 jobs), over CAN and, where the line has it, over
  DoIP; coding backup, compare and restore, text fields and whole-coding writes, and online authorization with a
  simulated token.
- **On a phone** (Moto G60, Android 12): connect, VIN detection, check of the car, faults, live data, coding,
  guided jobs, emissions and the online-authorization panel, through the ELM327 emulator over Wi-Fi with cars built
  from real packs (Golf 7, Audi A5 / A6). Over DoIP the app found the simulated car by its vehicle identification
  answer, and 43 of 44 units answered the check in under a minute.
- **Not yet verified on a car**: everything. The engine underneath was tested on a real car over a vLinker and an
  OpenPort 2.0 as part of OWIS, but no VW Group car has been diagnosed with OPIS yet. Recorded sessions from real
  cars are the most useful contribution right now.

## Safety and scope

- **Confirmations** before anything that moves, bleeds, lifts or writes, with a plain-language note of the hazard.
- **Coding is read back** after every write, and a coding of the wrong length for the fitted unit is never written.
- **Login codes are never guessed.** A code is sent only when the unit asks and you entered it; a rejected code is
  never retried (a wrong code costs one of the unit's attempts).
- **Not offered, on purpose:** anti-theft (immobilizer, keys, component protection), the odometer, crash data,
  flashing, raw memory access. Online authorization is only the car side: the authorization itself stays with the
  manufacturer and your account.
- **Privacy:** nothing leaves the phone unless you share it; reports can hide the VIN (**More ▸ Hide the VIN in reports**).

## Reporting a problem

Open an [issue](https://github.com/brstic/opis-android/issues) with the car, the adapter and what you tapped, and
attach the session (**More ▸ Share logs & recordings**; hide the VIN first). A recorded session can be replayed
without the car, which is how most bugs get fixed.

## Credits

- Diagnostic engine: shared with [OWIS](https://github.com/brstic/owis-android) (MIT).
- OpenPort 2.0 J2534 library: [roffe/libj2534_openport2](https://github.com/roffe/libj2534_openport2) (Apache-2.0),
  vendored under `app/src/main/cpp/op2lib/` with its `LICENSE` and `NOTICE`.
- USB-serial drivers for ELM327 / vLinker: [mik3y/usb-serial-for-android](https://github.com/mik3y/usb-serial-for-android) (MIT).
- Banner lettering: [Montserrat](https://github.com/JulietaUla/Montserrat), SIL Open Font License 1.1.

---

Not affiliated with, endorsed by or connected to Volkswagen AG or any of its brands. Brand and model names only
describe which vehicles the software works with. Use at your own risk and follow the workshop manual.
MIT license (the vendored OpenPort 2.0 library is Apache-2.0).
