#!/usr/bin/env python3
"""car/platform/audit_shim.py -- machine check of the BUILT platform shim (build/CicApps.so, the car build: the only code of ours inside
HmiMain) against its rules (car/platform/README.md, CLAUDE.md G2 and G2b):
  1. imports within an explicit allow-list; nothing that does file I/O, waits, sleeps, signals other than kill(pid, 0), creates threads,
     sends messages, maps devices, loads code or mounts is imported at all
  2. exports: only pluginAppInfo, shim_create, shim_destroy (+ the linker's own symbols); no .ctors/.init_array/DT_INIT: nothing runs
     when HmiMain loads the library
  3. call graph from the disassembly (bsrf through the PLT, calls through GOT slots):
       create() reaches only the framework constructor, handler registrations, memset/memcpy and the vtable copy (no shm, no spawn,
       no post, no file); hook_start only copies memory; start_then_post posts (once, guarded);
       spawn() only from boot_hook; shm_open/ftruncate/mmap only from shm(); kill only from pid_alive (kill(pid, 0));
       PluginApp::post and newRunnable (the one allocation after create) only from post(), post() only from start_then_post (the boot
       hook, once), boot_hook and tick (the tick, TICK_MS >= 1000); operator new only from create()
  4. strings: no flash / persistence / boot-configuration word; no /dev path at all; /mnt only in the fixed launcher and PATH
  5. source: the car build has no RAM log (no open/write); every loop in a handler is bounded by a constant (CICAPPS_MAX,
     APPSET_MAX, NCMP, 16) or a size argument; no while/goto outside the emulator-only RAM log; the fault-injection writes only
     under SHIM_CRASH / SHIM_CRASH_HOOK; no address of HmiMain but its start: all others come from the table of versions (hmimap.py),
     and build/hmi_map.h is that table
  6. CicApps.xml and CicApps.manifest agree with the shim's ids and the plugin directory
Inputs written by car/platform/build.sh: build/CicApps.{imports,exports,dis,strings,relplt,dynamic,sections,sha256}.  Read-only.  Exit 0 = PASS."""
import os, re, sys
import xml.etree.ElementTree as ET
HERE = os.path.dirname(os.path.abspath(__file__)); B = os.path.join(HERE, 'build'); N = 'CicApps'
OK = True


def C(t, cond, extra=''):
    global OK
    OK &= bool(cond)
    print('%s %s%s' % ('PASS' if cond else 'FAIL', t, (' -- ' + extra) if extra else ''))


def rd(ext):
    return open(os.path.join(B, N + '.' + ext)).read()


FW = {'_ZN3bmw11BasicStringIcEC1EPKc', '_ZN3bmw11BasicStringIcED1Ev', '_ZN3bmw11newRunnableINS_9PluginAppEEEPNS_8RunnableERT_MS4_FvvE',
      '_ZN3bmw6ParcelC1Eb', '_ZN3bmw6ParcelD2Ev', '_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE',
      '_ZN3bmw9PluginApp11setPropertyEjjRKNS_6ParcelE', '_ZN3bmw9PluginApp11updateModelEjPKc', '_ZN3bmw9PluginApp12triggerEventEj',
      '_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE',
      '_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE', '_ZN3bmw9PluginApp4postEPNS_8RunnableEj',
      '_ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_', '_ZNK3bmw3MapIjNS_7VariantEE10getAssocAtERKjRj',
      '_ZNK3bmw7Variant4typeEv'}
LIBC = {'_Znwj', 'clock_gettime', 'close', 'ftruncate', 'kill', 'memcpy', 'memset', 'mmap', 'shm_open', 'spawn'}
FORBID = re.compile(r'^(open|open64|read|write|creat|fopen|freopen|fread|fwrite|fprintf|printf|unlink|rename|mkdir|rmdir|chmod|stat|lstat|'
                    r'opendir|readdir|sleep|usleep|nanosleep|delay|select|poll|wait|waitpid|pthread_.*|Thread.*|MsgSend.*|MsgReceive.*|'
                    r'devctl|ioctl|socket|connect|send.*|recv.*|mmap_device_memory|mmap_device_io|dlopen|dlsym|exec.*|system|popen|fork|vfork|'
                    r'spawnl.*|spawnv.*|posix_spawn.*|malloc|calloc|realloc|free|mount|umount|sysmgr_reboot|setprio|sched_set.*|signal|sigaction|'
                    r'raise|slay|name_open|shm_unlink|truncate|InterruptAttach.*|SyncMutex.*)$')

# ---- 0. the audit inputs belong to the file that ships ----
import hashlib
so = os.path.join(B, N + '.so')
want = open(os.path.join(B, N + '.sha256')).read().split()[0] if os.path.isfile(os.path.join(B, N + '.sha256')) else ''
got = hashlib.sha256(open(so, 'rb').read()).hexdigest()
C('audit inputs were made from this build/CicApps.so (sha256 %s)' % got[:16], want == got, 'recorded %s' % (want[:16] or 'none'))

# ---- 1. imports ----
sys.path.insert(0, HERE); import audit_helpers
hlp = {n for n in audit_helpers.imports(so) if audit_helpers.NONSTD.search(n)}
C('no SH-4 helper with a non-standard calling convention is imported (libgcc linked before libc)', not hlp, ', '.join(sorted(hlp)))
imps = {l.strip().split('@')[0] for l in rd('imports').splitlines() if l.strip()}
C('imports within the allow-list (framework calls + %d libc functions)' % len(LIBC), imps <= FW | LIBC, 'extra: %s' % sorted(imps - FW - LIBC) if imps - FW - LIBC else '%d imports' % len(imps))
bad = sorted(i for i in imps if FORBID.match(i))
C('no file I/O, wait, sleep, thread, message, device map, code loading, allocation (other than operator new) or mount is imported', not bad, ', '.join(bad))

# ---- 2. exports, constructors ----
exps = {l.split()[-1] for l in rd('exports').splitlines() if l.split() and l.split()[1] in 'TDBR'}
C('exports: only pluginAppInfo, shim_create, shim_destroy', exps - {'_btext'} == {'pluginAppInfo', 'shim_create', 'shim_destroy'}, str(sorted(exps)))
secs, dyn = rd('sections'), rd('dynamic')
C('no .ctors / .init_array / .fini_array sections and no DT_INIT / DT_FINI: nothing runs at load time',
  not re.search(r'\.(ctors|init_array|fini_array|init|fini)\s', secs) and not re.search(r'\((INIT|FINI|INIT_ARRAY|FINI_ARRAY)\)', dyn))

# ---- 3. call graph ----
got = int(re.search(r'\.got\s+PROGBITS\s+([0-9a-f]+)', secs).group(1), 16)
plt = int(re.search(r'\.plt\s+PROGBITS\s+([0-9a-f]+)', secs).group(1), 16)
slot_sym, jmp = {}, []
for m in re.finditer(r'^([0-9a-f]+)\s+[0-9a-f]+\s+R_SH_(JMP_SLOT|GLOB_DAT)\s+[0-9a-f]+\s+(\S+)', rd('relplt'), re.M):
    a, kind, sym = int(m.group(1), 16), m.group(2), m.group(3)
    slot_sym[a] = sym
    if kind == 'JMP_SLOT':
        jmp.append((a, sym))
plt_sym = {plt + 28 * (1 + (a - got - 12) // 4): s for a, s in jmp}     # SH PIC PLT: PLT0 + 28 bytes per entry, in GOT order
funcs, cur, start = {}, None, {}
for l in rd('dis').splitlines():
    m = re.match(r'^([0-9a-f]+) <([\w.]+)>:', l)
    if m:
        cur = m.group(2); funcs[cur] = {'imp': set(), 'loc': set()}; start[int(m.group(1), 16)] = cur; regs = {}
        continue
    if not cur or cur == '.plt':
        continue
    m = re.match(r'^\s*([0-9a-f]+):\s+(?:[0-9a-f]{2} )+\s*(\S+)\s*(.*)$', l)
    if not m:
        continue
    addr, op, args = int(m.group(1), 16), m.group(2), m.group(3)
    lit = re.search(r',(r\d+)\s+! 0x([0-9a-f]+)', args)
    if op in ('mov.l', 'mov.w') and lit:
        v = int(lit.group(2), 16)
        if op == 'mov.w' and v & 0x8000:
            v -= 0x10000
        regs[lit.group(1)] = v
    elif op == 'mov' and re.match(r'#(-?\d+),(r\d+)', args):
        x = re.match(r'#(-?\d+),(r\d+)', args); regs[x.group(2)] = int(x.group(1))
    if op in ('bsrf', 'braf'):                  # call, or tail call
        r = args.split()[0]
        if r in regs:
            tgt = (addr + 4 + regs[r]) & 0xffffffff
            if tgt in plt_sym:
                funcs[cur]['imp'].add(plt_sym[tgt])
            else:
                funcs[cur]['loc'].add(tgt)
    g = re.match(r'@\(r0,r12\),(r\d+)', args)
    if op == 'mov.l' and g and 'r0' in regs and (got + regs['r0']) in slot_sym:
        funcs[cur]['imp'].add(slot_sym[got + regs['r0']])
for f in funcs.values():
    f['loc'] = {start.get(a, hex(a)) for a in f['loc']}
short = lambda n: re.sub(r'^_Z\d+', '', n) if n.startswith('_Z') and not n.startswith('_ZN') else n
F = {}
for k, v in funcs.items():
    m = re.match(r'_Z(\d+)(\w+)', k)
    nm = m.group(2)[:int(m.group(1))] if m else k
    if re.match(r'_Z\d+\w+I', k) and m:
        nm = m.group(2)[:int(m.group(1))] + '<>'
    F.setdefault(nm, {'imp': set(), 'loc': set()})
    F[nm]['imp'] |= v['imp']
    F[nm]['loc'] |= {re.match(r'_Z(\d+)(\w+)', x).group(2)[:int(re.match(r'_Z(\d+)(\w+)', x).group(1))] if re.match(r'_Z(\d+)(\w+)', x) else x for x in v['loc']}


def who(sym):
    return sorted(f for f, v in F.items() if sym in v['imp'])


def reach(fn):
    seen, todo, imps_ = set(), [fn], set()
    while todo:
        x = todo.pop()
        if x in seen or x not in F:
            continue
        seen.add(x); imps_ |= F[x]['imp']; todo += list(F[x]['loc'])
    return seen, imps_


C('the call graph was read (shim_create, boot_hook, shm found; spawn resolved through the PLT)', 'shim_create' in F and 'boot_hook' in F and 'shm' in F and who('spawn'), '%d functions' % len(F))
POST, NEWR = '_ZN3bmw9PluginApp4postEPNS_8RunnableEj', '_ZN3bmw11newRunnableINS_9PluginAppEEEPNS_8RunnableERT_MS4_FvvE'
for sym, allowed in (('spawn', {'boot_hook'}), ('shm_open', {'shm'}), ('ftruncate', {'shm'}), ('mmap', {'shm'}), ('kill', {'pid_alive'}),
                     ('clock_gettime', {'now_ms'}), (POST, {'post'}), (NEWR, {'post'}), ('_Znwj', {'shim_create'}), ('close', {'shm'})):
    w = who(sym)
    C('%s referenced only from %s' % (short(sym) if not sym.startswith('_ZN3bmw') else sym.split('9PluginApp')[-1][:12] if 'PluginApp4post' in sym else 'newRunnable', '/'.join(sorted(allowed))),
      w and set(w) <= allowed, str(w))
callers_post = sorted(f for f, v in F.items() if 'post' in v['loc'])
C('post() (the closure) only from start_then_post (the boot hook) and boot_hook / tick (the tick)', callers_post and set(callers_post) <= {'start_then_post', 'boot_hook', 'tick'}, str(callers_post))
seen, ri = reach('shim_create')
CREATE_OK = {'_ZN3bmw9PluginAppC1ERNS_11IDispatcherENS_11BasicStringIcEERKNS_6BundleES7_', '_ZN3bmw11BasicStringIcEC1EPKc', '_ZN3bmw11BasicStringIcED1Ev',
             '_ZN3bmw9PluginApp10addHandlerEjRKNS_8DelegateIbRKNS_6ParcelEvvvEE', '_ZN3bmw9PluginApp17addHandlerWithMapEjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE',
             '_ZN3bmw9PluginApp17addHandlerWithMapEjjRKNS_8DelegateIbRKNS_3MapIjNS_7VariantEEEvvvEE', '_Znwj', 'memcpy', 'memset', '__movstrSI12_i4'}
C('create(): reaches only the framework constructor, handler registrations, memset/memcpy and hook_start (no shm, spawn, post, file)',
  ri <= CREATE_OK and not (seen & {'shm', 'boot_hook', 'post', 'open_app', 'render_main', 'render_app'}),
  'functions %s, imports %s' % (sorted(seen), sorted(short(i) for i in ri - CREATE_OK)))
s2, r2 = reach('hook_start')
C('hook_start: copies memory only (the vtable copy)', r2 <= {'memcpy', '__movstrSI12_i4'} and s2 == {'hook_start'}, str(sorted(r2)))
C('start_then_post: posts the boot hook (through post())', 'post' in F.get('start_then_post', {}).get('loc', set()) and not F['start_then_post']['imp'] - {'__movstrSI12_i4'},
  str(F.get('start_then_post')))
s3, r3 = reach('boot_hook')
C('boot_hook: spawn (+ shm, memset, the tick\'s post)', 'spawn' in r3 and r3 <= {'spawn', 'shm_open', 'ftruncate', 'mmap', 'close', 'memset', 'memcpy', '__movstrSI12_i4', POST, NEWR}, 'imports %s' % sorted(short(i) for i in r3))
s4, r4 = reach('tick')
C('tick: shared memory, clock, kill(pid, 0), triggerEvent and its own post; no spawn', 'tick' in F and r4 <= {'shm_open', 'ftruncate', 'mmap', 'close', 'memset', 'memcpy', '__movstrSI12_i4',
  'clock_gettime', 'kill', '_ZN3bmw9PluginApp12triggerEventEj', POST, NEWR}, 'imports %s' % sorted(short(i) for i in r4))

# ---- 4. strings ----
strs = rd('strings')
hits = [w for w in ('/dev/', 'fs0', 'HBpersistence', 'equalizing', 'starter', 'NO_HMI_WATCHDOG', 'eeprom', 'nvram', 'sysregs', 'flashit', 'slay',
                    'reboot', 'shutdown', 'mount', 'hbdebug', 'START_', 'autoStart', 'cicapps-shim.log') if w in strs]
C('no /dev path, flash / persistence / boot-configuration word or RAM log in the car build', not hits, ', '.join(hits))
mnt = sorted(set(re.findall(r'/mnt/[\w./%-]*', strs)))
C('/mnt only in the fixed launcher and PATH: /mnt/hbuser/cicapps, /mnt/EFS_RO/bin(/sleep), /mnt/EFS_RO/opt/bin',
  set(mnt) <= {'/mnt/hbuser/cicapps', '/mnt/EFS_RO/bin/sleep', '/mnt/EFS_RO/bin', '/mnt/EFS_RO/opt/bin'}, str(mnt))
C('the launcher string is the reviewed one (wait <= 120 s for boot.sh, then exec ksh boot.sh)',
  'B=/mnt/hbuser/cicapps;i=0;while [ ! -f $B/boot.sh ] && [ $i -lt 120 ];do /mnt/EFS_RO/bin/sleep 1;i=$((i+1));done;[ -f $B/boot.sh ] && exec /bin/ksh $B/boot.sh' in strs)

# ---- 5. source ----
src = open(os.path.join(HERE, 'shim.cpp')).read()
code = re.sub(r'/\*.*?\*/', '', src, flags=re.S); code = re.sub(r'//[^\n]*', '', code)
nostr = re.sub(r'"(?:[^"\\]|\\.)*"', '""', code)
car = re.sub(r'#ifdef CICAPPS_RAMLOG.*?#else(.*?)#endif', r'\1', nostr, flags=re.S)
car = re.sub(r'#ifdef SHIM_CRASH(_HOOK)?\n.*?#endif', '', car, flags=re.S)
C('car build source: no while / do / goto (outside the emulator-only RAM log)', not re.search(r'\b(while|do|goto)\b', car))
fors = re.findall(r'for \(([^;]*);([^;]*);', car)
badf = [c for _, c in fors if not re.search(r'CICAPPS_MAX|APPSET_MAX|NCMP|< 16|< max|< n\b', c)]
C('every for loop is bounded by a constant or a size argument', fors and not badf, '%d loops%s' % (len(fors), ', unbounded: %s' % badf if badf else ''))
tk = re.search(r'#define TICK_MS (\d+)', code)
C('the tick runs at most once a second', tk and int(tk.group(1)) >= 1000 and len(re.findall(r'&tick, TICK_MS', car)) == len(re.findall(r'&tick\b', car)) == 2)
C('fault-injection writes only under SHIM_CRASH / SHIM_CRASH_HOOK', len(re.findall(r'\*\(volatile int\*\)0 = 1', code)) == 2 and '*(volatile int*)0' not in car)
C('no address of HmiMain in the source but its start (0x08040000)', set(re.findall(r'0x0[89][0-9a-fA-F]{6}\b', car)) == {'0x08040000'})
import hmimap
C('build/hmi_map.h is the table hmi_versions.json (%s)' % ', '.join(hmimap.load()), open(os.path.join(B, 'hmi_map.h')).read() == hmimap.header() + '\n')
C('no property is ever set on an Open button (the first component, where the HMI puts the focus)', not re.search(r'props?\(app, *(p|P10|P30)\.cmp_open', car))
C('no open()/write() in the car build source (the RAM log is emulator-only)', not re.search(r'\b(open|write)\s*\(', car))

# ---- 6. XML + manifest ----
x = ET.parse(os.path.join(HERE, 'CicApps.xml')).getroot()
pa = x.find('pluginApp')
acts = {int(a.get('id')): a for a in pa.find('actions')}
models = {int(m.get('id')) for m in pa.find('models')}
states = {int(s.get('id')): s for s in pa.find('hmiStates')}
ev = {int(e.get('id')): int(e.get('action')) for e in pa.find('events').findall('actionEvent')}
fev = {int(e.get('id')): int(e.get('target')) for e in pa.find('events').findall('focusEvent')}
ids = {k: int(v) for k, v in re.findall(r'\b([A-Z_0-9]+) = (\d+)', code)}
p10 = [int(v) for v in re.search(r'P10 = \{ PAGE_MAIN, ([\d, ]+) \}', code).group(1).split(',')]
p30 = [int(v) for v in re.search(r'P30 = \{ PAGE_APP, ([\d, ]+) \}', code).group(1).split(',')]
cmp = lambda st: {int(c.get('id')): c for c in states[st].find('components')}
ok = len(x.findall('pluginApp')) == 1 and pa.get('applicationType') == 'Multimedia' and pa.get('text') == 'Apps' and pa.get('textModel') is None
for st, p in ((10, p10), (30, p30)):
    c = cmp(st); o, ao, mo, s, ms, s0, a0, m0, h, mh = p
    ok &= c[o].get('action') == str(ao) and c[o].get('model') == str(mo) and mo in models and ao in acts and acts[ao].tag == 'raAction' and c[s].get('model') == str(ms) and ms in models
    ok &= all(c[s0 + i].get('action') == str(a0 + i) and c[s0 + i].get('model') == str(m0 + i) and acts[a0 + i].tag == 'raAction' and m0 + i in models for i in range(18))
    ok &= c[h].get('model') == str(mh) and mh in models
c10 = cmp(10)
ok &= all(c10[ids['CMP_ROW1'] + i].get('action') == str(ids['ACT_ROW1'] + i) and c10[ids['CMP_ROW1'] + i].get('model') == str(ids['MODEL_ROW1'] + i) for i in range(15))
fav = {k for st in (10, 30) for k, c in cmp(st).items() if any(p.get('id') == '22' and p.get('value') == 'true' for p in c.iter('property'))}
C('CicApps.xml: exactly the app list\'s buttons can be stored on a favourite button (property 22)', fav == {p10[0]} | {ids['CMP_ROW1'] + i for i in range(15)}, str(sorted(fav)))
ok &= list(cmp(10))[0] == p10[0] and list(cmp(30))[0] == p30[0]   # Open = the first component (focus on entry), never hidden
ok &= all(states[k].get('text') == 'Apps' and states[k].get('textModel') is None for k in (10, 30))
tui = states[ids['PAGE_TUI']]
ok &= tui.tag == 'terminalUI' and int(tui.get('action')) == ids['ACT_KEYS'] in acts
tgt = lambda e: int(acts[ev[e]].get('target'))
ok &= tgt(ids['EV_OPEN']) == ids['PAGE_TUI'] and tgt(ids['EV_MAIN']) == ids['PAGE_MAIN'] and tgt(ids['EV_APP']) == ids['PAGE_APP'] and fev == {ids['EV_FOPEN']: ids['PAGE_TUI'], ids['EV_FMAIN']: ids['PAGE_MAIN'], ids['EV_FAPP']: ids['PAGE_APP']}
allids = [int(el.get('id')) for el in pa.iter() if el.get('id') is not None and el.tag != 'property']
dup = sorted({i for i in allids if allids.count(i) > 1})
C('CicApps.xml: every id unique across states, components, actions, models, events (a component id equal to a state id is never drawn, emulator-proven)',
  not dup, 'duplicates %s' % dup)
C('CicApps.xml: one Multimedia entry "Apps" (fixed text), pages 10/30/210, every action/model/event id = the shim\'s', ok)
man = open(os.path.join(HERE, 'CicApps.manifest')).read()
C('CicApps.manifest: Plugins/APP/CicApps.so, DescFile CicApps.xml, MOST connector 0 (as the proven shims)',
  '<file>/usr/Hmi/data/ro/Plugins/APP/CicApps.so</file>' in man and '{pluginDir}/CicApps.xml' in man and '<id>0</id>' in man)
print('AUDIT %s' % ('PASS' if OK else 'FAIL'))
sys.exit(0 if OK else 1)
