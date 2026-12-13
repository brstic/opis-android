#!/usr/bin/env python3
"""ODIS (VW Group) runtime databases: what differs from the PIWIS reading in odxdb.py.

The MCD projects of an ODIS installation (<ProgramData>/OS/MCD-Projects/VWMCD/<project>) use the same compiled
ODX format as PIWIS (*.bv.db + *.key, AStringData / UStringData), see odxdb.py. Three things are VW-specific:

  1. Requests and responses of the standard services live in the protocol layer (PR_UDSOnCAN.pr.db ...), so the
     .pr.db files are loaded with the shared records.
  2. Sub-functions and flags are PHYS-CONST parameters (kind 0x2b): the constant is given as its text ("Start
     Routine", "FALSE") and coded through the parameter's text table.
  3. A unit has one service per kind ("Read Data By Identifier / Measurement Value", "Routine Control / Start
     Basic Setting" ...) whose identifier is a TABLE-KEY: every row of the table is one measured value, adaptation,
     output test or basic setting, with its own data structure (TABLE-STRUCT). expand() turns each row into a
     service of its own, with the identifier as a constant.
  Every ECU variant (EV_<name>_<version>, the value of DIDs F19E + F1A2 in the unit) has its own copy of the
  services and tables; expand() names the variant each row comes from.

stdlib only. Reads the installation, never writes to it.
"""
import os, re, struct, functools, collections, json
import odxdb as ox

u32 = ox.u32

@functools.lru_cache(None)
def shared_records(proj_dir):
    out = []
    for f in sorted(os.listdir(proj_dir)):
        if f.startswith("0.0.0@") and (f.endswith(".fg.db") or f.endswith(".sd.db") or f.endswith(".pr.db")) \
           and "FaultMemor" not in f and "faultMemory" not in f:
            out += [r for o, r in ox.streams(os.path.join(proj_dir, f))]
    return out

ox.shared_records = shared_records          # odxdb.Ecu looks it up at construction time


class Ecu(ox.Ecu):
    def params(self, r, start=26):
        """odxdb.Ecu.params plus PHYS-CONST (kind 0x2b): 2b <type> <value> ... 01 ff <DOP>; a text value is coded
        through the DOP's text table, a number through its linear scale."""
        out = super().params(r, start)
        offs = []; i = start
        while i < len(r) - 40:                              # same walk as the base class: offsets of the sub-records
            if r[i] == 1 and r[i+2] == 0 and r[i+1] in (0xA5, 0xB0, 0xB2, 0xA4, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAF, 0xB1, 0xB3) \
               and u32(r, i+11) in self.s and u32(r, i+7) in self.s:
                offs.append(i); i += 30; continue
            i += 1
        for p, i in zip(out, offs):
            if p.get("kind") != 0x2B: continue
            vt = r[i + 33]; val = None
            if vt == 0x0E: val = self.n(u32(r, i + 34))
            elif vt == 0x0B: val = u32(r, i + 34)
            elif vt == 0x05: val = ox.f64(r, i + 34)
            # the DOP reference: 01 ff <id> (this layer) or 04 ff <id> (a shared layer, e.g. the routine control types)
            js = [x for x in (r.find(b"\x01\xff", i + 38, i + 90), r.find(b"\x04\xff", i + 38, i + 90)) if x > 0]
            j = min(js) if js else -1
            dop = self.dop(u32(r, j + 2)) if j > 0 else None
            code = None
            if isinstance(val, str) and dop:
                for sc in dop.get("scales", []):
                    if sc.get("text") == val and isinstance(sc.get("lo"), (int, float)): code = int(sc["lo"]); break
            elif isinstance(val, (int, float)):
                code = int(val)
                for sc in (dop or {}).get("scales", []):
                    if sc.get("num") and len(sc["num"]) >= 2 and sc["num"][1]:
                        code = int(round((val * sc.get("den", 1.0) - sc["num"][0]) / sc["num"][1])); break
            if code is not None:
                p["const"] = code; p["bits"] = (dop or {}).get("bits", 8) or 8
                p.pop("dop", None); p.pop("semantic", None)
        return out

    # ---- tables ---------------------------------------------------------------------------------------------------
    @functools.cached_property
    def tables(self):
        """short name of a table (TAB_...) -> [(table record, key DOP)] for every table of this unit (all variants:
        the converter keeps one record per distinct table, so a variant's reference does not always have a record
        of its own; all tables of a name are used together and each row says where it comes from)"""
        out = collections.defaultdict(list)
        for off, t in self.at.items():
            if t[0] != 0xAB or len(t) < 30: continue
            out[self.n(u32(t, 22))].append((t, self.table_keydop(t)))
        return out

    @functools.cached_property
    def rowidx(self):
        """(row short-name hash, key-text hash) -> [(row struct DOP hash, row long name)], one entry per distinct
        structure: row records of this unit and of the shared layers"""
        out = {}
        for r in self.recs:
            if r[0] != 0xAC or len(r) < 53: continue
            k = (u32(r, 17), u32(r, 2)); sd = self._rowsd(r)
            lst = out.setdefault(k, [])
            if all(x[0] != sd for x in lst): lst.append((sd, self.n(u32(r, 13))))
        return out

    @functools.cached_property
    def allkeys(self):
        """key text -> value, from the key DOPs of every table (fallback for rows whose own table has no key DOP)"""
        out = {}
        for lst in self.tables.values():
            for t, kd in lst:
                for sc in (kd or {}).get("scales", []):
                    if sc.get("text") and isinstance(sc.get("lo"), (int, float)): out.setdefault(sc["text"], int(sc["lo"]))
        return out

    @staticmethod
    def _rowsd(rr):
        if rr[47:49] == b"\x01\x1b": return u32(rr, 49)
        j = rr.find(b"\x01\x1b", 20, 90)
        return u32(rr, j + 2) if j > 0 else 0

    def table_rows(self, tsn):
        """[(key value, row name, row struct DOP hash or 0, owner of the row)] of every table named tsn. A row
        the converter stored only once for several variants is found by its short name and key; when variants
        define it with different structures, every structure is listed (the engine picks the one that fits)."""
        rows = []; owners = {}; keys = {}
        for t, kd in self.tables.get(tsn, []):
            kmap = {sc["text"]: int(sc["lo"]) for sc in (kd or {}).get("scales", [])
                    if sc.get("text") and isinstance(sc.get("lo"), (int, float))}
            n = u32(t, 26)
            for k in range(min(n, 8192)):
                q = 30 + 16 * k
                if q + 16 > len(t): break
                kh, rowid, rsh = u32(t, q), u32(t, q + 4), u32(t, q + 12)
                kt = self.n(kh)
                owner = owners.get(rowid)
                if owner is None:
                    m = re.match(r"TBP_(.+?)_TAB_", self.n(rowid)); owner = owners[rowid] = m.group(1) if m else ""
                key = kmap.get(kt)
                if key is None:
                    key = keys.get(kt)
                    if key is None:
                        key = int(kt) if kt.lstrip("-").isdigit() else self.allkeys.get(kt)
                        keys[kt] = key
                if key is None: continue
                rr = self.rec(rowid, (0xAC,))
                if rr is not None and len(rr) >= 53: defs = [(self._rowsd(rr), self.n(u32(rr, 13)))]
                else: defs = self.rowidx.get((rsh, kh)) or [(0, kt)]
                for sd, ln in defs: rows.append((key, ln or kt, sd, owner))
        return rows

    def table_rows_by_key(self, tsn):
        """table_rows grouped: (key, struct DOP) -> (row name, owners), owners being ECU variants (EV_...) or ""
        for rows every variant has. Cached: several services share a table."""
        c = self.__dict__.setdefault("_trk", {})
        if tsn not in c:
            g = {}
            for key, ln, sd, owner in self.table_rows(tsn):
                e = g.get((key, sd))
                if e is None: e = g[(key, sd)] = (ln, set())
                e[1].add(owner if owner.startswith("EV_") else "")
            c[tsn] = g
        return c[tsn]

    def resolve(self, h, tags, prefixes):
        """record by object ID; objects of the protocol layer are not in this file's B-tree: then by short name
        (the ID is <REQ|RSP>_<owner>_<short name>)"""
        r = self.rec(h, tags)
        if r is not None: return r
        name = self.n(h)
        for pf in prefixes:
            k = name.find("_" + pf)
            if k > 0:
                r = self.rec(ox.djb2(name[k + 1:]), tags)
                if r is not None: return r
        return None

    # ---- services, one copy per ECU variant ----------------------------------------------------------------------
    def service_copies(self):
        """Every diagnostic service record of this unit (all ECU variants): dicts like odxdb.Ecu.services() plus
        'tables' = the table object IDs its request / response refer to."""
        out = []
        for r in self.recs[:self.own]:
            if r[0] != 0xBE: continue
            names = [(q, self.n(u32(r, q))) for q in range(24, len(r) - 3) if self.n(u32(r, q))]
            qr = next((q for q, v in names if v.startswith("REQ_")), None)
            if qr is None or qr < 9: continue
            ln = self.n(u32(r, qr - 9)); sn = self.n(u32(r, qr - 5))
            if not sn: continue
            req = pr = None; sem = fc = ""; sess = []; sec = []
            for k, (q, v) in enumerate(names):
                if v.startswith("REQ_") and req is None: req = u32(r, q)
                elif v.startswith("RSP_") and pr is None and k and names[k-1][1].startswith(("PR_", "Resp_")): pr = u32(r, q)
                elif v.startswith("FC_"): fc = names[k-1][1] if k else ""
                elif v.startswith("ST_") and k:
                    nxt = names[k+2][1] if k + 2 < len(names) else ""
                    (sec if "SECUR" in nxt.upper() else sess).append(names[k-1][1])
                elif re.fullmatch(r"[A-Z_]{4,}", v) and v not in ("SESSION", "SECURITY", "DATA", "ID") and k > 0 and q > qr and not sem: sem = v
            rq = self.resolve(req, (0x78,), ("Req_",)) if req else None
            if rq is None: continue
            prr = self.resolve(pr, (0x91,), ("Resp_", "PR_")) if pr else None
            tabs = set()
            for rec in (rq, prr):
                if rec is None: continue
                for q in range(0, len(rec) - 3):
                    v = self.n(u32(rec, q))
                    if v.startswith("TB_") and "_TAB_" in v: tabs.add(v)
            svc = {"sn": sn, "ln": ln, "semantic": sem, "class": fc, "sessions": sess, "security": sec,
                   "request": self.layout(rq), "tables": sorted(tabs)}
            if prr is not None: svc["response"] = self.layout(prr, svc["request"])
            out.append(svc)
        return out

    def variants(self):
        """ECU variant names this database holds (EV_<name>_<version>)"""
        vs = set()
        for r in self.recs[:self.own]:
            if r[0] in (0x5C, 0x5A):
                for q in range(2, len(r) - 3):
                    v = self.n(u32(r, q))
                    if re.fullmatch(r"EV_\w+_\d{3}\w*", v): vs.add(v)
        return sorted(vs)


def _key_params(layout):
    """indexes of the identifier parameter (TABLE-KEY, or the value right after the service id) and the
    TABLE-STRUCT parameter of a request / response layout"""
    key = next((i for i, p in enumerate(layout) if p.get("kind") == "key"), None)
    st = next((i for i, p in enumerate(layout) if p.get("kind") == "struct"), None)
    return key, st


def expand(e, copies):
    """One service per table row. Returns [(service dict, owners)], deduplicated on (service, identifier,
    structure). owners: the ECU variants (EV_...) the row is defined for; empty = every variant (rows of the base
    variant and of the shared libraries). Services without a table are returned once, as they are."""
    first = collections.OrderedDict()
    for s in copies:                                   # one template per service name, preferably one with a table
        k = s["sn"]
        if k not in first or (s["tables"] and not first[k]["tables"]): first[k] = s
    res = collections.OrderedDict(); shape = {}
    for sn, s in first.items():
        rq, rs = s["request"], s.get("response") or []
        tsns = sorted({t[t.index("_TAB_") + 1:] for t in s["tables"]})
        if not tsns:
            res[(sn, None, None)] = [dict(s), set([""])]
            continue
        for tsn in tsns:
            for (key, sd), (rln, owners) in e.table_rows_by_key(tsn).items():
                if sd not in shape: shape[sd] = json.dumps(e.dop(sd), sort_keys=True) if sd else ""
                sig = (sn, key, shape[sd])
                if sig not in res:
                    n = dict(s); n["ln_row"] = rln; n["key"] = key
                    n["request"] = _apply_row(e, rq, key, sd)
                    n["response"] = _apply_row(e, rs, key, sd) if rs else []
                    if n["request"] is None or n["response"] is None: continue   # key of another table: does not fit here
                    res[sig] = [n, set()]
                res[sig][1] |= owners
    # a row without its own structure next to the same row with one: keep the one that shows something
    has_sd = {(sig[0], sig[1]) for sig in res if sig[2]}
    out = []
    for sig, (svc, owners) in res.items():
        if sig[1] is not None and not sig[2] and (sig[0], sig[1]) in has_sd: continue
        svc.pop("tables", None)
        out.append((svc, [] if "" in owners else sorted(owners)))
    return out


def _apply_row(e, layout, key, sd):
    """layout with the identifier fixed to 'key' and the row's structure in the TABLE-STRUCT place"""
    out = []; ki, si = _key_params(layout)
    # a read request names its identifier with a plain value (text table of the identifiers) right after the SID
    if ki is None:
        ki = next((i for i, p in enumerate(layout) if i > 0 and "const" not in p and p["byte"] in (1, 2, 3)
                   and isinstance(p.get("dop"), dict) and p["dop"].get("compu") == "texttable"
                   and p["dop"].get("bits") in (8, 16, 24, 32)), None)
    kbits = None
    for i, p in enumerate(layout):
        q = dict(p)
        if i == ki:
            kbits = p.get("bits") if p.get("kind") == "key" else (p.get("dop") or {}).get("bits")
            q = {"name": p["name"], "text": p.get("text", ""), "byte": p["byte"], "bit": p["bit"], "const": key,
                 "bits": kbits if kbits in (8, 16, 24, 32) else (16 if key > 0xFF else 8)}
            if key < 0 or key >> q["bits"]: return None
        elif i == si:
            q = {"name": p["name"], "text": p.get("text", ""), "byte": p["byte"], "bit": p["bit"]}
            if sd: q["dop"] = e.dop(sd)
        out.append(q)
    return out
