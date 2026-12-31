"""tests/test_car.py -- the Car app (car/apps/car) on the Mac, against a stand-in for the car (car_sim.py): faults, live values, recording, and nothing
but read requests, the engine's temporary lists and, once confirmed, "clear the fault memory".  Needs third_party/cic-bmw-diagnostics and port 10200 free.   python3 -m unittest tests.test_car -v"""
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tests'))
import car_sim  # noqa: E402

APP = os.path.join(ROOT, 'car/apps/car')

with open(os.path.join(ROOT, 'car/apps/car/values.h')) as _f:
    KEYS = re.findall(r'^    \{ "(\w+)"', _f.read(), re.M)
SRC, CAT = (os.path.join(ROOT, 'third_party', x) for x in ('cic-bmw-diagnostics', 'cic-komplett'))


@unittest.skipUnless(os.path.isdir(SRC), 'no third_party/cic-bmw-diagnostics')
class CarApp(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = tempfile.mkdtemp(prefix='car')
        subprocess.run(['sh', os.path.join(ROOT, 'car/apps/car/prepare.sh'), SRC, cls.d], check=True)
        s, c = os.path.join(cls.d, 'src/src'), os.path.join(cls.d, 'src/third_party/cfw-diag')
        cls.exe = os.path.join(cls.d, 't')
        subprocess.run(['cc', '-g', '-w', '-DLINGER_MS=1500', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', s, '-I', c, '-o', cls.exe, os.path.join(ROOT, 'tests/car_test.c'), '-I', os.path.join(ROOT, 'car/apps/car'), os.path.join(ROOT, 'car/apps/car/live.c'), os.path.join(ROOT, 'car/apps/car/units.c'), os.path.join(APP, 'engines.c')]
                       + [os.path.join(s, f) for f in ('app.c', 'catalog.c', 'proto.c', 'transport_moip.c')] + [os.path.join(c, 'moip.c'), '-lpthread', '-lm'], check=True)

    def allowed(self, *asks) -> list[bool]:
        r = subprocess.run([self.exe, 'allow'], input=''.join('%x %s\n' % (t, q.hex()) for t, q in asks), capture_output=True, text=True, check=True).stdout.split()
        self.assertEqual(len(r), len(asks))
        return [x == '1' for x in r]

    def test_only_read_requests_pass(self):
        """every service byte with every length and several fillings, to the engine and to another unit: only the five read services"""
        asks = [(t, bytes([b]) + f * (n - 1)) for t in (0x12, 0x40) for b in range(256) for n in range(1, 129) for f in (b'\0', b'\1', b'\2', b'\x10', b'\xff')]
        ok = self.allowed(*asks)
        diesel = {(t, q[1]) for (t, q), y in zip(asks, ok) if y and q[0] == 0x2C}
        self.assertEqual({q[0] for (_, q), y in zip(asks, ok) if y and q[0] != 0x2C}, set(car_sim.READS))
        self.assertEqual(diesel, {(0x12, 0x10)})                           # reading several values of a diesel (engines.h)

    def test_only_the_engines_two_lists(self):
        fill, clear = bytes.fromhex('2c01f30342020102'), bytes.fromhex('2c03f303')
        good = [(0x12, clear), (0x12, b'\x2c\x03\xf3\x02'), (0x12, fill), (0x12, fill + bytes.fromhex('44020102') * 7)]
        self.assertEqual(self.allowed(*good), [True] * 4)
        bad = [(0x40, clear), (0x40, fill), (0x12, b'\x2c\x03\xf3\x01'), (0x12, b'\x2c\x03\xf2\x03'), (0x12, b'\x2c\x03'), (0x12, clear + b'\0'), (0x12, b'\x2c\x02' + fill[2:]),
               (0x12, fill[:-1]), (0x12, fill + b'\x44'), (0x12, fill + bytes.fromhex('44020102') * 8), (0x12, bytes.fromhex('2c01f30342020002')),
               (0x12, bytes.fromhex('2c01f30342020105')), (0x12, bytes.fromhex('2c01f303f1900111')), (0x12, bytes.fromhex('2c01f30310100102'))]
        self.assertEqual(self.allowed(*bad), [False] * len(bad))

    def test_only_a_reading_of_a_diesel(self):
        one = bytes.fromhex('2c10009e')
        self.assertEqual(self.allowed((0x12, one), (0x12, one + b'\x00\x91' * 7)), [True, True])
        bad = [(0x40, one), (0xDF, one), (0x12, one[:2]), (0x12, one[:3]), (0x12, one + b'\0'), (0x12, one + b'\x00\x91' * 8), (0x12, b'\x2c\xf0\x04'), (0x12, bytes.fromhex('2cf00201024807010203024402')), (0x12, b'\x21\xf0')]
        self.assertEqual(self.allowed(*bad), [False] * len(bad))

    def test_a_diesel_of_the_e_series(self):
        """every value of an E60 535d's engine computer as BMW's own job reads it"""
        want = {k: v for k, v in car_sim.BMW_SAYS.items()}
        want = {'boost': (want['IPLAD'] - want['IPUMG']) / 1000, 'target': (want['SPLAD'] - want['IPUMG']) / 1000, 'power': want['IMOAK'] * want['INMOT'] / 7023.5,
                **{k: want[n] for k, n in {'oil': 'ITOEL', 'coolant': 'ITKUM', 'battery': 'IUBAT', 'rpm': 'INMOT', 'intake': 'ITANS', 'speed': 'IVKMH', 'pedal': 'IFPWG', 'torque': 'IMOAK',
                   'outside': 'ITUMG', 'manifold': 'IPLAD', 'ambient': 'IPUMG', 'altload': 'IGENL', 'charge': 'ITLAL', 'air': 'ILMKG', 'rail': 'IPRDR', 'fueltemp': 'ITKRS', 'inject': 'IMEIA',
                   'exhaust': 'ITAVP1', 'catalyst': 'ITAVO', 'soot': 'IMRUP', 'filter': 'IPDIP',
                   'batcur': 'IIBAT', 'battemp': 'ITBAT', 'soc': 'LADUNGSZUSTAND', 'health': 'SOH'}.items()}}
        for lists in (True, False):
            got, asked = {}, []
            for part in (KEYS[:24], KEYS[24:]):
                sim = car_sim.Car(10200, car_sim.E60)
                sim.allow_lists = lists
                (a,), _, out = self.live(sim, ['n %x 0 1' % sum(1 << KEYS.index(k) for k in part), 't 6500', 'g'])
                self.assertEqual((a['which'], a['state'], a['grouped']), ('d60m57a0', 5, int(lists)), out)
                got.update(a['v'])
                asked += sim.sent
                sim.close()
            self.assertEqual(set(got), set(want))
            for k, x in want.items():
                self.assertAlmostEqual(got[k], x, delta=0.0006 + abs(x) * 1e-5, msg=k)
            self.assertEqual({q[:2] for t, q in asked if t == 0x12 and q[0] not in (0x22, 0x1A)}, {b'\x2c\x10'})

    def test_the_battery_sensor(self):
        """charge and current out of BMW's blocks: about once a second each, the lists as quick as without them; a block the engine refuses, or never answers, is given up"""
        bits = lambda *k: sum(1 << KEYS.index(x) for x in k)
        old, rate = dict(car_sim.BLOCKS), {}
        self.addCleanup(car_sim.BLOCKS.update, old)
        for want in (bits('rpm', 'boost'), bits('rpm', 'boost', 'soc', 'batcur', 'battemp')):
            sim = car_sim.Car(10200)
            sim.delay = 0.04
            (a, b), _, _ = self.live(sim, ['n %x 0 1' % want, 't 5000', 'g', 't 4000', 'g'])
            rate[want] = b['rate']
            asked = [q.hex() for _, q in sim.sent if q[0] == 0x22]
            sim.close()
        self.assertEqual([round(b['v'][k], 1) for k in ('soc', 'batcur', 'battemp')], [80.0, -9.6, -5.0])
        self.assertTrue(all(6 <= asked.count(x) <= 10 for x in ('22402b', '22403b')), (asked.count('22402b'), asked.count('22403b')))
        self.assertGreater(min(rate.values()), 0.8 * max(rate.values()), rate)
        car_sim.BLOCKS.clear()
        sim = car_sim.Car(10200)
        (a,), _, out = self.live(sim, ['n %x 0 1' % bits('rpm', 'soc', 'batcur'), 't 6500', 'g'])
        self.assertEqual((a['v'], a['state']), ({'rpm': 2140}, 5))
        self.assertEqual([sum(q == bytes.fromhex(x) for _, q in sim.sent) for x in ('22402b', '22403b')], [1, 1])
        self.assertIn('the engine has no 403B', out)
        sim.close()
        car_sim.BLOCKS.update({**old, 0x403B: bytes(8) + b'\x11' * 36})          # no capacity known: no charge, never a division by 0
        sim = car_sim.Car(10200)
        (a,), _, _ = self.live(sim, ['n %x 0 1' % bits('rpm', 'soc', 'batcur'), 't 6500', 'g'])
        self.assertEqual((set(a['v']), a['state']), ({'rpm', 'batcur'}, 5))

    def test_the_diesels_hud_values_come_more_often(self):
        hud = 1 << KEYS.index('rpm') | 1 << KEYS.index('boost')
        sim = car_sim.Car(10200, car_sim.E60)
        sim.delay = 0.04
        (a, b), _, _ = self.live(sim, ['n %x %x 1' % (sum(1 << KEYS.index(k) for k in ('oil', 'coolant', 'battery', 'intake', 'charge', 'rail', 'torque', 'speed')) | hud, hud), 't 6000', 'g', 't 2000', 'g'])
        asked = [q for _, q in sim.sent if q[:2] == b'\x2c\x10'][-40:]
        print('\ndiesel, 40 ms an answer: %.1f readings a second' % b['rate'], file=sys.stderr)
        self.assertGreater(b['rate'], 14)
        self.assertTrue(28 <= sum(q[2:4] == b'\x00\x9e' for q in asked) <= 32, [q.hex() for q in asked[-8:]])

    def test_an_unknown_diesel_is_left_alone(self):
        sim = car_sim.Car(10200, {0x12: ((0x4C99, 0x0010), ())})
        (a,), _, _ = self.live(sim, ['n ff 0 1', 't 6500', 'g'])
        self.assertEqual((a['state'], a['engine'], a['v']), (4, 0x4C990010, {}))
        self.assertEqual({q[0] for _, q in sim.sent} - {0x22, 0x1A}, set())

    def live(self, sim, script):
        """[the state at each g]"""
        d = tempfile.mkdtemp(prefix='carlive')
        self.addCleanup(sim.close)
        r = subprocess.run([self.exe, 'live'], input='\n'.join(script) + '\n', capture_output=True, text=True, cwd=d, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr[-1500:])
        for t, q in sim.sent:
            self.assertTrue(q[0] in car_sim.READS or (q[0] == 0x2C and t == 0x12), (t, q.hex()))
        return [json.loads(l) for l in r.stdout.splitlines() if l.startswith('{')], d, r.stdout

    def test_live_values(self):
        sim = car_sim.Car(10200)
        (a, b, c, d), where, out = self.live(sim, ['t 300', 'g', 'n ff 0 1', 't 6500', 'g', 'n 1ff 0 1', 't 1500', 'g', 'n 0 0 0', 't 2200', 'g'])
        self.assertEqual((a['state'], a['v']), (0, {}))                    # nobody looks: not connected
        v = b['v']
        for k, x in (('boost', (0x49F6 - 0x2CC1) * 0.08291752636 / 1000), ('oil', 104.3), ('coolant', 96), ('battery', 14.1), ('rpm', 2140), ('intake', 30.75), ('load', 46.1), ('fuel', 38)):
            self.assertAlmostEqual(v[k], x, delta=0.05 if x < 200 else 1, msg=k)
        self.assertEqual((b['state'], b['grouped']), (5, 1))
        self.assertGreater(b['rate'], 5)
        self.assertNotIn('speed', c['v'])                                  # this engine has no 4AB1: the others go on
        self.assertEqual(c['v']['rpm'], 2140)
        self.assertEqual((d['state'], d['v']), (0, {}))
        self.assertIn('the engine has no 4AB1', out)
        print('\nlive: %.1f rounds a second with lists' % b['rate'], file=sys.stderr)

    def test_the_huds_values_come_more_often(self):
        """ten values ticked, 40 ms an answer as on the car: engine speed and gear, for the head-up display, are read three times as often as the rest"""
        hud = 1 << KEYS.index('rpm') | 1 << KEYS.index('gear')
        on = sum(1 << KEYS.index(k) for k in ('boost', 'oil', 'coolant', 'battery', 'intake', 'load', 'fuel', 'torque')) | hud
        for want in (on, 0xFF | hud):
            sim = car_sim.Car(10200)
            sim.delay = 0.04
            (a, b), _, out = self.live(sim, ['n %x %x 1' % (want, hud), 't 6000', 'g', 't 2000', 'g'])
            lists = [q[1:] for _, q in sim.sent if q[:2] == b'\x22\xf3'][-40:]
            quick, rest = lists.count(b'\xf3\x03'), lists.count(b'\xf3\x02')
            print('\n40 ms an answer: %.1f readings a second' % b['rate'], file=sys.stderr)
            self.assertGreater(b['rate'], 14)
            self.assertTrue(28 <= quick <= 32 and rest == 40 - quick, (quick, rest, out))
            self.assertEqual((b['v']['rpm'], b['v']['gear'], b['v']['oil'], b['v']['fuel']), (2140, 4, 104.3, 38))
            sim.close()

    def test_a_short_absence_keeps_the_line(self):
        sim = car_sim.Car(10200)
        (a, b), _, _ = self.live(sim, ['n ff 0 1', 't 5000', 'g', 'n 0 0 0', 't 700', 'n ff 0 1', 't 300', 'g'])
        self.assertEqual((a['state'], b['state'], b['v']['rpm']), (5, 5, 2140))
        self.assertEqual(sim.most, 1)
        calls = sim.sessions
        self.assertLessEqual(calls, 1)                                     # the gateway that answers is found with the first call, and kept

    def test_signed_and_single(self):
        sim = car_sim.Car(10200)
        sim.allow_lists = False                                            # an engine without lists: one by one
        bits = 1 << KEYS.index('torque') | 1 << KEYS.index('charge1')
        (a,), _, _ = self.live(sim, ['n %x 0 1' % bits, 't 6500', 'g'])
        self.assertEqual((a['v'], a['grouped']), ({'torque': -40.0, 'charge1': -5.0}, 0))

    def test_rev_band(self):
        exe = os.path.join(self.d, 'band')
        src = '#include <stdio.h>\n#include <string.h>\n#include "revband.h"\nint main(void) { int m, r; for (m = 4000; m <= 9000; m += 100) for (r = -50; r < 10500; r += 50) {' \
              ' HudScene s; int top = (m / 1000 + 1) * 1000; unsigned i, red = 0; memset(&s, 0, sizeof s); revband(&s, r, m, top, (r / 50 + m / 100) % 13 - 1); for (i = 0; i < s.npoly; i++) red += s.poly[i].colour == HUD_RED;' \
              ' for (i = 0; i < s.npoly; i++) { HudPoly *p = &s.poly[i]; int k, plus = 0, minus = 0; for (k = 0; k < p->n; k++) {' \
              ' unsigned char *a = p->xy + 2 * k, *b = p->xy + 2 * ((k + 1) % p->n), *c = p->xy + 2 * ((k + 2) % p->n); int z = (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]); plus += z > 0; minus += z < 0; }' \
              ' if (plus && minus) { printf("%d %d: shape %u is not convex\\n", m, r, i); return 1; } }' \
              ' if (!hud_scene_ok(&s) || s.npoly > 16 || s.npoly < 4 || (r >= m) != (red > 1)) { printf("%d %d: %u shapes, %u red\\n", m, r, s.npoly, red); return 1; } } return 0; }'
        car, plat = os.path.join(ROOT, 'car/apps/car'), os.path.join(ROOT, 'car/platform')
        subprocess.run(['cc', '-Wall', '-I', car, '-I', plat, '-x', 'c', '-', os.path.join(car, 'revband.c'), '-lm', '-o', exe], input=src, text=True, check=True)
        p = subprocess.run([exe], capture_output=True, text=True)
        self.assertEqual((p.returncode, p.stdout), (0, ''))                 # every speed and Max rpm: within the display's rules; the band red from Max rpm on
        cover = '#include <stdio.h>\n#include <string.h>\n#include "revband.h"\nstatic int in(const HudPoly *p, double x, double y) { int k, a = 0, b = 0; for (k = 0; k < p->n; k++) {' \
                ' const unsigned char *u = p->xy + 2 * k, *v = p->xy + 2 * ((k + 1) % p->n); double z = (v[0] - u[0]) * (y - u[1]) - (v[1] - u[1]) * (x - u[0]); a += z > 0; b += z < 0; } return !(a && b); }\n' \
                'int main(void) { static unsigned char was[126][126]; int r, x, y; unsigned i, base; HudScene s; memset(&s, 0, sizeof s); revband(&s, 0, 6500, 7000, 1); base = s.npoly;' \
                ' for (r = 0; r <= 7000; r += 20) { memset(&s, 0, sizeof s); revband(&s, r, 6500, 7000, 1); for (x = 0; x < 126; x++) for (y = 0; y < 126; y++) { int c = 0;' \
                ' for (i = base; i < s.npoly; i++) c |= in(&s.poly[i], x + 0.5, y + 0.5); if (was[x][y] && !c) { printf("%d rpm: %d,%d\\n", r, x, y); return 1; } was[x][y] = c; }' \
                ' for (i = 0; i < s.npoly; i++) { int k; for (k = 0; k < 2 * s.poly[i].n; k++) if (s.poly[i].xy[k] > 113) { printf("%d rpm: off the display\\n", r); return 1; } } } return 0; }'
        subprocess.run(['cc', '-Wall', '-I', car, '-I', plat, '-x', 'c', '-', os.path.join(car, 'revband.c'), '-lm', '-o', exe], input=cover, text=True, check=True)
        p = subprocess.run([exe], capture_output=True, text=True)
        self.assertEqual((p.returncode, p.stdout), (0, ''))                 # a longer band covers a shorter one completely (it is painted over it), and nothing is past the display's edge

    def test_gear(self):
        sim = car_sim.Car(10200)
        (a,), _, _ = self.live(sim, ['n %x 0 1' % (0xFF | 1 << KEYS.index('gear')), 't 4500', 'g'])
        self.assertEqual((a['v']['gear'], a['v']['rpm'], a['grouped']), (4, 2140, 1))
        self.assertEqual({t for t, q in sim.sent if t not in (0x12, 0xDF, 0xEF)}, set())      # from the engine: no gearbox computer is asked

    def test_power(self):
        sim = car_sim.Car(10200)
        (a,), _, _ = self.live(sim, ['n %x 0 1' % (1 << KEYS.index('power')), 't 3500', 'g'])
        self.assertAlmostEqual(a['v']['power'], -40 * 2140 / 7023.5, delta=0.01)        # torque x engine speed, neither of them ticked

    def test_power_only_from_one_moment(self):
        """torque in the slow list, engine speed in the quick one and racing up: never an old torque times a new engine speed"""
        sim, speed, turn, good, was = car_sim.Car(10200), [1000], [0], set(), dict(car_sim.ENGINE)
        self.addCleanup(car_sim.ENGINE.update, was)
        sim.delay = 0.02

        def before(q):
            if q == b'\x22\xf3\x03':
                speed[0] = speed[0] + 211 if speed[0] < 6000 else 1000
                car_sim.ENGINE[0x4807] = speed[0].to_bytes(2, 'big')
            elif q == b'\x22\xf3\x02':
                turn[0] = turn[0] % 90 + 7
                car_sim.ENGINE[0x58D1] = bytes([turn[0]])
                good.add(8 * turn[0] * speed[0] / 7023.5)
        sim.before = before
        hud = 1 << KEYS.index('rpm')
        got, _, _ = self.live(sim, ['n %x %x 1' % (0xFF | 1 << KEYS.index('power') | hud, hud), 't 5000'] + ['g', 't 37'] * 40)
        seen = {g['v']['power'] for g in got if 'power' in g['v']}
        self.assertGreater(len(seen), 5)
        self.assertEqual({x for x in seen if min(abs(x - y) for y in good) > 0.002}, set())

    def test_another_engine_is_left_alone(self):
        sim = car_sim.Car(10200, {0x12: (0x0F13F0, ())})
        (a,), _, _ = self.live(sim, ['n ff 0 1', 't 4500', 'g'])
        self.assertEqual((a['state'], a['engine'], a['v']), (4, 0x0F13F0, {}))
        self.assertEqual({q for t, q in sim.sent if q[0] == 0x2C or q[1] != 0xF1 and q != b'\x1a\x80'}, set())

    def test_makes_way_and_records(self):
        sim = car_sim.Car(10200)
        (a, b, c), d, _ = self.live(sim, ['n 3 1 1', 't 3500', 'r 3', 't 2000', 'n 3 0 0', 't 500', 'g', 'y 1', 'g', 'y 0', 't 4000', 'g', 'r 0', 't 300'])
        self.assertEqual((a['rec'], a['state']), (1, 5))                   # it records without anybody looking
        self.assertEqual(sim.most, 1)                                      # never two connections
        self.assertEqual(c['v']['oil'], 104.3)
        with open(os.path.join(d, 'rec-01.csv')) as f:
            rows = f.read().splitlines()
        self.assertTrue(rows[0].startswith('seconds,Boost [bar],Oil [degC],started 20'), rows[0])
        self.assertGreater(len(rows), 20)
        self.assertTrue(all(len(r.split(',')) == 3 and float(r.split(',')[2]) == 104.3 for r in rows[1:]), rows[1:4])

    def test_clear(self):
        """asks first, never with the engine running, a report before, one unit or all, nothing but 14 FF FF FF to the units meant"""
        car, d = car_sim.Car(10200), tempfile.mkdtemp(prefix='carclear')
        self.addCleanup(car.close)
        p = subprocess.Popen([self.exe, CAT if os.path.isdir(CAT) else SRC, d], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.addCleanup(lambda: (p.stdin.close(), p.wait(20), p.stdout.close()))

        def do(*cmd):
            p.stdin.write('\n'.join(cmd) + '\np\n')
            return list(iter(lambda: p.stdout.readline().rstrip('\n'), '--'))
        press = lambda rows, text: do('s %d' % next(i for i, r in enumerate(rows) if text in r), 'w')
        cleared = lambda: [t for t, q in car.sent if q[0] == 0x14]
        do()                                                                # a row can be pressed once it was shown
        rows = do('s 0', 'w')
        page = press(rows, 'N63')
        ask = press(page, 'Clear faults of this unit')
        self.assertEqual((ask[0], cleared()), ('Cancel', []))
        self.assertIn('Vehicle stopped, ignition on, engine off', ask)
        page = press(ask, 'Cancel')
        self.assertEqual(cleared(), [])
        page = press(press(page, 'Clear faults of this unit'), 'Yes, clear')               # 2140 rpm
        self.assertTrue(any('engine is running' in r for r in page), page)
        self.assertEqual(cleared(), [])
        car.engine_off = True
        page = press(press(page, 'Clear faults of this unit'), 'Yes, clear')
        self.assertEqual(cleared(), [0x12])
        with open(os.path.join(d, 'before-clear.txt')) as f:
            self.assertIn('DTC\t021201', f.read())
        self.assertFalse(any('021201' in r for r in page), page)
        press(press(press(page, 'Back'), 'Clear all faults'), 'Yes, clear')
        self.assertEqual(cleared(), [0x12, 0x40])                           # only the unit that still had one
        os.chmod(d, 0o500)                                                  # the report cannot be written
        car.units[0x12] = car_sim.UNITS[0x12]
        self.addCleanup(os.chmod, d, 0o700)
        os.chmod(os.path.join(d, 'before-clear.txt'), 0o400)
        page = press(do('s 0', 'w'), 'N63')
        page = press(press(page, 'Clear faults of this unit'), 'Yes, clear')
        self.assertTrue(any('could not be saved' in r for r in page), page)
        self.assertEqual(cleared(), [0x12, 0x40])

    def test_clear_on_a_diesel(self):
        """the engine speed of an E60's diesel counts too"""
        car, d = car_sim.Car(10200, car_sim.E60), tempfile.mkdtemp(prefix='carclear')
        self.addCleanup(car.close)
        p = subprocess.Popen([self.exe, CAT if os.path.isdir(CAT) else SRC, d], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.addCleanup(lambda: (p.stdin.close(), p.wait(20), p.stdout.close()))

        def do(*cmd):
            p.stdin.write('\n'.join(cmd) + '\np\n')
            return list(iter(lambda: p.stdout.readline().rstrip('\n'), '--'))
        press = lambda rows, text: do('s %d' % next(i for i, r in enumerate(rows) if text in r), 'w')
        cleared = lambda: [(t, q) for t, q in car.sent if q[0] == 0x14]
        do()
        page = press(do('s 0', 'w'), 'M57')
        page = press(press(page, 'Clear faults of this unit'), 'Yes, clear')
        self.assertTrue(any('engine is running' in r for r in page), page)
        self.assertEqual(cleared(), [])
        car.engine_off = True
        press(press(page, 'Clear faults of this unit'), 'Yes, clear')
        self.assertEqual(cleared(), [(0x12, b'\x14\xff\xff')])

    def test_whole_diagnosis(self):
        car = car_sim.Car(10200)
        self.addCleanup(car.close)
        cat = CAT if os.path.isdir(CAT) else SRC
        p = subprocess.Popen([self.exe, cat, self.d], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

        def do(*cmd):
            p.stdin.write('\n'.join(cmd) + '\np\n')
            out = []
            while True:
                l = p.stdout.readline().rstrip('\n')
                if l in ('--', ''):
                    return out
                out.append(l)
        first = do()
        self.assertEqual(first[0], 'Read fault memory')
        self.assertEqual(car.sent, [])                                      # nothing before the user asks
        rows = do('s 0', 'w')
        self.assertIn('3 faults', rows[1])
        self.assertIn('5 units', rows[1])
        engine = next(i for i, r in enumerate(rows) if r.startswith('2 '))
        page = do('s %d' % engine)
        self.assertIn('MSD85L6 (12)', page[2])
        self.assertTrue(any(r.startswith('021201  ') and 'nergy' in r for r in page), page)
        fault = do('s %d' % next(i for i, r in enumerate(page) if r.startswith('021201')), 'w')
        self.assertTrue(fault[1].startswith('Fault 021201'), fault)
        everything = first + rows + page + fault + do('s 0') + do('s 0')
        p.stdin.close()
        self.assertEqual(p.wait(20), 0)
        p.stdout.close()
        self.assertEqual({q[0] for _, q in car.sent} - set(car_sim.READS), set())
        print('\n%d requests, services %s\n%s' % (len(car.sent), sorted('%02X' % x for x in {q[0] for _, q in car.sent}), '\n'.join('  ' + r for r in rows + ['..'] + page)), file=sys.stderr)


if __name__ == '__main__':
    unittest.main()
