"""tests/test_units.py -- the Car app's units (car/apps/car/units.c) on the Mac: BMW's settings file, a change heard on the message trace, what is shown.
python3 -m unittest tests.test_units"""
import os
import socket
import subprocess
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, 'car/apps/car')
MAIN = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "units.h"
#include "pages.h"
int main(int argc, char **argv) {
    Units u; int i, k, was; char t[16]; memset(&u, 0, sizeof u);
    if (!strcmp(argv[1], "file")) { i = units_file(argv[2], &u); printf("%d %d %d %d\n", i, u.temp, u.dist, u.press); return 0; }
    if (!strcmp(argv[1], "poll")) { for (i = was = 0; i < 300 && was < atoi(argv[2]); i++) { if (units_poll(&u)) { was++; printf("%d %d %d %d %d\n", u.temp, u.dist, u.press, u.power, u.torque); } usleep(10000); } return 0; }
    u.temp = atoi(argv[2]); u.dist = atoi(argv[3]); u.press = atoi(argv[4]); u.power = atoi(argv[5]); u.torque = atoi(argv[6]); units_set(&u);
    for (i = 0; i < NV; i++) { value_text(t, i, shown(i, BASE[i].warn ? BASE[i].warn : BASE[i].hi)); printf("%s|%s|%s|%g|%g|%g\n", V[i].key, t, V[i].unit, V[i].lo, V[i].hi, V[i].warn); }
    if (shown(0, NOVAL) != NOVAL) printf("a value that is not there was converted\n");
    return 0;
}
'''


class Units(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.d = tempfile.mkdtemp(prefix='units')
        cls.srv = socket.create_server(('127.0.0.1', 0))
        cls.exe = os.path.join(cls.d, 't')
        subprocess.run(['cc', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-DTRACE_PORT=%d' % cls.srv.getsockname()[1], '-I', APP, '-x', 'c', '-', os.path.join(APP, 'units.c'),
                        os.path.join(APP, 'engines.c'), os.path.join(APP, 'pages.c'), os.path.join(APP, 'draw.c'), '-lm', '-o', cls.exe], input=MAIN, text=True, check=True)

    @classmethod
    def tearDownClass(cls):
        cls.srv.close()

    def run_(self, *a):
        return subprocess.run([self.exe, *map(str, a)], capture_output=True, text=True, check=True, timeout=30).stdout.splitlines()

    @staticmethod
    def block(*v):
        return b'\xc0\x3c\x00\x20' + b''.join(x.to_bytes(4, 'big') for x in v)

    def test_file(self):
        d = tempfile.mkdtemp(prefix='reg')
        f = [os.path.join(d, 'reg_hu.efs.ffs.%d' % i) for i in (0, 1)]
        self.assertEqual(self.run_('file', d), ['0 0 0 0'])
        for x, v, age in ((f[0], (3, 2, 1, 1, 1, 3, 3, 1), 100), (f[1], (3, 2, 1, 2, 2, 3, 2, 1), 200)):
            with open(x, 'wb') as h:
                h.write(b'\0\x55\0\1' * 90 + self.block(3, 2, 1, 0xF0000000, 1, 3, 3, 1) + b'\xc0\x3c' + self.block(*v) + b'\xff\xff\0\4rest')
            os.utime(x, (1e9 - age, 1e9 - age))
        self.assertEqual(self.run_('file', d), ['1 1 1 3'])                 # the newer of the two; what only looks like a block is passed over
        os.utime(f[1], (1e9, 1e9))
        self.assertEqual(self.run_('file', d), ['1 2 2 2'])
        for x in f:
            with open(x, 'wb') as h:
                h.write(self.block(3, 2, 1, 1, 1, 3, 3, 1)[:-3])
        self.assertEqual(self.run_('file', d), ['0 0 0 0'])                 # cut short

    def test_heard(self):
        p = subprocess.Popen([self.exe, 'poll', '2'], stdout=subprocess.PIPE, text=True)
        c = self.srv.accept()[0]
        first = b'[05:00=>HMI 0:22:32.676] 0xC1F 0xC - (0012) 03 02 01 02 04 03 01 03 02 02 02 01 ............\n'
        c.sendall(b'client connected\n[40:01=>HMI 0:22:11.423] 0xC02 0xC - (0799)' + b' 00' * 799 + b'\n[05:00=>HMI 0:22:31.000] 0x220 0xC - (0008) 00 00 01 01 00 00 01 00\n' + first[:50])
        c.sendall(first[50:] + b'[HMI=>05:00 0:22:40.797] 0xC1E 0x0 - (0012) 00 00 00 01 00 00 00 00 00 00 00 00\n')
        p2 = b'[05:00=>HMI 0:22:53.774] 0xC1F 0xC - (0012) 03 02 01 01 04 03 01 03 02 02 01 01 ............\n'
        import time
        time.sleep(0.3)
        c.sendall(p2)
        self.assertEqual(p.communicate(timeout=20)[0].splitlines(), ['2 1 3 2 2', '1 1 3 2 1'])
        c.settimeout(2)
        self.assertEqual(c.recv(100), b'')                                  # it never says a word
        c.close()

    def test_shown(self):
        rows = lambda *u: {l.split('|')[0]: l.split('|')[1:] for l in self.run_('set', *u)}
        user = rows(1, 1, 3, 2, 1)                                          # the user's car: C, km, psi, hp, Nm
        self.assertEqual(user['boost'], ['14.5', 'psi', '-16', '18', '14.5038'])
        self.assertEqual(user['turbo1'][:2], ['31.9', 'psi'])
        self.assertEqual((user['brake'][:2], user['rail1'][:2]), (['120', 'bar'], ['220', 'bar']))
        self.assertEqual((user['oil'][:2], user['speed'][:2], user['torque'][:2], user['power'][:2]), (['130', '\x7fC'], ['250', 'km/h'], ['700', 'Nm'], ['493', 'hp']))
        other = rows(2, 2, 2, 1, 2)
        self.assertEqual(other['oil'], ['266', '\x7fF', '30', '320', '266'])
        self.assertEqual((other['speed'][:2], other['boost'][:2], other['ambient'][:2], other['power'][:2], other['torque'][:2]), (['155', 'mph'], ['100', 'kPa'], ['110', 'kPa'], ['368', 'kW'], ['516', 'lb-ft']))
        self.assertEqual(rows(1, 1, 1, 0, 0)['manifold'][:2], ['2.20', 'bar'])
        base = rows(0, 0, 0, 0, 0)
        self.assertEqual((base['manifold'][:2], base['power'][:2]), (['2200', 'hPa'], ['500', 'PS']))
        for u in ((1, 1, 3, 2, 1), (2, 2, 2, 1, 2), (0, 0, 0, 0, 0)):
            for k, r in rows(*u).items():
                self.assertLess(len(r[1]), 6, k)                            # fits the head-up display's unit
                self.assertLess(float(r[2]), float(r[3]), k)


if __name__ == '__main__':
    unittest.main()
