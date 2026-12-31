#!/usr/bin/env python3
"""car/apps/car/engines.py PRG_DIR -- the engines the Car app can read, from BMW's own files -> engines_tab.h (docs/car-data.md, "Engines")

PRG_DIR: the engine computers' .prg files of ISTA (Rheingold/Ecu).  Every value of values.h has one of BMW's short names (NAMES), the same in
every engine; number, size and conversion come from the table of each file.  Which engine computer a file is for comes from the catalogue of
cic-bmw-diagnostics.  Engines whose values are all the same share a table.  A unit we do not expect, or an engine without its speed: an error or
left out, never a guess.  Only reads."""
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '../../../third_party/cic-bmw-diagnostics')
sys.path.insert(0, os.path.join(SRC, 'tools'))
import prg  # noqa: E402

# value -> BMW's names, the first an engine has counts; "-": another value subtracted.  Unit and factor: from BMW's unit to that of values.h
NAMES = {
    'boost': ('IPSAU-IPUMG IPLAD-IPUMG', {'hPa': 0.001}), 'oil': ('ITOEL', {'C': 1}), 'coolant': ('ITKUM', {'C': 1}), 'battery': ('STAT_0X586A_WERT IUBAT', {'V': 1}),
    'rpm': ('INMOT', {'rpm': 1}), 'intake': ('ITANS', {'C': 1}), 'load': ('ILASB', {'%': 1}), 'fuel': ('IKTFS', {'l': 1}), 'speed': ('IVKMH', {'km/h': 1}),
    'pedal': ('IFPWG', {'%': 1}), 'brake': ('IPBRE', {'bar': 1}), 'torque': ('IMOAK', {'Nm': 1}), 'ignition': ('IZWZ1', {'deg': 1}), 'lambda1': ('ILAB1', {'-': 1}),
    'lambda2': ('ILAB2', {'-': 1}), 'radiator': ('ITKKA', {'C': 1}), 'outside': ('ITUMG', {'C': 1}), 'charge1': ('STAT_0X4816_WERT', {'C': 1}),
    'charge2': ('STAT_0X4819_WERT', {'C': 1}), 'exhaust1': ('STAT_0X5896_WERT', {'C': 1}), 'exhaust2': ('STAT_0X5897_WERT', {'C': 1}), 'ecu': ('ITSGI', {'C': 1}),
    'manifold': ('IPSAU IPLAD', {'hPa': 1}), 'ambient': ('IPUMG', {'hPa': 1}), 'turbo1': ('STAT_0X4814_WERT', {'hPa': 1}), 'turbo2': ('STAT_0X4817_WERT', {'hPa': 1}),
    'waste1': ('STAT_0X4AAB_WERT', {'%': 1}), 'waste2': ('STAT_0X4AAC_WERT', {'%': 1}), 'air1': ('IMLUF', {'kg/h': 1}), 'air2': ('IMLU2', {'kg/h': 1}),
    'rail1': ('STAT_0X481A_WERT', {'hPa': 0.001}), 'rail2': ('STAT_0X481B_WERT', {'hPa': 0.001}), 'flow': ('IKRAN', {'l/h': 1}), 'altload': ('IGENA IGENL', {'%': 1}),
    'alttemp': ('ITGEE', {'C': 1}), 'power': ('IMOAK*INMOT', {'Nm': 1 / 7023.5}), 'gear': ('SBEGA', {'-': 1}),
    'battemp': ('STAT_0X58AC_WERT ITBAT', {'C': 1})}
DIESEL = {'charge': ('ITLAL', {'C': 1}), 'target': ('SPLAD-IPUMG', {'hPa': 0.001}), 'air': ('ILMKG', {'kg/h': 1}), 'rail': ('IPRDR', {'bar': 1}), 'fueltemp': ('ITKRS', {'C': 1}),
          'inject': ('IMEIA', {'mg': 1}), 'exhaust': ('ITAVP1', {'C': 1}), 'catalyst': ('ITAVO', {'C': 1}), 'soot': ('IMRUP', {'g': 1}), 'filter': ('IPDIP', {'hPa': 1}),
          'batcur': ('IIBAT', {'A': 1, '-': 1})}
# values that BMW reads in a job of its own: a block, 22 <number>.  value -> number, where it begins in the answer, bytes, factor, offset, the byte that is its 100 %, sign and amount.
# U: STATUS_BZEDIAG and STATUS_MESSWERTE_IBS of msd85l6; K: STATUS_SYSTEMCHECK_PM_INFO_2.  Each compared with what the job makes of the same bytes (EdiabasLib), K in every file of the table
BLOCKS = {'U': {'soc': (0x403B, 10, 1, 100, 0, 3, 0), 'batcur': (0x402B, 7, 2, 0.08, -200, 0, 0)}, 'K': {'soc': (0x4023, 20, 1, 0.390625, 0, 0, 0), 'health': (0x4023, 4, 1, 0.390625, 0, 0, 1)}}
OTHER_HEALTH = 'd50'                                       # DDE 5: another conversion there, left out
RANGE = {'rpm': (0, 5000, 4600), 'boost': (-0.5, 2.5, 0), 'manifold': (0, 3500, 0)}         # of a diesel: scale from, to, orange from; else as in values.h
UNITS = {'°C': 'C', '° C': 'C', 'deg C': 'C', 'degC': 'C', 'Grad C': 'C', 'mbar': 'hPa', 'Volt': 'V', '1/min': 'rpm', 'Kg/h': 'kg/h', 'mg/cyc': 'mg', 'mg/hub': 'mg', '°KW': 'deg', '° KW': 'deg',
         '°CRK': 'deg', '': '-', 'l/hr': 'l/h', 'Liter': 'l', 'L': 'l'}
SIZE = {'char': 1, 'integer': 2, 'int': 2, 'long': 4}


def num(s):
    """BMW's number; 0,10000000149 is a rounding of the file, 0.1 is meant"""
    x = float((s or '0').replace(',', '.')) if s != '-' else 0.0
    return round(x, 3) if abs(x - round(x, 3)) < 1e-6 * abs(x) else x


def keys():
    with open(os.path.join(HERE, 'values.h')) as f:
        return re.findall(r'^    \{ "(\w+)", "', f.read(), re.M)


def engine(path):
    """{value: (number, bytes, factor, offset, minus, its factor, times, place in a block, its 100 %, sign)} of a .prg, None if it has no table we can read; 'U' or 'K'"""
    t = {n: rows for n, rows in prg.tables(path, {'SG_FUNKTIONEN', 'MESSWERTETAB'}) if rows}
    how = 'U' if 'SG_FUNKTIONEN' in t else 'K'
    rows = {r['ARG'].upper(): r for r in reversed(t.get('SG_FUNKTIONEN') or t.get('MESSWERTETAB') or []) if re.match(r'0x[0-9a-fA-F]{4}$', r['ID'])}
    with open(path, 'rb') as f:
        plain = f.read().translate(bytes(i ^ 0xF7 for i in range(256)))
    if 'INMOT' not in rows or how == 'K' and b'\x12\xf1\x2c\x10' not in plain:
        return None, how                                   # K: only engines BMW itself asks with 2C 10 <numbers>
    got = {}
    for key, (names, units) in {**NAMES, **(DIESEL if how == 'K' else {})}.items():
        for name in names.split():
            a, op, b = re.match(r'(\w+)([-*]?)(\w*)$', name).groups()
            if a not in rows or b and b not in rows:
                continue
            r = rows[a]
            unit, size = UNITS.get(r['EINHEIT'], r['EINHEIT']), SIZE[r['DATENTYP'].split()[-1]] * (-1 if r['DATENTYP'].startswith('signed') else 1)
            if unit not in units and not (unit == '-' and len(units) == 1 and how == 'U'):
                raise SystemExit('%s: %s (%s) is in "%s", not expected' % (os.path.basename(path), key, a, r['EINHEIT']))
            f, mul, add = units.get(unit, 1), num(r['MUL']) / (num(r['DIV']) or 1), num(r['ADD'])
            did, m2 = (lambda n: int(rows[n]['ID'], 16)), 0.0
            if op == '-':
                q = rows[b]
                if q['EINHEIT'] != r['EINHEIT'] or q['DATENTYP'] != r['DATENTYP']:
                    raise SystemExit('%s: %s: %s and %s are not of the same kind' % (os.path.basename(path), key, a, b))
                m2, add = num(q['MUL']) / (num(q['DIV']) or 1), add - num(q['ADD'])
            got[key] = (did(a), size, mul * f, add * f, did(b) if op == '-' else 0, m2 * f, did(b) if op == '*' else 0, 0, 0, 0)
            break
    for key, (did, at, size, mul, add, of, sign) in BLOCKS[how].items():
        if (b'\x22' + did.to_bytes(2, 'big') + b'\x01\x10') in plain and not (key == 'health' and os.path.basename(path).startswith(OTHER_HEALTH)):       # the job asks for it
            got[key] = (did, size, mul, add, 0, 0.0, 0, at, of, sign)
    return got, how


def main():
    if len(sys.argv) != 2 or not os.path.isdir(sys.argv[1]):
        raise SystemExit(__doc__)
    ids = {}
    with open(os.path.join(SRC, 'catalog', 'ecus.tsv')) as f:
        for l in f:
            c = l.rstrip('\n').split('\t')
            if len(c) > 7 and c[2] == '12' and '*' not in (c[4], c[3] if c[1] == 'KWP' else '') and len(c[3]) <= 4:
                ids.setdefault(c[5].lower(), {})[int(c[4], 16) if c[1] == 'UDS' else int(c[3], 16) << 16 | int(c[4], 16)] = c[7]
    order, tables = keys(), []
    if set(order) != set(NAMES) | set(DIESEL) | {k for b in BLOCKS.values() for k in b}:
        raise SystemExit('values.h and engines.py do not have the same values: %s' % sorted(set(order) ^ (set(NAMES) | set(DIESEL) | {k for b in BLOCKS.values() for k in b})))
    for path in sorted(glob.glob(os.path.join(sys.argv[1], '*.prg')), key=lambda p: (not os.path.basename(p).startswith('msd85l6'), p)):
        name = os.path.basename(path)[:-4].lower()
        got, how = engine(path)
        if how == 'U' and name != 'msd85l6':                # the F-series: only the engine this was made on
            continue
        if not got or name not in ids:
            print('%-10s left out: %s' % (name, 'not in the catalogue' if got else 'no values we can read'))
            continue
        same = next((t for t in tables if t[1:] == (how, got)), None)
        if not same:
            tables.append(([], how, got))
            same = tables[-1]
        same[0].append(name)
    out = ['/* made by engines.py from BMW\'s files (ISTA, Rheingold/Ecu): do not edit.  Read: number, bytes (negative: signed), factor, offset, number subtracted, its factor, number multiplied, scale of its own; in a block: place, its 100 %, sign */']
    for n, (names, how, got) in enumerate(tables):
        out.append('/* %s: %s */' % (', '.join(names), '; '.join(sorted({d for x in names for d in ids[x].values()}))))
        out.append('static const unsigned long I%d[] = { %s, 0 };' % (n, ', '.join('0x%XUL' % i for i in sorted({i for x in names for i in ids[x]}))))
        out.append('static const Read R%d[NV] = {' % n)
        for k in order:
            r, s = got.get(k), RANGE.get(k, (0, 0, 0)) if how == 'K' else (0, 0, 0)
            out.append('    { %s },%s/* %s */' % ('0x%04X, %d, %.10g, %.10g, 0x%X, %.10g, 0x%X, %g, %g, %g' % (*r[:7], *s) + (', %d, %d, %d' % r[7:] if r[7] else '') if r else '0', ' ', k))
        out.append('};')
    out.append('const Engine ENGINES[] = {')
    out += ['    { "%s", \'%s\', I%d, R%d },' % (names[0], how, n, n) for n, (names, how, _) in enumerate(tables)]
    out.append('};\nconst int NENGINES = %d;' % len(tables))
    with open(os.path.join(HERE, 'engines_tab.h'), 'w') as f:
        f.write('\n'.join(out) + '\n')
    for names, how, got in tables:
        print('%s %-34s %d values' % (how, ', '.join(names)[:80], len(got)))


if __name__ == '__main__':
    main()
