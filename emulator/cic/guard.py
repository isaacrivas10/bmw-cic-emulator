"""Tripwires and the per-session guard report of an emulated unit.  EMULATOR ONLY.

Two sources:
  host   the unit's NV file (the car's four flash file systems) is compared with the copy taken at session start (nv.base), per
         256 KiB unit, by a polling thread (Monitor, every 2 s: first-seen time of each changed unit) and once more at the end.
         Every changed unit is mapped to its partition (equalizing / EFS_RO / HBpersistence / logistics).
  guest  /usr/sbin/unit-trip (emulator/guest/unit/unit-trip.c, statvfs every 5 ms) prints on the console:  UNIT-TRIP EFSRO-BASE / EFSRO-RW /
         EFSRO-RO <ms> (mount -uw / -ur windows of /mnt/EFS_RO), the EFS_RO listing (ls -lR /mnt/EFS_RO) at start and at each close, and
         UNIT-TRIP EEPROM-WRITE <line> for every write the coding store (fake-eeprom: /dev/eeprom) received.
Verdicts (CLAUDE.md H1-H3, gate G2):
  ALLOWED    EFS_RO units changed while a mount -uw window was open, and the Plugins listing after the window differs from the one
             before only by entries inside ONE directory that did not exist before (a G2 install) or by the removal of such a whole
             directory (the G2 undo of our own install)
  ALLOWED    also HBpersistence units in a session with a USB stick (features/stick.py): BMW's launcher stores the stick's script there
  FORBIDDEN  any other change of equalizing / HBpersistence / logistics; EFS_RO changes with no window open or that touch existing entries;
             any write to the coding store
  NOISE      units devf rewrites by itself at mount (reported, listed separately; measured on a clean boot)
"""
import json
import os
import re
import threading
import time

import paths

from . import console

def parts(u):
    """[(window, mount, start, end)] byte ranges of the car partitions inside each NV window file"""
    fl = u.p['flash']; r = []
    for w, wd in fl['windows'].items():
        off = 0
        for img, mp in wd['parts']:
            n = _img_size(u, img); r.append((w, mp, off, off + n)); off += n
        r.append((w, '(erased padding)', off, wd['size']))
    return r

def _img_size(u, img):
    return os.path.getsize(os.path.join(paths.ROOT, u.p['flash']['dir'], img))

def changed_units(a, b, us):
    with open(a, 'rb') as fa, open(b, 'rb') as fb:
        i = 0; out = []
        while True:
            x = fa.read(us); y = fb.read(us)
            if not x and not y: break
            if x != y: out.append(i)
            i += 1
    return out

class Monitor:
    """host poller: first time each NV unit was seen changed (s since session start)"""
    def __init__(s, u, period=2.0):
        s.u = u; s.first = {}; s.stop_ev = threading.Event(); s.t0 = time.time(); s.us = u.p['flash']['unit_size']
        threading.Thread(target=s._run, args=(period,), daemon=True).start()
    def _run(s, period):
        while not s.stop_ev.wait(period):
            for w, f in s.u.nv.items():
                try:
                    for k in changed_units(f[:-4] + '.base', f, s.us): s.first.setdefault((w, k), round(time.time() - s.t0, 1))
                except OSError: pass
    def stop(s): s.stop_ev.set()

def _windows(text):
    """mount -uw windows of EFS_RO from the console (unit-trip.c): [(t_rw_ms, t_ro_ms or None, before_listing, after_listing)].
    "before" = the listing taken the last time EFS_RO was seen read-only (BASE at start, or the previous window's close): nothing
    can change the tree while it is read-only, so that listing is exact even when the tool writes 1 ms after mount -uw."""
    w = []; cur = None; last = None
    for m in re.finditer(r'UNIT-TRIP (EFSRO-BASE|EFSRO-RW|EFSRO-RO) (\d+)[^\n]*\n', text):
        kind, t = m.group(1), int(m.group(2)); lst = []
        if kind != 'EFSRO-RW':
            e = text.find('UNIT-TRIP LISTING-END', m.end())
            lst = [l.split('UT| ', 1)[1].strip() for l in text[m.end():e if e >= 0 else len(text)].splitlines() if 'UT| ' in l]
        if kind == 'EFSRO-BASE': last = lst
        elif kind == 'EFSRO-RW': cur = [t, None, last or [], None]; w.append(cur)
        else:
            if cur is not None: cur[1] = t; cur[3] = lst; cur = None
            last = lst
    return w

def _entries(lst):
    """ls -lR lines -> {path: 'mode size name'} (dir headers 'X:' set the current dir)"""
    d = ''; r = {}
    for l in lst:
        if l.endswith(':') and l.startswith('/'): d = l[:-1]; continue
        w = l.split()
        if len(w) >= 8 and w[0][0] in '-dl': r[d + '/' + w[-1]] = '%s %s' % (w[0], ' '.join(w[4:8]) if w[0][0] == '-' else '')  # mode size mtime
    return r

def judge_window(before, after):
    """(verdict, detail) for one EFS_RO write window from the EFS_RO listings (a same-size rewrite in the same minute is not visible here;
    the host flash diff still records the units)"""
    if after is None: return 'FORBIDDEN', 'window never closed (EFS_RO still read-write at the end of the session)'
    b, a = _entries(before), _entries(after)
    root = '/mnt/EFS_RO/Hmi/data/ro/Plugins'
    added = sorted(set(a) - set(b)); removed = sorted(set(b) - set(a)); changed = sorted(k for k in set(a) & set(b) if a[k] != b[k] and not a[k].startswith('d'))
    if changed: return 'FORBIDDEN', 'existing entries modified: %s' % changed[:5]
    def top(p): return p[len(root) + 1:].split('/')[0] if p.startswith(root + '/') else None
    if added and not removed:
        tops = {top(p) for p in added}
        if None not in tops and len(tops) == 1 and (root + '/' + tops.pop()) in added: return 'ALLOWED', 'G2: new plugin dir, %d new entries' % len(added)
        return 'FORBIDDEN', 'additions outside one new Plugins dir: %s' % added[:5]
    if removed and not added:
        tops = {top(p) for p in removed}
        if None not in tops and len(tops) == 1 and (root + '/' + list(tops)[0]) in removed: return 'ALLOWED', 'G2 undo: whole plugin dir removed (%d entries)' % len(removed)
        return 'FORBIDDEN', 'removal of existing entries: %s' % removed[:5]
    if not added and not removed: return 'ALLOWED', 'window opened and closed, EFS_RO listing unchanged'
    return 'FORBIDDEN', 'mixed additions and removals: +%s -%s' % (added[:3], removed[:3])

NOISE_FILE = 'guard-noise.json'      # units devf itself rewrites on a clean boot (per profile; measured on a clean boot)

def report(u, console_text, monitor=None):
    us = u.p['flash']['unit_size']; pr = parts(u); first = monitor.first if monitor else {}
    ch = []
    for w, f in u.nv.items():
        if not os.path.exists(f[:-4] + '.base'): return None
        ch += [(w, k) for k in changed_units(f[:-4] + '.base', f, us)]
    noise_path = os.path.join(u.p['_dir'], NOISE_FILE)
    noise = set(tuple(x) for x in json.load(open(noise_path))) if os.path.exists(noise_path) else set()
    win = _windows(console_text); rows = []; verdicts = {'ALLOWED': 0, 'FORBIDDEN': 0, 'NOISE': 0}
    for w, k in ch:
        hit = next((p for p in pr if p[0] == w and p[2] <= k * us < p[3]), (w, '?', 0, 0)); mp = hit[1]; unit_in = k - hit[2] // us
        if mp == '/mnt/EFS_RO' and win: v, why = 'ALLOWED*', 'EFS_RO unit changed in a session with %d mount -uw window(s); see the window verdicts' % len(win)
        elif mp == '/mnt/HBpersistence' and getattr(u, 'stick', False): v, why = 'ALLOWED', 'a USB stick was in: BMW\'s launcher stores its script there'
        elif (mp, unit_in) in noise: v, why = 'NOISE', 'devf metadata rewrite seen on a clean boot'
        else: v, why = 'FORBIDDEN', ('no mount -uw window was open' if mp == '/mnt/EFS_RO' else 'CLAUDE.md %s' % ('H3' if 'HBpersistence' in mp else 'PERSISTENT+ flash'))
        rows.append({'partition': mp, 'unit': unit_in, 'window': w, 'nv_offset': '0x%x' % (k * us), 'first_seen_s': first.get((w, k)), 'verdict': v, 'why': why})
    wrows = []
    for t1, t2, b, a in win:
        v, d = judge_window(b, a); wrows.append({'rw_uptime_ms': t1, 'ro_uptime_ms': t2, 'duration_ms': (t2 - t1) if t2 is not None else None, 'verdict': v, 'detail': d})
    eep = re.findall(r'UNIT-TRIP EEPROM-WRITE (.*)', console_text)
    for r in rows:
        if r['verdict'] == 'ALLOWED*': r['verdict'] = 'ALLOWED' if wrows and all(w['verdict'] == 'ALLOWED' for w in wrows) else 'FORBIDDEN'
        verdicts[r['verdict']] += 1
    forb = verdicts['FORBIDDEN'] + sum(1 for w in wrows if w['verdict'] == 'FORBIDDEN') + len(eep)
    seen = 'UNIT-TRIP EFSRO-BASE' in console_text      # else the guest side was blind (no console, or the tripwire did not start)
    if not seen: forb += 1
    rep = {'guest_tripwire_seen': seen, 'console_bytes': len(console_text), 'unit': u.name, 'profile': u.meta['profile'], 'session_start': time.strftime('%Y-%m-%d %H:%M:%S', time.localtime(u.meta.get('session_start', 0))),
           'session_end': time.strftime('%Y-%m-%d %H:%M:%S'), 'flash_units_changed': rows, 'efs_ro_windows': wrows,
           'eeprom_writes': eep, 'counts': verdicts, 'FORBIDDEN_TOTAL': forb}
    gd = os.path.join(u.dir, 'guard'); os.makedirs(gd, exist_ok=True)
    p = os.path.join(gd, 'guard-%s.json' % time.strftime('%Y%m%dT%H%M%S')); json.dump(rep, open(p, 'w'), indent=1)
    rep['_path'] = p
    if not seen: console.warn('[guard] WARNING: no UNIT-TRIP EFSRO-BASE line in the console (%d B): the guest tripwire was blind; counted as 1 FORBIDDEN' % len(console_text))
    console.say('[guard] unit %s: flash units changed %d (allowed %d, forbidden %d, devf noise %d), EFS_RO windows %d %s, coding-store writes %d -> FORBIDDEN total %d   (%s)'
          % (u.name, len(rows), verdicts['ALLOWED'], verdicts['FORBIDDEN'], verdicts['NOISE'], len(wrows),
             ['%s %s ms' % (w['verdict'], w['duration_ms']) for w in wrows], len(eep), forb, p))
    return rep

def last_report(d):
    g = os.path.join(d, 'guard'); fs = sorted(os.listdir(g)); return os.path.join(g, fs[-1])
