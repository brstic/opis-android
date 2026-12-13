#!/usr/bin/env python3
"""Build an OPIS data pack (data/<PROJECT>.json) from one MCD project of YOUR OWN licensed ODIS installation
(<ProgramData>/OS/MCD-Projects/VWMCD/<PROJECT>). OPIS ships no vehicle data: this runs on your copy, offline.

Pack format (version 1, the same the engine reads, see app/src/main/cpp/engine/pack.h):
  {"v":1, "platform":"VW37X", "title":"...", "lang":"en", "vin":[VIN model codes], "plat":1|2, "str":[...],
   "dops":[...], "mods":[...]}
  mods : {"k":key, "n":name, "a":VW diagnostic address, "ids":[[req,resp]], "p":proto, "svc":[...], "dtc":[...],
          optional "link":2 + "ids":[[address,0]] for TP 2.0 units}
  svc  : [name, category, semantic, session mask, request params, response params]
         category: L measured value, I identification, A output test, R basic setting / routine,
                   C adaptation / coding read, W adaptation / coding write, O other, E fault environment layout
  A measured value, adaptation ... whose structure differs between ECU variants is listed once per structure,
  under the same name; the engine uses the one that fits the unit's answer.

Usage: python3 -I build_pack.py <MCD project dir> <out.json>
"""
import sys, os, re, json, collections, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import odxdb as ox
import odis
import vw

CATN = {"identical": 0, "linear": 1, "scale-linear": 2, "texttable": 3, "compucode": 4, "tab-intp": 5, "rat-func": 6,
        "scale-rat-func": 7}
BASEN = {v: k for k, v in ox.BASE.items()}
LT = {"standard": 0, "minmax": 1, "leading": 2}

# Functions OPIS deliberately does not offer: anti-theft (immobilizer, keys, component protection), odometer,
# crash data, high-voltage safety switches, flashing and raw memory access, security access (handled by the engine
# itself), the online-authenticated functions. Matched on the source names and on the request service id.
EXCLUDE_RE = re.compile(r"(?i)(Immobili|Wegfahrsperre|WFS|Transponder|Key.?Learn|Schl(ue|ü)ssel.*(lern|anlern)|"
                        r"Theft.?Prote|TheftProte|Komponentenschutz|Component.?Protect|CompoProte|Vehic.?Key.?Manag|VehicKeyManag|VKMS|"
                        r"Odometer|Kilometerstand|Gesamtwegstrecke|Mileage.*(Write|Set)|Crash|Unfall|"
                        r"High_?Voltage_?System_?Deactiv|Isolation.*deaktiv|HV.*(Deaktiv|abschalt)|"
                        r"Erase.?Memory|Flash|Programming|Bootloader|Download|Upload|Memory.?(Read|Write)|ReadMemor|WriteMemor|"
                        r"Transfer.?Data|Security.?Access|SecurAcces|Seed|Fingerprint|Authenti|SFD|"
                        r"Protection.?of.?Vehicle.?Diagnosis|ProteOfVehicDiagn|Development|Devel(?:Sessi|opment)|ECU.?Programming|"
                        r"Downgrade.?Protect|Hash.?Value|Quickstart|External.?Stimulation|Check.?Memory|SWaP|Crypt)")
ENGINE_RE = re.compile(r"(?i)EnginContr|ECM|Motor")
ENGINE_CAL_RE = re.compile(r"(?i)calibration.?data|Kennfeld|Kennlinie|Applikationsdaten|application.?data")
EXCLUDE_SID = {0x23, 0x27, 0x28, 0x29, 0x34, 0x35, 0x36, 0x37, 0x3D, 0x83, 0x84, 0x85, 0x86, 0x87, 0x10, 0x11, 0x3E,
               0x14, 0x18, 0x19, 0x17, 0x12, 0x13, 0x2C, 0x24, 0x2A}

def svc_name(s):
    """display name: the table row's name (the measured value, adaptation, test ...), else the service name"""
    if s.get("ln_row"):
        n = s["ln_row"].strip()
        if "_" in n and " " not in n: n = n.replace("_", " ")
        return n
    n = (s.get("ln") or "").strip()
    if not n or "<" in n or len(n) > 140: n = re.sub(r"^DiagnServi_", "", s.get("sn", "")).replace("_", " ")
    return n

def category(sem, sid, ln):
    sem = (sem or "").upper()
    if sid in (0x2F, 0x30) or "IOCONTROL" in sem or sem == "CONTROL": return "A"
    if sid in (0x31, 0x32, 0x33) or "ROUTINE" in sem: return "R"
    if "WRITE" in sem or sid in (0x2E, 0x3B): return "W"
    if "IDENTIFICATION" in sem or sid == 0x1A: return "I"
    if "CURRENTDATA" in sem or "MEASURE" in sem: return "L"
    if "STOREDDATA" in sem or "CODING" in sem or "CALIBRATION" in sem or "CALBRATION" in sem: return "C"
    if sid in (0x22, 0x21): return "L"
    return "O"


class Pack:
    def __init__(self): self.strs = []; self.si = {}; self.dops = []; self.di = {}

    def S(self, text):
        text = (text or "").strip()
        if not text: return -1
        if text not in self.si: self.si[text] = len(self.strs); self.strs.append(text)
        return self.si[text]

    def U(self, unit):
        u = re.sub(r"\s*\(.*\)\s*$", "", (unit or "").strip())
        return self.S(u) if u else -1

    def dop(self, d):
        if not isinstance(d, dict) or d.get("type") in (None, "unresolved"): return -1
        key = json.dumps(d, sort_keys=True, ensure_ascii=False)
        if key in self.di: return self.di[key]
        if d["type"] == "simple":
            sc = []
            for s in d.get("scales", []):
                num = s.get("num", [])
                sc.append([s.get("lo"), s.get("hi"), num[0] if len(num) > 0 else None, num[1] if len(num) > 1 else None,
                           s.get("den", 1.0), self.S(s.get("text"))])
            v = ["s", BASEN.get(d.get("base"), 1), d.get("bits", 0), LT.get(d.get("lentype"), 0),
                 1 if d.get("msb_first", True) else 0, CATN.get(d.get("compu"), 0), sc, self.U(d.get("unit")), d.get("mask")]
        elif d["type"] == "struct":
            v = ["t", [[self.S(f.get("ln") or f.get("sn")), f["byte"], f["bit"], self.dop(f.get("dop")), f.get("const"), f.get("bits", 8)]
                       for f in d.get("fields", [])]]
        elif d["type"] == "field":
            v = ["f", self.dop(d.get("item"))]
        else: return -1
        self.di[key] = len(self.dops); self.dops.append(v)
        return self.di[key]

    def params(self, ps):
        out = []
        for p in ps or []:
            if p.get("name") == "Param_MatchRecorDataIdent": continue       # echo of the request: checked, not shown
            out.append([self.S(p.get("text") or p.get("name")), p["byte"], p["bit"], p.get("bits", 0), p.get("const"), self.dop(p.get("dop"))])
        return out


# ---- environment data of a fault (UDS 19 06) -----------------------------------------------------------------------
ENV_NAMES = [(r"(?i)occur|frequen|haeufig", "Frequency counter"), (r"(?i)unlearn|verlern", "Unlearning counter"),
             (r"(?i)aging", "Aging counter"), (r"(?i)priorit", "Priority"), (r"(?i)mileage|kilomet|odometer", "Mileage"),
             (r"(?i)^(Param_)?Year", "Year"), (r"(?i)^(Param_)?Month", "Month"), (r"(?i)^(Param_)?Day", "Day"),
             (r"(?i)^(Param_)?Hour", "Hour"), (r"(?i)^(Param_)?Minut", "Minute"), (r"(?i)^(Param_)?Secon", "Second")]

def env_service(pk, e, copies):
    """the fault environment layout (19 06) of the unit, as an 'E' service, or None"""
    for s in copies:
        rq = s["request"]
        if len(rq) > 1 and rq[0].get("const") == 0x19 and rq[1].get("const") == 0x06 and s.get("response"):
            out = []; stop = [False]
            def walk(d, base):
                for f in d.get("fields", []):
                    if stop[0]: return
                    dd = f.get("dop"); sn = f.get("sn", "")
                    if "const" in f: out.append([-1, base + f["byte"], f["bit"], f.get("bits", 8), f["const"], -1]); continue
                    if not isinstance(dd, dict): continue
                    if dd.get("type") == "struct": walk(dd, base + f["byte"]); continue
                    if dd.get("type") != "simple": stop[0] = True; return
                    if re.search(r"(?i)reserv", sn): continue
                    nm = next((pk.S(l) for pat, l in ENV_NAMES if re.search(pat, sn)), None)
                    out.append([nm if nm is not None else pk.S(f.get("ln") or sn), base + f["byte"], f["bit"], 0, None, pk.dop(dd)])
            for p in s["response"]:
                dd = p.get("dop")
                if "const" in p: out.append([-1, p["byte"], p["bit"], p.get("bits", 8), p["const"], -1]); continue
                if not isinstance(dd, dict) or p["byte"] < 6: continue
                if dd.get("type") == "field": dd = dd.get("item") or {}
                if dd.get("type") == "struct": walk(dd, p["byte"])
                if stop[0]: break
            if sum(1 for x in out if x[5] >= 0) >= 2:
                return [pk.S("Fault environment data"), "E", "ENVREAD", 1, [[-1, 0, 0, 8, 0x19, -1], [-1, 1, 0, 8, 0x06, -1]], out]
    return None


def load_public_logins():
    """The community-sourced login table (logins_public.json next to this file), or [] if absent/empty.
    Public codes only - nothing here is decrypted from the install."""
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), "logins_public.json")
    if not os.path.exists(p): return []
    try:
        with open(p, encoding="utf-8") as f: return json.load(f).get("codes", []) or []
    except Exception: return []


def apply_public_logins(pk, m, vars_, table):
    """Append matching public login codes to module m as [var, func, code, algo, note] entries."""
    if not table: return
    key = m["k"]; addr = m.get("a")
    for e in table:
        code = e.get("code")
        if not isinstance(code, int): continue
        if "addr" in e and e["addr"] != addr: continue
        if "ecu" in e and not re.search(e["ecu"], key): continue
        if "addr" not in e and "ecu" not in e: continue            # too broad, ignore
        var = -1
        if e.get("var"):
            var = next((i for i, v in enumerate(vars_) if e["var"] in v), -1)
            if var < 0: continue
        func = -1
        if e.get("func"):
            func = next((i for i, s in enumerate(m["svc"]) if e["func"] in pk.S(s[0])), -1)
            if func < 0: continue
        m.setdefault("login", []).append([var, func, code, -1, pk.S(e.get("note", ""))])


def login_level(e):
    """The additive "Login" SecurityAccess level the ODX names for this unit: the SecurAccesType of its
    "Request Seed Login" service (the engine sends 27 <lvl> / 27 <lvl+1> with key = seed + code). Returns
    the level or None. The login code itself is NOT in the ODX - it comes from the user or public literature;
    this only tells the engine which level to use when the code is supplied. Nothing is decrypted here."""
    import re as _re
    best = None
    for s in e.service_copies():
        ln = s.get("ln") or s.get("sn") or ""
        if ("Request Seed" not in ln and "RequestSeed" not in ln) or not _re.search(r"(?i)login", ln): continue
        for p in s.get("request", []):
            if "SecurAccesType" in (p.get("name") or "") and isinstance(p.get("const"), int):
                best = p["const"] if best is None else min(best, p["const"])
    return best


def dtc_list(e):
    """[(code, bits, text)] of the unit's fault catalogue: UDS 24-bit codes"""
    out = {}
    for r in e.recs[:e.own]:
        if r[0] != 0x57 or len(r) < 26: continue
        code = ox.u32(r, 22); txt = e.n(ox.u32(r, 14)).strip()
        if not txt or code > 0xFFFFFF or code in out: continue
        out[code] = txt
    return sorted(out.items())


# Guided jobs: everyday workshop procedures, found by name in each vehicle line's own data.
# (id, title, description, unit addresses, categories, function-name patterns in step order)
JOBS = [
    ("oil_esi", "Oil service reset (flexible service)", "Resets the flexible service interval display after an oil service.",
     [0x17], "W", [r"^ESI Reset ESI$"]),
    ("insp_fix", "Inspection reset (fixed interval)", "Resets the distance and time since the last inspection.",
     [0x17], "W", [r"^FIX Mileage since last mileage based service event$", r"^FIX Time since last time based service event$"]),
    ("svc_reset", "Service interval reset", "Resets the service interval display after a service.",
     [0x17], "R", [r"(?i)^reset service interval|^service interval reset"]),
    ("epb_service", "Parking brake: service position", "Opens the electric parking brake so the rear pads can be replaced.",
     [0x53, 0x03], "R", [r"(?i)^(?!.*\b(complete|finish|end|close|stop)\b).*(service position|maintenance (mode|position)|workshop mode|brake pad (change|replace)|open.*parking brake)"]),
    ("sas", "Steering angle sensor: basic setting", "Teaches the straight-ahead position after an alignment or steering work.",
     [0x44, 0x03, 0x16], "R", [r"(?i)steering angle (sensor|sender).*(basic setting|calibrat|adapt|zero)|calibrat.*steering angle"]),
    ("throttle", "Throttle valve adaptation", "Adapts the throttle valve after cleaning or replacement.",
     [0x01], "R", [r"(?i)throttle (valve|body|control).*(adapt|basic setting|learn)"]),
    ("dpf", "Diesel particulate filter: service regeneration", "Burns off the soot in the particulate filter (engine running, conditions as listed).",
     [0x01], "R", [r"(?i)(particulate filter|DPF).*regenerat|^(manual |service )?regeneration of (the )?(diesel )?particulate filter"]),
    ("battery", "Battery replacement: register the new battery", "Tells the energy management that a new battery was fitted.",
     [0x19, 0x61, 0x09], "WR", [r"(?i)battery.*(replac|exchang|change)"]),
    ("tpms", "Tyre pressure monitoring: store pressures", "Stores the current tyre pressures as the reference after inflating.",
     [0x65, 0x03], "RW", [r"(?i)(store|teach|learn|set).*tyre pressure|tire pressure.*(store|teach|learn|set)"]),
    ("headlight", "Headlights: basic setting for aiming", "Moves the headlight range control to its zero position, so the headlights "
     "can be aimed on a beam setter.", [0x55, 0xD6, 0x0F, 0x09], "R", [r"(?i)^basic setting headlight$"]),
    ("gearbox", "Automatic gearbox: basic setting", "Teaches the gearbox its clutch and shift positions after a repair, a new "
     "unit or a fluid change.", [0x02], "R", [r"(?i)^basic adjustment transmission$"]),
    ("brake_bleed", "Brakes: bleed the ABS unit", "Runs the ABS pump and valves in sequence so the brake system can be bled "
     "after work on the hydraulics.", [0x03], "R", [r"(?i)^(bleed brakes|fill and bleed)$"]),
    ("windows", "Front windows: teach the end positions", "Teaches the one-touch and anti-trap end positions again, for "
     "example after the battery was disconnected.", [0x42, 0x52], "R",
     [r"(?i)^window regulator normalisation driver side front$", r"(?i)^window regulator normalisation passenger side front$"]),
    ("sunroof", "Sunroof: teach the end positions", "Teaches the sliding sunroof its end positions again, for example after "
     "the battery was disconnected.", [0x0E], "R", [r"(?i)^sliding sunroof normalisation$"]),
    ("dpf_new", "Particulate filter replaced", "Resets the soot and ash values after a new diesel particulate filter was fitted.",
     [0x01], "R", [r"(?i)^reset after replacement of (the )?diesel particulate filter$"]),
    ("dpf_sensor", "Particulate filter: adapt the pressure sensor", "Zeroes the differential pressure sensor of the particulate "
     "filter after it or the filter was replaced (engine off).", [0x01], "R", [r"(?i)^adaption of differential pressure sensor for diesel particulate filter$"]),
    ("lambda_new", "Lambda sensor replaced", "Resets the learned values of the lambda sensor after a new one was fitted.",
     [0x01], "R", [r"(?i)^reset after replacement of lambda sensor$"]),
    ("turbo_new", "Turbocharger replaced", "Resets the learned values of the turbocharger after a new one was fitted.",
     [0x01], "R", [r"(?i)^reset after replacement of turbo ?charger$"]),
    ("egr_new", "EGR valve replaced", "Resets the learned values of the exhaust gas recirculation valve after a new one was fitted.",
     [0x01], "R", [r"(?i)^reset after replacement of exhaust gas recirculation valve$"]),
    ("glow_new", "Glow plugs replaced", "Resets the glow plug counter after new glow plugs were fitted.",
     [0x01], "R", [r"(?i)^reset glow ?counter after replacement of glow ?plugs$"]),
    ("scr_new", "SCR catalyst replaced", "Resets the values of the SCR (AdBlue) catalyst after a new one was fitted.",
     [0x01], "R", [r"(?i)^reset after replacement of scr catalyst$"]),
    ("fuel_fill", "Fuel system: first filling", "Fills the fuel system after it ran dry or the fuel pump or filter was replaced, "
     "so the engine starts.", [0x01], "R", [r"(?i)^first filling of (the )?fuel system$"]),
    ("ac_runin", "Air conditioning: compressor run-in", "Runs the new or refilled A/C compressor in, so the oil is spread before "
     "full load (engine running).", [0x08], "R", [r"(?i)^air conditioner compressor run in, automatic start$"]),
    ("tpms_reset", "Tyre pressure monitoring: reset warnings", "Resets the tyre pressure warnings after the tyres were inflated or changed.",
     [0x03, 0x65], "R", [r"(?i)^tyre pressure control monitoring reset warnings$"]),
    # settings (category C): the job opens the unit's coding, at this setting, to be edited there
    ("battery_adapt", "Battery replacement: enter the new battery", "Opens the energy management's battery settings. Enter the "
     "new battery's data as printed on its label (part number, manufacturer, serial number, capacity).", [0x19, 0x61], "C",
     [r"(?i)^battery adaption$"]),
    ("transport", "Transport mode", "Shows and changes the transport mode, which new cars leave the factory with "
     "(reduced consumers to save the battery).", [0x19, 0x09], "C", [r"(?i)^transport ?mode$"]),
]


FIXED_ZERO = {"insp_fix"}


def leaf_inputs(pk, ps):
    """number of values a request asks for (constants excluded), as the engine counts them"""
    def n(di, depth=0):
        if di < 0 or di >= len(pk.dops) or depth > 8: return 0
        d = pk.dops[di]
        if d[0] == "s": return 1
        if d[0] == "t": return sum(n(f[3], depth + 1) for f in d[1] if f[4] is None and f[3] >= 0)
        return 0
    return sum(n(p[5]) for p in ps if p[4] is None and p[5] >= 0)


def label_duplicates(pk, mods):
    """one address served by a UDS and a KWP 2000 unit (different model years of a line): say which is which"""
    by = collections.defaultdict(list)
    for m in mods:
        if "a" in m: by[(m["a"], pk.strs[m["n"]])].append(m)
    for ms in by.values():
        if len(ms) < 2: continue
        for m in ms:
            tag = "KWP 2000" if m.get("link") == 2 or m["p"] == 2 else "UDS"
            if sum(1 for x in ms if ("KWP 2000" if x.get("link") == 2 or x["p"] == 2 else "UDS") == tag) > 1:
                tag += ", " + re.sub(r"^BV_", "", m["k"])
            m["n"] = pk.S("%s (%s)" % (pk.strs[m["n"]], tag))


def is_start(rq):
    """a routine's start request: UDS 31 01 <id>, or VW KWP 31 B8 <id>"""
    c = {p[1]: p[4] for p in rq if p[4] is not None and p[2] == 0}
    return c.get(0) == 0x31 and c.get(1) in (0x01, 0xB8)


def find_jobs(pk, mods):
    import re as _re
    jobs = []
    for jid, title, desc, addrs, cats, pats in JOBS:
        steps = []
        for pat in pats:
            hit = None
            for mi, m in sorted(enumerate(mods), key=lambda x: addrs.index(x[1]["a"]) if x[1].get("a") in addrs else 99):
                if m.get("a") not in addrs: continue                   # units in the order listed: the usual one first
                for si, sv in enumerate(m["svc"]):
                    if sv[1] not in cats or not _re.search(pat, pk.strs[sv[0]]): continue
                    if sv[1] == "R" and not is_start(sv[4]): continue
                    if hit is None or (len(sv) < 7 and len(m["svc"][hit[1]]) >= 7): hit = (mi, si)
                if hit: break
            if not hit: break
            sv = mods[hit[0]]["svc"][hit[1]]
            n_in = leaf_inputs(pk, sv[4])
            fixed = jid in FIXED_ZERO and n_in == 1                  # "since last service" counters reset to 0
            steps.append([hit[0], hit[1], 0 if fixed else 1, [0] if fixed else [None] * n_in, pk.strs[sv[0]]])
        if steps and len(steps) == len(pats):
            jobs.append({"id": jid, "t": title, "d": desc, "w": "", "steps": steps})
    return jobs


_VAG = {}


def _didb(proj, lang):
    cands = [os.environ["OPIS_DIDB"]] if os.environ.get("OPIS_DIDB") else []     # or set OPIS_DIDB to the DIDB\db folder
    cands += [os.path.normpath(os.path.join(os.path.abspath(proj), *[".."] * up, "DIDB", "db")) for up in (3, 2, 4)]
    for db in cands:
        base, txt = os.path.join(db, "didb_Base.data"), os.path.join(db, "didb_Base-%s.data" % lang)
        if os.path.exists(base) and os.path.exists(txt): return db, base, txt
    return None, None, None


def _clean_text(text):
    text = re.sub(r"<\?xml[^>]*\?>", "", text); text = re.sub(r"<BR\s*/?>", " ", text); text = re.sub(r"<[^>]+>", "", text)
    return re.sub(r"\s+", " ", text).strip()


def vag_fault_texts(proj, lang="en_US"):
    """VW 5-digit fault texts from the installation's DIDB (…/OS/DIDB/db next to …/OS/MCD-Projects), cached"""
    import didb
    db, base, txt = _didb(proj, lang)
    if not db: return {}
    if db not in _VAG:
        _VAG[db] = {c: _clean_text(t) for c, (pc, t) in didb.vag_texts(base, txt).items() if _clean_text(t)}
    return _VAG[db]


_SAE = {}
def sae_fault_texts(proj, lang="en_US"):
    """translated texts of 24-bit fault codes from the DIDB: used where the unit's own data has only German"""
    import didb
    db, base, txt = _didb(proj, lang)
    if not db: return {}
    if db not in _SAE:
        _SAE[db] = {c: _clean_text(t) for c, t in didb.sae_texts(base, txt).items() if _clean_text(t)}
    return _SAE[db]


GERMAN_RE = re.compile(r"[äöüÄÖÜß]|\b(fuer|für|nach|und|oder|zurück|zurueck|Unterbrechung|Kurzschluss|unplausibel|unplausibles|Steuergerät|"
                       r"Steuergeraet|gesetzt|Veraltet|defekt|kein|keine|Ausfall|Botschaft|Fehler|Spannung|zu hoch|zu niedrig|Taster|Leitung)\b")


# ---- protection of vehicle diagnostics (SFD) --------------------------------------------------------------------------
# The unlock exchange is described in a shared library of the installation (ES_LIBProteOfVehicDiagnV<n>): routine and
# data identifiers and the texts of every status and result. Taken from there so nothing about it is hard-wired.
PVD_TABLES = {"rid": "DOP_TEXTTABLERoutiIdentProteOfVehicDiagn", "did": "DOP_TEXTTABLERecorDataIdentProteOfVehicDiagn",
              "req": "DOP_TEXTTABLERoutiContrOptioRequeDataOfProteOfVehicDiagn", "mode": "DOP_TEXTTABLEModeOfProteOfVehicDiagn",
              "role": "DOP_TEXTTABLEDataRecorRoleForProteOfVehicDiagn", "type": "DOP_TEXTTABLEDataRecorTypeOfProteOfVehicDiagn",
              "dur": "DOP_TEXTTABLEDataRecorDuratOfProteOfVehicDiagn", "unlock": "DOP_TEXTTABLERoutiStatuRecorUnlocProteOfVehicDiagn",
              "lock": "DOP_TEXTTABLERoutiStatuRecorLockProteOfVehicDiagn", "reset": "DOP_TEXTTABLERoutiStatuRecorResetProteOfVehicDiagn",
              "rstat": "DOP_TEXTTABLERoutiStatu", "rres": "DOP_TEXTTABLERoutiResul"}
PVD_RID = {"unlock": r"^Unlock_protection", "lock": r"^Lock_protection", "reset": r"^Reset_protection", "data": r"^Request_data_of_protection"}
PVD_DID = {"status": r"^Unlock_status_of_ECU", "mode": r"^Mode_of_protection"}


DOIP_MARK = 0xD0000000          # an id with this mark is a DoIP logical address (Ethernet), not a CAN id


def doip_info(proj):
    """Tester and gateway DoIP logical addresses of the UDS on IP protocol layer (PR_UDSOnIPECU), or None"""
    s = ox.load_strtab(proj); out = {}
    for f in ("0.0.0@PR_UDSOnIPECU.pr.db", "0.0.0@PR_UDSOnIP.pr.db"):
        path = os.path.join(proj, f)
        if not os.path.exists(path): continue
        for o, r in ox.streams(path):
            for q in range(0, len(r) - 4):
                t = s.get(ox.u32(r, q), "")
                if t in ("CP_DoIPLogicalGatewayAddress", "CP_DoIPLogicalTesterAddress"):
                    j = r.find(b"\x8b\x0b", q + 4, q + 60)
                    if j > 0 and ox.u32(r, j + 2): out.setdefault("gateway" if "Gateway" in t else "tester", ox.u32(r, j + 2))
        if len(out) == 2: return out
    return out if len(out) == 2 else None


def pvd_info(proj):
    """{rid: {unlock, lock, reset, data}, did: {status, mode}, <texttable>: [[value, text]]} or None"""
    libs = []
    for f in os.listdir(proj):
        mm = re.match(r"0\.0\.0@ES_LIBProteOfVehicDiagnV(\d+)\.sd\.db$", f)
        if mm: libs.append((int(mm.group(1)), f))
    for _, f in sorted(libs, reverse=True):                  # the newest version of the library
        try:
            e = odis.Ecu(proj, f)
        except Exception:
            continue
        tabs = {}
        for key, name in PVD_TABLES.items():
            h = struct.pack("<I", ox.djb2(name))
            r = next((rr for rr in e.recs[:e.own] if rr[0] == 0x2C and h in rr[:12]), None)
            if r is None: continue
            d = e.simple(r)
            tabs[key] = [[int(sc["lo"]), sc["text"]] for sc in d.get("scales") or [] if isinstance(sc.get("lo"), (int, float)) and sc.get("text")]
        rid = {k: next((v for v, t in tabs.get("rid", []) if re.search(pat, t)), None) for k, pat in PVD_RID.items()}
        did = {k: next((v for v, t in tabs.get("did", []) if re.search(pat, t)), None) for k, pat in PVD_DID.items()}
        if None in (rid["unlock"], rid["data"], did["status"]): continue
        out = {"lib": f[6:-6], "rid": {k: v for k, v in rid.items() if v is not None}, "did": {k: v for k, v in did.items() if v is not None}}
        for k in PVD_TABLES:
            if k not in ("rid", "did") and k in tabs: out[k] = tabs[k]
        return out
    return None


def translate_dtcs(pack, proj):
    """UDS fault texts the unit's data has only in German, replaced by the DIDB's translation of the same code"""
    sae = sae_fault_texts(proj)
    if not sae: return 0
    strs = pack["str"]; idx = {t: i for i, t in enumerate(strs)}; n = 0
    for m in pack["mods"]:
        for d in m["dtc"]:
            if d[1] != 24 or d[0] not in sae: continue
            t = strs[d[2]] if isinstance(d[2], int) and 0 <= d[2] < len(strs) else ""
            if not GERMAN_RE.search(t): continue
            new = sae[d[0]]
            if new not in idx: idx[new] = len(strs); strs.append(new)
            d[2] = idx[new]; n += 1
    return n


def obd_texts(pack, proj):
    """texts of the generic OBD-II codes (SAE: P0 / P2 / P3, U0 / U3) from the DIDB, for the OBD screen: [[2-byte code, text]]"""
    sae = sae_fault_texts(proj)
    strs = pack["str"]; idx = {t: i for i, t in enumerate(strs)}; out = []
    for c, t in sorted(sae.items()):
        if c & 0xFF: continue
        sys_, d1 = c >> 22, (c >> 20) & 3
        if not ((sys_ == 0 and d1 in (0, 2, 3)) or (sys_ == 3 and d1 in (0, 3))): continue
        if t not in idx: idx[t] = len(strs); strs.append(t)
        out.append([c >> 8, idx[t]])
    return out


def build(proj, progress=print):
    pk = Pack(); mods = []
    title, vins, pids = vw.project_info(proj)
    links = ox.logical_links(proj)
    pub_logins = load_public_logins()
    doip = doip_info(proj)
    nsvc = nexcl = 0
    for f in ox.ecu_files(proj):
        name = f[6:-6]
        e = odis.Ecu(proj, f)
        ids = [list(p) for p in vw.pair_ids(e.can_ids())]
        copies = e.service_copies()
        ex = odis.expand(e, copies)
        proto = 1 if any(p.get("const") == 0x19 and p["byte"] == 0 for s in copies for p in s["request"]) else \
                2 if any(p.get("const") == 0x18 and p["byte"] == 0 for s in copies for p in s["request"]) else 0
        ll = next((l for n2, l in links.items() if l.get("ecu") in e.ecu_ids or n2 == "LL_" + name[3:]), None)
        addr, nice = vw.unit_address(name, ids[0][0] if ids else 0)
        disp = nice or re.sub(r"\s+UDS$", "", (ll or {}).get("ln") or vw.readable(name))
        m = {"k": name, "n": pk.S(disp), "ids": ids[:2], "p": proto, "svc": [], "dtc": []}
        # its DoIP address (Ethernet), as one more way to reach it; the gateway is the DoIP gateway itself
        da = e.doip_address() if doip else None
        if not da and addr == 0x19 and doip: da = doip["gateway"]
        if da and doip: m["ids"].append([DOIP_MARK | da, DOIP_MARK | da])
        vars_ = e.variants(); vix = {v: i for i, v in enumerate(vars_)}
        if len(vars_) > 1: m["vars"] = vars_
        if addr is not None: m["a"] = addr
        if not ids and len(m["ids"]):
            progress("  %-40s Ethernet (DoIP) only" % name)
        elif not ids:
            tp = vw.tp20_address(name, ll)
            if tp is None: progress("  %-40s no CAN ids, skipped" % name); continue
            m["link"] = 2; m["ids"] = [[tp, 0]]; m["p"] = 2; m["a"] = tp
        seen = set()
        for s, owners in ex:
            rq = s["request"]
            sid = rq[0].get("const") if rq else None
            txt = " ".join([s.get("sn", ""), s.get("ln", ""), s.get("ln_row") or "", s.get("row") or ""])
            if sid in EXCLUDE_SID or EXCLUDE_RE.search(txt) or (sid in (0x2E, 0x3B) and ENGINE_RE.search(name) and ENGINE_CAL_RE.search(txt)):
                nexcl += 1; continue
            if any(("const" not in p) and p.get("kind") == "key" for p in rq): continue      # identifier not resolved
            did = rq[1].get("const") if sid == 0x2E and len(rq) > 1 else None
            if isinstance(did, int) and 0xF100 <= did <= 0xF1FF: nexcl += 1; continue            # identification of the unit: never written
            # VW keeps sessions in the protocol's state chart, not per service: reads run in any session, writes,
            # output tests and routines in the extended session (the engine switches before sending)
            sess = 2 if sid in (0x2E, 0x2F, 0x31, 0x3B, 0x30, 0x32, 0x33) else 3
            entry = [pk.S(svc_name(s)), category(s.get("semantic"), sid, s.get("ln")), s.get("semantic", ""), sess,
                     pk.params(rq), pk.params(s.get("response"))]
            vi = sorted(vix[o] for o in owners if o in vix)
            if vi and len(vars_) > 1 and len(vi) < len(vars_): entry.append(vi)
            sig = json.dumps(entry[4:])
            if sig in seen: continue
            seen.add(sig); m["svc"].append(entry)
        if m.get("link") == 2 or m["p"] == 2:          # older units: VW measuring blocks, decoded with the VW formulas
            for g in range(1, 65):
                m["svc"].append([pk.S("Measuring block %03d" % g), "L", "VWMB", 1,
                                 [[-1, 0, 0, 8, 0x21, -1], [-1, 1, 0, 8, g, -1]], [[-1, 0, 0, 8, 0x61, -1], [-1, 1, 0, 8, g, -1]]])
        env = env_service(pk, e, copies)
        if env: m["svc"].append(env)
        lgl = login_level(e)
        if lgl and lgl != 3: m["lgl"] = lgl            # non-default additive Login level; 3 is the engine's default
        apply_public_logins(pk, m, vars_, pub_logins)  # merge community-sourced login codes (public, not decrypted)
        for code, txt in dtc_list(e): m["dtc"].append([code, 24 if proto != 2 else 16, pk.S(txt)])
        nsvc += len(m["svc"])
        progress("  %-40s %-14s %5d functions %5d fault texts" % (name, ("%03X/%03X" % tuple(ids[0])) if ids and m.get("link") != 2 else "TP2.0 %02X" % m["ids"][0][0],
                                                                  len(m["svc"]), len(m["dtc"])))
        mods.append(m)
    mods.sort(key=lambda m: (m.get("a", 0x1FF), m["k"]))
    label_duplicates(pk, mods)
    plat = collections.Counter(m["p"] for m in mods).most_common(1)[0][0] if mods else 0
    jobs = find_jobs(pk, mods)
    kdtc = []
    if any(m.get("link") == 2 or m["p"] == 2 for m in mods):           # older units: VW fault texts for their codes
        kdtc = [[c, pk.S(t)] for c, t in sorted(vag_fault_texts(proj).items())]
        progress("  VW fault texts for KWP units: %d" % len(kdtc))
    progress("  guided jobs: " + (", ".join(j["t"] for j in jobs) or "none"))
    progress("  %d control units, %d functions, %d left out (anti-theft, odometer, flashing, raw protocol ...)" % (len(mods), nsvc, nexcl))
    pack = {"v": 1, "platform": os.path.basename(os.path.normpath(proj)), "title": title, "lang": "en", "vin": vins, "pn": pids,
            "plat": plat, "str": pk.strs, "dops": pk.dops, "mods": mods, "jobs": jobs, "kdtc": kdtc}
    progress("  fault texts translated from German: %d" % translate_dtcs(pack, proj))
    pack["obd"] = obd_texts(pack, proj)
    progress("  generic OBD code texts: %d" % len(pack["obd"]))
    if doip and any(i[0] >= DOIP_MARK for m in mods for i in m["ids"]):
        pack["doip"] = doip
        progress("  DoIP: tester %04X, gateway %04X" % (doip["tester"], doip["gateway"]))
    pvd = pvd_info(proj)
    if pvd:
        pack["pvd"] = pvd
        progress("  online authorization (SFD) from %s" % pvd["lib"])
    return pack


if __name__ == "__main__":
    if len(sys.argv) < 3: print(__doc__); sys.exit(2)
    pack = build(sys.argv[1])
    json.dump(pack, open(sys.argv[2], "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
    print("%s: %d units, %.1f MB" % (pack["platform"], len(pack["mods"]), os.path.getsize(sys.argv[2]) / 1e6))
