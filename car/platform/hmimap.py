#!/usr/bin/env python3
"""car/platform/hmimap.py -- the versions of HmiMain the platform knows (hmi_versions.json), one row each: how to recognise it, and where the
functions, vtables and slots are that the shim uses (car/platform/README.md, "HMI versions").

  hmimap.py FILE        works out the row of the HmiMain in FILE and writes it into hmi_versions.json.  FILE: HmiMain itself, or an image that
                        holds it (fs0p2.img of a dump, BMW's .0pb or swfl file)
  hmimap.py --header    the table as C, for shim.cpp (build.sh: build/hmi_map.h)

ITEMS below is the analysis, made on the reference HmiMain (REF).  In another version each function is searched by its code; the literals it
loads are left out of the search, because addresses move, and compared by what they lead to (the same function, class, text or import).
When the code alone fits several places, the place comes from something that is certain: a vtable slot, a call in a function already found,
or the unbroken code from one.  Whatever stays unclear is an error and no row is written.  Only reads FILE and REF."""
import json, os, re, struct, sys
HERE = os.path.dirname(os.path.abspath(__file__)); TABLE = os.path.join(HERE, 'hmi_versions.json')
REF = os.path.join(HERE, '../../firmware/profiles/f13-us/data/HmiMain.elf')

# vtables: name -> (address in REF); found by the name of their class
VTABLES = {'VT_BUILD': 0x0920d398, 'VT_REMOVE': 0x0920d354, 'VT_TABLE': 0x0920d2cc, 'VT_EXEC': 0x0922da94, 'VT_UNIT': 0x08fe01cc}
# slots of vtables: name -> (address in REF, slot number)
SLOTS = {'SLOT_BUTTON': (0x0920d9b0, 6), 'SLOT_CALL': (0x092218ec, 6), 'SLOT_POPUP_ID': (0x091bc290, 7),
         'SLOT_PAGE_APP': (0x091e1b1c, 8), 'SLOT_PAGE_GO': (0x091e1b10, 5)}
# functions: name -> (address in REF, words the shim checks, where the place comes from if the code fits several:
#                     ('slot', S) | ('call', F, address of the bsrf in REF's F) | ('block', F))
FUNCS = {'FN_BUTTON': (0x08ba10c8, 48, ('slot', 'SLOT_BUTTON')), 'FN_BTN_VALID': (0x08d1b120, 16, None), 'FN_BTN_DECODE': (0x08ba1658, 16, ('call', 'FN_BUTTON')),
         'FN_PU': (0x08d5c930, 20, None), 'FN_ADD': (0x08d5fdac, 64, None), 'FN_CM': (0x08b9d5b8, 15, None), 'FN_BUILD': (0x08b9d710, 48, ('block', 'FN_CM')),
         'FN_REMOVE': (0x08b9d868, 48, ('block', 'FN_CM')), 'FN_ROLE': (0x08d6efc4, 20, None), 'FN_THREAD': (0x08d6e8f4, 9, ('call', 'FN_PU')),
         'FN_CALL': (0x08c96244, 48, ('slot', 'SLOT_CALL')), 'FN_POPUP_ID': (0x088f43f4, 6, ('slot', 'SLOT_POPUP_ID')),
         'FN_PAGE_APP': (0x0894c124, 32, ('slot', 'SLOT_PAGE_APP')), 'FN_PAGE_GO': (0x0894c298, 32, ('slot', 'SLOT_PAGE_GO')),
         'FN_PAGE_CHANGE': (0x0896d09c, 68, None), 'FN_ID_CHECK': (0x0838ffe4, 6, None), 'FN_POPUP_MGR': (0x089622bc, 16, None)}
# code the shim does not call but whose constants it relies on: the same code in the version = the same constants
CONSTANTS = {'the members of CPxyConnectionMaster (CM_*)': 'VT_BUILD', 'the table of connections (conn_listed)': 'VT_TABLE'}
RINGING = 19155                                    # the id of the popup of a ringing call (ID_RINGING), in the function that builds it
CHECK = 16                                         # words compared of a function that is only led to


class Hmi:
    """an HmiMain: ELF32, SH-4, little-endian, no section headers"""
    def __init__(s, data):
        s.d = data; ph, = struct.unpack_from('<I', data, 28); s.entry, = struct.unpack_from('<I', data, 24)
        p = [struct.unpack_from('<8I', data, ph + 32 * i) for i in range(struct.unpack_from('<H', data, 44)[0])]
        s.seg = [(v, o, n) for t, o, v, _, n, *_ in p if t == 1]
        s.text, s.data = [x for x in p if x[0] == 1]
        dyn = next(x for x in p if x[0] == 2); T = {}
        for j in range(dyn[1], dyn[1] + dyn[4], 8):
            k, v = struct.unpack_from('<II', data, j)
            if not k: break
            T[k] = v
        s.got, s.imports = T[3], {}
        for tab, size in ((T.get(7), T.get(8, 0)), (T.get(23), T.get(2, 0))):      # RELA, JMPREL
            for j in range(0, size if tab else 0, 12):
                at, info, _ = struct.unpack_from('<IIi', data, s.off(tab) + j)
                name = struct.unpack_from('<I', data, s.off(T[6]) + 16 * (info >> 8))[0]
                if info >> 8: s.imports[at] = s.text_at(T[5] + name)
    def off(s, a): return next((o + a - v for v, o, n in s.seg if v <= a < v + n), None)
    def va(s, o): return next((v + o - q for v, q, n in s.seg if q <= o < q + n), None)
    def code(s, a, n): o = s.off(a); return s.d[o:o + n]
    def half(s, a): return struct.unpack_from('<H', s.d, s.off(a))[0]
    def word(s, a): return struct.unpack_from('<I', s.d, s.off(a))[0]
    def text_at(s, a): o = s.off(a); return s.d[o:s.d.index(b'\0', o)]
    def find(s, what):
        i = s.d.find(what)
        while i >= 0:
            if s.va(i) is not None: yield s.va(i)
            i = s.d.find(what, i + 1)
    def version(s):
        m = re.search(rb'CIC_L\d_\d+_Release (B[\w-]+ Build \d+)\0', s.d)
        if not m: raise SystemExit('no version text of an HmiMain found')
        return m.group(1).decode()
    def cls(s, vptr):
        """the class name of a vtable, None if there is none"""
        try:
            n = s.text_at(s.word(s.word(vptr - 4) + 4))
            return n if re.match(rb'N?\d+[A-Za-z]', n) else None
        except (TypeError, struct.error): return None
    def vtables(s, name):
        """the primary vtables of the class NAME"""
        return sorted({q + 4 for n in s.find(b'\0' + name + b'\0') for x in s.find(struct.pack('<I', n + 1))
                       for q in s.find(struct.pack('<I', x - 4)) if not q & 3 and s.word(q - 4) == 0 and s.cls(q + 4) == name})
    def literals(s, a, n):
        """offsets, from a, of the bytes of the 32-bit literals that the code there loads"""
        r = set()
        for p in range(a, a + n, 2):
            w = s.half(p)
            if w >> 12 == 0xd: at = (p & ~3) + 4 + (w & 255) * 4 - a; r.update(range(at, at + 4))
        return r
    def leads(s, a, n, lit=None):
        """what each literal of the code at a is for: [(kind, value)], kind = call, import, ref (an address), number.  LIT: as literals(), if known better"""
        r, reg, mova = [], {}, 0; lit = lit or s.literals(a, n)
        for p in range(a, a + n, 2):
            if p - a in lit: continue                             # the literals themselves are no code
            w = s.half(p); rn, rm = w >> 8 & 15, w >> 4 & 15
            if w >> 12 == 0xd:
                at = (p & ~3) + 4 + (w & 255) * 4; v = s.word(at); x = (s.got + v) & 0xffffffff
                reg[rn] = len(r)
                r.append(('import', s.imports[x]) if x in s.imports else ('ref', x) if s.off(x) is not None and v > 0xffff else ('ref', v) if s.off(v) is not None else ('number', v))
                reg['v', rn] = v
            elif w & 0xf0ff in (0x0003, 0x0023) and rn in reg: r[reg[rn]] = ('call', (p + 4 + reg['v', rn]) & 0xffffffff)      # bsrf, braf
            elif w >> 8 == 0xc7: mova = (p & ~3) + 4 + (w & 255) * 4
            elif w & 0xf0ff == 0x300c and rn in reg and (mova + reg['v', rn]) & 0xffffffff == s.got: r[reg[rn]] = ('got', 0)   # add r0,rn
        return r


def masked(r, a, h, b, n):
    """is the code of R at a the code of H at b, literals left out?"""
    if h.off(b) is None or h.off(b + n - 1) is None: return False
    lit, x, y = r.literals(a, n), r.code(a, n), h.code(b, n)
    return all(x[i] == y[i] for i in range(n) if i not in lit)

def named(h, a):
    c = h.cls(a)
    if c: return b'class ' + c
    s = h.d[h.off(a):h.off(a) + 200].split(b'\0')[0]
    return b'text ' + s if len(s) > 3 and all(32 <= c < 127 for c in s) else None

def differs(r, a, h, b, n):
    """what is not the same in the code of R at a and of H at b, what its literals lead to included; [] = the same"""
    if not masked(r, a, h, b, n): return ['code']
    out = []
    for (k, u), (k2, v) in zip(r.leads(a, n), h.leads(b, n)):
        if k != k2: out.append('%s / %s' % (k, k2))
        elif k in ('import', 'number') and u != v: out.append('%s %s / %s' % (k, u, v))
        elif k == 'call' and not masked(r, u, h, v, 4 * CHECK): out.append('calls 0x%08x / 0x%08x' % (u, v))
        elif k == 'ref':
            x, y = named(r, u), named(h, v)
            if x != y or (not x and r.off(u) < r.text[4] and not masked(r, u, h, v, 32)): out.append('refers to %s 0x%08x / %s 0x%08x' % (x, u, y, v))
    return out

def places(r, a, h, n):
    lit, src = r.literals(a, n), r.code(a, n)
    pat = b''.join(b'.' if i in lit else re.escape(src[i:i + 1]) for i in range(n))
    return [h.va(m.start()) for m in re.finditer(b'(?=%s)' % pat, h.d, re.S) if h.va(m.start()) is not None]

def users(h, a):
    """where the literals are with which the code loads the vtable a (its slot in the global offset table, by the symbol's name)"""
    return [x for o, n in h.imports.items() if n == b'_ZTV' + h.cls(a) for x in h.find(struct.pack('<I', o - h.got)) if not x & 3 and h.off(x) < h.text[4]]

def same_before(r, u, h, v, n=0x180, more=0x400):
    """are the n bytes of code before u (R) and v (H) the same, numbers included?  MORE: how far before them their literals may be loaded"""
    a, b = u - n, v - n; lit = {i - more for i in r.literals(a - more, n + more) if i >= more}
    x, y = r.code(a, n), h.code(b, n)
    if len(y) != n or any(x[i] != y[i] for i in range(n) if i not in lit): return False
    return all(p == q for p, q in zip(r.leads(a, n, lit), h.leads(b, n, lit)) if 'number' in (p[0], q[0]))

def work_out(r, h):
    """the addresses in H of everything above -> {name: address}; SystemExit with all that is unclear"""
    at, bad = {}, []
    for k, a in {**VTABLES, **{k: a - 4 * n for k, (a, n) in SLOTS.items()}}.items():
        c = h.vtables(r.cls(a))
        if len(c) == 1: at[k] = c[0] + 4 * (SLOTS[k][1] if k in SLOTS else 0)
        else: bad.append('%s: %d vtables of %s' % (k, len(c), r.cls(a).decode()))
    for k, (a, words, how) in FUNCS.items():
        n = 4 * words; c = places(r, a, h, n); b = None
        if not how:
            ok = [x for x in c if not differs(r, a, h, x, n)]
            b = ok[0] if len(ok) == 1 else c[0] if len(c) == 1 else None
        elif how and how[1] in at:
            if how[0] == 'slot': b = h.word(at[how[1]])
            elif how[0] == 'block':
                f = FUNCS[how[1]][0]; b = at[how[1]] + a - f
                if not masked(r, f, h, at[how[1]], a + n - f): bad.append('%s: the code from %s on is not the same' % (k, how[1])); continue
            else:
                f, m, _ = FUNCS[how[1]]
                b = {v for (x, u), (y, v) in zip(r.leads(f, 4 * m), h.leads(at[how[1]], 4 * m)) if x == y == 'call' and u == a}
                b = b.pop() if len(b) == 1 else None
        d = differs(r, a, h, b, n) if b in c else ['found at %d places%s' % (len(c), ', not at 0x%08x' % b if b else '')]
        if d: bad.append('%s: %s' % (k, '; '.join(d[:4])))
        else: at[k] = b
    for what, k in CONSTANTS.items():             # the code before each such literal is what sets up or uses the object
        x = users(r, VTABLES[k]); y = users(h, at[k]) if k in at else []
        n = sum(any(same_before(r, u, h, v) for v in y) for u in x)
        if not x or n != len(x): bad.append('%s: %d of %d places are the same' % (what, n, len(x)))
    p, q = ([x for x in e.find(struct.pack('<H', RINGING)) if not x & 1] for e in (r, h))
    if not any(masked(r, u - 24, h, v - 24, 48) for u in p for v in q if r.off(u) < r.text[4] and u > 0x8200000): bad.append('the popup id %d is not used as in the reference' % RINGING)
    if bad: raise SystemExit('%s: no row written, unclear:\n  %s' % (h.version(), '\n  '.join(bad)))
    return at

def shim_sum(h, a, words):                         # sum() of shim.cpp
    x = 0x811c9dc5
    for w in struct.unpack('<%dI' % words, h.code(a, 4 * words)): x = ((x ^ w) * 0x01000193) & 0xffffffff
    return x

def fnv64(b):
    x = 0xcbf29ce484222325
    for c in b: x = ((x ^ c) * 0x100000001b3) & 0xffffffffffffffff
    return '%016x' % x

def windows(h):
    """three blocks of 1 MiB of the text segment (start, middle, end), for the installer's check of the running HmiMain: "VADDR LEN FNV" """
    _, off, va, _, n, *_ = h.text; W = 1 << 20
    return ['0x%x %d %s' % (va + o, W, fnv64(h.d[off + o:off + o + W])) for o in (0, (n // 2) & ~0xfff, n - W)]

def hmimain_in(data):
    """HmiMain itself, or taken out of the boot image inside DATA"""
    if data[:4] == b'\x7fELF': return data
    for m in re.finditer(rb'imagefs', data):
        b = m.start(); _, _, size, dirs, first = struct.unpack_from('<7sBLLL', data, b)
        p, end = b + first, b + dirs
        if not (92 <= first < dirs < size and b + size <= len(data)): continue
        while p < end:
            n, _, _, mode = struct.unpack_from('<HHLL', data, p)
            if not n: break
            if mode & 0xf000 == 0x8000:
                o, z = struct.unpack_from('<LL', data, p + 24)
                if data[p + 32:p + n].split(b'\0')[0].endswith(b'bin/HmiMain'): return data[b + o:b + o + z]
            p += n
    raise SystemExit('no HmiMain in this file')

def load():
    with open(TABLE) as f: return json.load(f)

def known(elf):
    """the version of the HmiMain in the file ELF if it is in the table, else None"""
    with open(elf, 'rb') as f: w = windows(Hmi(f.read()))
    return next((v for v, t in load().items() if t['windows'] == w), None)

def header():
    T = load(); names = list(SLOTS) + list(VTABLES); out = ['/* made by hmimap.py from hmi_versions.json: do not edit */']
    out.append('enum { %s, N_FN };' % ', '.join(FUNCS)); out.append('enum { %s, N_AT };' % ', '.join(names))
    out.append('static const unsigned short FN_WORDS[N_FN] = { %s };' % ', '.join(str(FUNCS[k][1]) for k in FUNCS))
    out.append('struct HmiMap { const char* name; unsigned long entry, text, data, data_at; unsigned long fn[N_FN]; unsigned sum[N_FN]; unsigned long at[N_AT]; };')
    out.append('enum { NHMI = %d };\nstatic const HmiMap HMI[NHMI] = {' % len(T))
    row = lambda v: '{ ' + ', '.join('%sU' % x for x in v) + ' }'
    for v, t in T.items():
        out.append('  { "%s", %s,\n    %s,\n    %s,\n    %s },' % (v, ', '.join('%sU' % t[k] for k in ('entry', 'text', 'data', 'data_at')),
                   row(t['fn'][k][0] for k in FUNCS), row(t['fn'][k][1] for k in FUNCS), row(t['at'][k] for k in names)))
    return '\n'.join(out + ['};'])

def main(a):
    if a == ['--header']: return print(header())
    if len(a) != 1 or a[0].startswith('-'): raise SystemExit(__doc__)
    with open(REF, 'rb') as f: r = Hmi(f.read())
    with open(a[0], 'rb') as f: h = Hmi(hmimain_in(f.read()))
    at = work_out(r, h); x = lambda v: '0x%08x' % v
    T = load() if os.path.exists(TABLE) else {}
    T[h.version()] = {'entry': x(h.entry), 'text': x(h.text[4]), 'data': x(h.data[4]), 'data_at': x(h.data[2]), 'windows': windows(h),
                      'fn': {k: [x(at[k]), x(shim_sum(h, at[k], FUNCS[k][1]))] for k in FUNCS}, 'at': {k: x(at[k]) for k in (*SLOTS, *VTABLES)}}
    with open(TABLE, 'w') as f: json.dump(T, f, indent=1); f.write('\n')
    print('%s: %d functions, %d slots and vtables' % (h.version(), len(FUNCS), len(SLOTS) + len(VTABLES)))

if __name__ == '__main__': main(sys.argv[1:])
