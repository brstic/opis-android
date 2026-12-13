"""Reads the read-only HSQLDB 1.8 'cached table' files of the diagnostic installation's DIDB folder.

Rows are stored as: int32 size, index node data, then the columns; a VARCHAR column is 0x01 + int32 length +
bytes (0x00 when NULL). Only text columns are needed here, so each row is read as its run of strings.
"""
import struct


def rows(path, ncols):
    """yields rows of ncols text columns (None for NULL) found in a .data file"""
    d = open(path, "rb").read(); n = len(d); i = 0
    while i < n - 6:
        # a row's columns: (01 len text | 00) * ncols, texts printable
        if d[i] != 1: i += 1; continue
        out = []; p = i; ok = True
        for c in range(ncols):
            if p < n and d[p] == 0 and c > 0: out.append(None); p += 1; continue
            if p + 5 > n or d[p] != 1: ok = False; break
            ln = struct.unpack(">i", d[p + 1:p + 5])[0]
            if ln <= 0 or ln > 65535 or p + 5 + ln > n: ok = False; break
            s = d[p + 5:p + 5 + ln]
            try: t = s.decode("utf-8")
            except UnicodeDecodeError: ok = False; break
            if any(ord(ch) < 9 for ch in t): ok = False; break
            out.append(t); p += 5 + ln
        if ok and out and out[0] is not None:
            yield out; i = p
        else:
            i += 1


def vag_texts(base_data, text_data):
    """{VAG 5-digit code: (P-code or '', text)} from didb_Base (DTCCODEREFERENCE) and didb_Base-<lang> (TRANSLATEDTEXT)"""
    ref = {}
    for tid, vag, sae, pcode in rows(base_data, 4):
        if vag and all(c in "0123456789ABCDEFabcdef" for c in vag) and len(vag) <= 4:
            ref.setdefault(tid, []).append((int(vag, 16), pcode or ""))
    texts = {}
    for src, tid, text in rows(text_data, 3):
        if tid in ref and tid not in texts: texts[tid] = text
    out = {}
    for tid, codes in ref.items():
        if tid not in texts: continue
        for code, pc in codes: out.setdefault(code, (pc, texts[tid]))
    return out


def sae_texts(base_data, text_data):
    """{24-bit UDS fault code: text} from didb_Base (DTCCODEREFERENCE.DTCSAE, decimal) and didb_Base-<lang>"""
    ref = {}
    for tid, vag, sae, pcode in rows(base_data, 4):
        if sae and sae.isdigit(): ref.setdefault(tid, []).append(int(sae))
    texts = {}
    for src, tid, text in rows(text_data, 3):
        if tid in ref and tid not in texts: texts[tid] = text
    out = {}
    for tid, codes in ref.items():
        if tid in texts:
            for c in codes: out.setdefault(c, texts[tid])
    return out


if __name__ == "__main__":
    import sys
    t = vag_texts(sys.argv[1], sys.argv[2])
    print(len(t), "VAG fault texts")
    for k in sorted(t)[:10] + [16684, 668, 1314, 532]:
        if k in t: print("%05d" % k, t[k])
