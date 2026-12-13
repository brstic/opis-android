#!/usr/bin/env python3
"""Writes the demo data pack (app/src/main/assets/demo/DEMO.json): a made-up VW Group car that matches the
simulator in app/src/main/cpp/engine/sim.h. Nothing in it comes from a manufacturer: names, identifiers and
values are invented so that demo mode and the engine tests can exercise every kind of function.

Usage: python3 make_demo_pack.py [out.json]"""
import os, sys, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from build_pack import Pack

pk = Pack()
U = lambda bits, unit=None, num=(0, 1), den=1, base="uint": {"type": "simple", "base": base, "bits": bits, "compu": "linear",
        "scales": [{"num": list(num), "den": den}], "unit": unit, "lentype": "standard", "msb_first": True}
TT = lambda bits, table: {"type": "simple", "base": "uint", "bits": bits, "compu": "texttable", "lentype": "standard", "msb_first": True,
        "scales": [{"lo": k, "hi": k, "text": t} for k, t in table]}
ASC = lambda n: {"type": "simple", "base": "ascii", "bits": 8 * n, "compu": "identical", "lentype": "standard", "msb_first": True}
BYTES = lambda n: {"type": "simple", "base": "bytes", "bits": 8 * n, "compu": "identical", "lentype": "standard", "msb_first": True}
ASCV = {"type": "simple", "base": "ascii", "bits": 0, "compu": "identical", "lentype": "minmax", "msb_first": True}
BYTESV = {"type": "simple", "base": "bytes", "bits": 0, "compu": "identical", "lentype": "minmax", "msb_first": True}
ROUTINE = TT(8, [(0, "Not started"), (1, "Running"), (2, "Finished"), (3, "Stopped"), (4, "Aborted")])
ONOFF = TT(8, [(0, "Off"), (1, "On")])

# Long coding as the unit data describes it: named bit groups with their meanings, next to the raw bytes
CODED = TT(1, [(0, "not coded"), (1, "coded")])
CODING = {"type": "struct", "fields": [
    {"ln": "Coding Value Textual", "byte": 0, "bit": 0, "dop": {"type": "struct", "fields": [
        {"ln": "Start-stop display", "byte": 0, "bit": 0, "bits": 1, "dop": CODED},
        {"ln": "reserved 1", "byte": 0, "bit": 1, "bits": 1, "const": 0},
        {"ln": "Seat belt warning", "byte": 0, "bit": 2, "bits": 3, "dop": TT(3, [(0, "off"), (1, "driver"), (2, "driver and passenger"), (3, "all seats")])},
        {"ln": "Distance unit", "byte": 1, "bit": 0, "bits": 1, "dop": TT(1, [(0, "km"), (1, "miles")])},
        {"ln": "Lap timer", "byte": 1, "bit": 3, "bits": 1, "dop": CODED},
        {"ln": "Country", "byte": 3, "bit": 0, "bits": 8, "dop": TT(8, [(0x34, "Europe"), (0x10, "North America"), (0x20, "China")])},
        {"ln": "Fuel tank size", "byte": 4, "bit": 0, "bits": 8, "dop": U(8, "l")}]}},
    {"ln": "Coding Value RAW", "byte": 0, "bit": 0, "dop": {"type": "struct", "fields": [
        {"ln": "Raw Data", "byte": 0, "bit": 0, "bits": 48, "dop": BYTES(6)}]}}]}


def C(byte, val, bits=8, name=None): return {"name": name or "const", "byte": byte, "bit": 0, "bits": bits, "const": val}
def V(byte, name, dop): return {"text": name, "byte": byte, "bit": 0, "dop": dop}

S_DEF, S_EXT, S_SEC = 1, 2, 0x100

def read(name, did, fields, cat="L", var=None):
    rs = [C(0, 0x62), C(1, did, 16)]
    if len(fields) == 1: rs.append(V(3, name if fields[0][0] is None else fields[0][0], fields[0][1]))
    else:
        b = 3
        for fn, d in fields:
            rs.append(V(b, fn, d)); b += max(1, d.get("bits", 8) // 8)
    return [name, cat, "", S_DEF | S_EXT, [C(0, 0x22), C(1, did, 16)], rs, var]

def write(name, did, field, dop, secured=True, var=None):
    return [name, "W", "", S_EXT | (S_SEC if secured else 0), [C(0, 0x2E), C(1, did, 16), V(3, field, dop)], [C(0, 0x6E), C(1, did, 16)], var]

def routine(name, rid, sess=S_EXT):
    st = lambda sub: [C(0, 0x71), C(1, sub), C(2, rid, 16), V(4, "Routine status", ROUTINE)]
    return [[name + " Start Routine", "R", "", sess, [C(0, 0x31), C(1, 1), C(2, rid, 16)], st(1), None],
            [name + " Stop Routine", "R", "", sess, [C(0, 0x31), C(1, 2), C(2, rid, 16)], st(2), None],
            [name + " Request Routine Results", "R", "", sess, [C(0, 0x31), C(1, 3), C(2, rid, 16)], st(3), None]]

def iotest(name, ioid):
    return [[name + " Short Term Adjustment", "A", "", S_EXT, [C(0, 0x2F), C(1, ioid, 16), C(3, 3), V(4, "State", ONOFF)],
             [C(0, 0x6F), C(1, ioid, 16), C(3, 3), V(4, "State", ONOFF)], None],
            [name + " Return Control To ECU", "A", "", S_EXT, [C(0, 0x2F), C(1, ioid, 16), C(3, 0)], [C(0, 0x6F), C(1, ioid, 16), C(3, 0)], None]]

def ident():
    return [read("Spare part number", 0xF187, [(None, ASCV)], "I"), read("Software version", 0xF189, [(None, ASCV)], "I"),
            read("Hardware part number", 0xF191, [(None, ASCV)], "I"), read("System name", 0xF197, [(None, ASCV)], "I"),
            read("Data variant", 0xF19E, [(None, ASCV)], "I"), read("Data variant version", 0xF1A2, [(None, ASCV)], "I")]

def mb(g):     # VW KWP 2000 measuring block: decoded by the engine with the VW formulas (sem "VWMB")
    return ["Measuring block %03d" % g, "L", "VWMB", 1, [C(0, 0x21), C(1, g)], [C(0, 0x61), C(1, g)], None]

ENV = ["Fault environment data", "E", "ENVREAD", 1, [C(0, 0x19), C(1, 0x06)],
       [C(0, 0x59), C(1, 0x06), V(6, "Priority", U(8)), V(7, "Frequency counter", U(8)), V(8, "Unlearning counter", U(8)),
        V(9, "Mileage", U(24, "km")), V(12, "Year", U(8)), V(13, "Month", U(8)), V(14, "Day", U(8)),
        V(15, "Hour", U(8)), V(16, "Minute", U(8)), V(17, "Second", U(8))], None]

def unit(key, name, addr, ids, svcs, dtcs, vars=None, sk=None, link=0, proto=1, login=None):
    m = {"k": key, "n": pk.S(name), "a": addr, "ids": ids, "p": proto, "svc": [], "dtc": []}
    if vars: m["vars"] = vars
    if sk: m["sk"] = sk; m["sa"] = [3, 4]
    if link: m["link"] = link
    if login: m["login"] = login     # [[var, func, code, algo, note], ...]; a known additive login from the literature
    for s in svcs:
        e = [pk.S(s[0]), s[1], s[2], s[3], pk.params(s[4]), pk.params(s[5])]
        if s[6] is not None: e.append(s[6])
        m["svc"].append(e)
    for code, bits, text in dtcs: m["dtc"].append([code, bits, pk.S(text)])
    return m

mods = [
    unit("DEMO_Engine", "Engine electronics", 0x01, [[0x7E0, 0x7E8]],
         ident() + [read("Engine speed", 0xF40C, [(None, U(16, "rpm", den=4))]),
                    read("Coolant temperature", 0xF405, [(None, U(8, "°C", num=(-40, 1)))]),
                    read("Battery voltage", 0x1001, [(None, U(8, "V", den=10))]),
                    read("Intake air temperature", 0x1002, [(None, U(8, "°C", num=(-40, 1)))])]
         + iotest("Radiator fan", 0x1003) + routine("Throttle valve adaptation", 0x0215, S_DEF | S_EXT) + [ENV],
         [(0x030100, 24, "Cylinder 1: misfire detected"), (0x030000, 24, "Random / multiple cylinder misfire detected"),
          (0x017100, 24, "Mixture too lean (bank 1)"), (0x042000, 24, "Catalytic converter efficiency too low (bank 1)")]),
    unit("DEMO_Brake", "Brake electronics", 0x03, [[0x713, 0x77D]],
         ident() + [read("Wheel speed front left", 0x2001, [(None, U(16, "km/h", den=100))]),
                    read("Wheel speed front right", 0x2002, [(None, U(16, "km/h", den=100))]),
                    read("Wheel speed rear left", 0x2003, [(None, U(16, "km/h", den=100))]),
                    read("Wheel speed rear right", 0x2004, [(None, U(16, "km/h", den=100))])]
         + [read("Tyre circumference adaptation", 0x0620, [(None, U(16, "mm"))], "C"),
            write("Tyre circumference adaptation", 0x0620, "Tyre circumference adaptation", U(16, "mm"))]
         + routine("Brake system bleeding", 0x0310) + [ENV],
         [(0x500100, 24, "Wheel speed sensor front left: implausible signal")],
         login=[[-1, -1, 20103, -1, pk.S("Tyre circumference adaptation")]]),
    unit("DEMO_BCM", "Central electrics", 0x09, [[0x70E, 0x778]],
         ident() + [read("Coming home duration", 0x0601, [(None, U(8, "s"))], "C"),
                    write("Coming home duration", 0x0601, "Coming home duration", U(8, "s"))]
         + iotest("Horn", 0x0710) + iotest("Hazard warning lights", 0x0711) + [ENV], [], sk="DEMO_SA4"),
    unit("DEMO_Dash", "Instruments", 0x17, [[0x714, 0x77E]],
         ident() + [read("Vehicle identification number", 0xF190, [(None, ASC(17))], "I"),
                    read("Mileage", 0x0101, [(None, U(24, "km"))]),
                    read("Fuel level", 0x0102, [(None, U(8, "l"))], var=[0]),                    # variant 001: one byte, litres
                    read("Fuel level", 0x0102, [(None, U(16, "l", den=10))], var=[1]),           # variant 002: two bytes, 0.1 l
                    read("Service due in", 0x0103, [(None, U(16, "km"))]),
                    read("Coding", 0x0600, [(None, CODING)], "C"),
                    write("Coding", 0x0600, "Coding", BYTES(6))]
         + routine("Reset service interval", 0x0450) + [ENV], [], vars=["EV_DEMODash_001", "EV_DEMODash_002"], sk="DEMO_SA4"),
    unit("DEMO_Gateway", "Gateway", 0x19, [[0x710, 0x77A]],
         ident() + [read("Vehicle identification number", 0xF190, [(None, ASC(17))], "I"),
                    read("Installation list", 0x2A2A, [(None, BYTESV)], "C")] + [ENV],
         [(0xD12300, 24, "Data bus: received error message")]),
    unit("DEMO_Airbag", "Airbag", 0x15, [[0x715, 0x77F]], ident() + [ENV],
         [(0x900100, 24, "Driver airbag igniter: resistance too high")]),
    unit("DEMO_Steering", "Power steering", 0x44, [[0x712, 0x77C]],
         ident() + routine("Steering angle sensor basic setting", 0x0412) + [ENV], []),
    unit("DEMO_Comfort", "Comfort system", 0x46, [[0x46, 0]], [mb(g) for g in range(1, 4)], [], link=2, proto=2),     # fault text from the shared VW table (kdtc)
]

import build_pack
jobs = build_pack.find_jobs(pk, mods)            # the same job finder as for real data
pack = {"v": 1, "platform": "DEMO", "title": "Demo car (simulated)", "lang": "en", "vin": ["AU"], "pn": ["OPS"], "plat": 1,
        "str": pk.strs, "dops": pk.dops, "mods": mods, "jobs": jobs,
        "kdtc": [[0x014E, pk.S("Interior monitoring sensor: no signal")]]}

if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "app", "src", "main", "assets", "demo", "DEMO.json")
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    json.dump(pack, open(out, "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
    print(out, os.path.getsize(out), "bytes,", sum(len(m["svc"]) for m in mods), "functions")
