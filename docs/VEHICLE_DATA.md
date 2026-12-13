# Vehicle data for OPIS

OPIS does not contain any vehicle data. To diagnose your car, you convert the vehicle projects of **your own
licensed** VW Group diagnostic installation into OPIS data packs, on your computer, and import them into the
app. Nothing is downloaded and nothing is sent anywhere.

## 1. Find the vehicle projects

In the installation's data folder they are under `MCD-Projects/VWMCD/`. There is one folder per vehicle line
(for example `VW37X` for Golf 7 / Tiguan 2 / Touran 2, `AU49X` for Audi A4 / A5 / Q5 B9). Each folder holds a
`PRNR-INFO.xml` that lists the vehicles it covers.

Copy the folders you need (or the whole `VWMCD` folder) to a computer with Python 3. The tools only read them.

## 2. Convert

```sh
cd tools/packs
python3 -I build_data.py /path/to/VWMCD /path/to/opis-data            # every vehicle line
python3 -I build_data.py /path/to/VWMCD /path/to/opis-data VW37X AU49X # only these
```

This writes one pack per vehicle line (`VW37X.json` and so on) plus `index.txt`. A line takes a minute or two.
Running it again rebuilds only the lines that changed (`--force` rebuilds them anyway).

Run it on the computer with the installation if you can: the English fault texts and the generic OBD-II code
texts come from the installation's text database (`DIDB/db`, next to `MCD-Projects`), which is found by itself.
If you copied the projects elsewhere, copy `DIDB/db` too and point to it with `OPIS_DIDB=/path/to/DIDB/db`.
Without it the packs still work, with some fault texts in German.

What goes into a pack:

* every control unit with its CAN addresses (11 and 29-bit), its Ethernet (DoIP) address, VW diagnostic address and name
* fault texts, and the layout of the fault environment data
* measured values, identification, output tests, basic settings and routines, adaptations and coding, each
  with the exact data layout of every ECU variant (the app reads the unit's variant and shows only its functions)
* for older units on VW TP 2.0: measuring blocks, decoded with the VW formulas

What is left out on purpose: anti-theft functions (immobilizer, keys, component protection), the odometer,
crash data, flashing and raw memory access, security access services, and online-only functions.

## 3. Import into the phone

Copy the output folder to the phone (USB, cloud drive, SD card). In OPIS open **More → Import vehicle data** and
choose that folder. When you connect to the car, OPIS reads the VIN and picks the matching vehicle line. You can
also pick it by hand.

## Security access (login codes)

Some adaptations need the control unit's login code, as listed for that job in the repair literature. Enter it
in the unit's **Coding** tab under *Security access*. It is sent only when the unit asks for it. A wrong code
counts as a failed attempt in the unit, so OPIS never retries on its own.
