#!/usr/bin/env python3
"""Build OPIS data packs for every vehicle project of YOUR OWN licensed diagnostic installation.

  python3 -I build_data.py <MCD-Projects/VWMCD folder> <output folder> [project ...] [--retitle] [--force]

--retitle only refreshes what packs already built take from outside the units' own data (titles, translated
fault texts, guided jobs), without building them again.

Without project names it builds every project that lists vehicles (PRNR-INFO.xml): VW, Audi, Skoda, SEAT, CUPRA,
VW commercial vehicles... One pack per project (<output>/<PROJECT>.json) plus <output>/index.txt. Already built
packs are kept unless the project changed (delete a pack to build it again). Copy the output folder to the phone
and import it in OPIS (More > Import data folder).

OPIS ships no vehicle data: everything comes from the installation you point this at, on your computer.
"""
import os, sys, time, json, traceback
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import build_pack, vw


def projects(root):
    out = []
    for p in sorted(os.listdir(root)):
        d = os.path.join(root, p)
        if not os.path.isdir(d) or not os.path.exists(os.path.join(d, "PRNR-INFO.xml")): continue
        title, vins, pids = vw.project_info(d)
        if not pids: continue
        if not any(f.endswith(".bv.db") for f in os.listdir(d)): continue
        out.append((p, d, title))
    return out


def main():
    if len(sys.argv) < 3: print(__doc__); sys.exit(2)
    retitle = "--retitle" in sys.argv
    force = "--force" in sys.argv                    # build again even when the pack is newer than the project
    args = [a for a in sys.argv[1:] if a not in ("--retitle", "--force")]
    root, outdir, only = args[0], args[1], set(args[2:])
    os.makedirs(outdir, exist_ok=True)
    todo = [x for x in projects(root) if not only or x[0] in only]
    print("%d projects" % len(todo))
    index = []
    for name, d, title in todo:
        dst = os.path.join(outdir, name + ".json")
        if retitle:                                  # only the title of packs already built
            if os.path.exists(dst):
                pack = json.load(open(dst, encoding="utf-8")); pack["title"] = title
                n = build_pack.translate_dtcs(pack, d)
                pack["obd"] = build_pack.obd_texts(pack, d)
                pvd = build_pack.pvd_info(d)
                if pvd: pack["pvd"] = pvd
                pack["jobs"] = build_pack.find_jobs(type("P", (), {"strs": pack["str"], "dops": pack["dops"]}), pack["mods"])
                json.dump(pack, open(dst + ".part", "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
                os.replace(dst + ".part", dst); print("%-12s %s  (%d fault texts translated, %d jobs)" % (name, title, n, len(pack["jobs"]))); index.append("%s\t%s" % (name, title))
            continue
        stamp = max(os.path.getmtime(os.path.join(d, f)) for f in os.listdir(d))
        if not force and os.path.exists(dst) and os.path.getmtime(dst) > stamp:
            print("%-12s up to date" % name); index.append("%s\t%s" % (name, title)); continue
        t = time.time(); print("%-12s %s" % (name, title), flush=True)
        try:
            pack = build_pack.build(d, progress=lambda s: None)
            if not pack["mods"]: print("             no control units, skipped"); continue
            tmp = dst + ".part"
            json.dump(pack, open(tmp, "w", encoding="utf-8"), ensure_ascii=False, separators=(",", ":"))
            os.replace(tmp, dst)
            print("             %d units, %d functions, %.1f MB, %.0f s" % (len(pack["mods"]), sum(len(m["svc"]) for m in pack["mods"]),
                                                                          os.path.getsize(dst) / 1e6, time.time() - t), flush=True)
            index.append("%s\t%s" % (name, title))
        except Exception:
            print("             FAILED"); traceback.print_exc()
    ip = os.path.join(outdir, "index.txt")
    if only and os.path.exists(ip):                  # some projects only: the others stay listed
        done = set(x.split("\t")[0] for x in index)
        index += [x for x in open(ip, encoding="utf-8").read().splitlines() if x and x.split("\t")[0] not in done]
        index.sort()
    open(ip, "w", encoding="utf-8").write("\n".join(index) + "\n")


if __name__ == "__main__":
    main()
