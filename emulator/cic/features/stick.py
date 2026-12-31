"""A USB stick in the unit's socket: `cic run [--recovery DUMP] --stick DIR`, `cic ctl stick DIR`.  A copy of the folder as a FAT disk (cic/fat.py) on the board's USB; the
car's own programs do the rest: vdev-medialaunch mounts it (/mnt/umass...), proc_scriptlauncher stores its copie_scr.sh in /mnt/HBpersistence and runs
it.  The car's starter runs these two together with inetd; here they start with the first stick after a boot.
The recovery system (cic/recovery.py) starts them itself."""
import os
import time

from .. import console, fat

DEAF = 12                          # BMW's launcher ignores a stick in the first 10 s after its own start
PROGRAMS = ('export PATH=/bin:/sbin:/usr/bin:/usr/sbin:/proc/boot LD_LIBRARY_PATH=/proc/boot:/lib:/usr/lib:/lib/dll; /usr/bin/vdev-medialaunch & '
            '/usr/bin/waitfor /dev/medialauncher 10; /usr/bin/proc_scriptlauncher &')


class Stick:
    def __init__(self, guest, out: str, unit):
        self.guest, self.out, self.unit, self.n, self.inside = guest, out, unit, 0, None

    def _qmp(self, *cmds: tuple[str, dict]):
        for (c, _), r in zip(cmds, self.guest.qmp([{'execute': c, 'arguments': a} for c, a in cmds])):
            if 'error' in r:
                raise RuntimeError('%s: %s' % (c, r['error'].get('desc')))

    def _in(self, node: str):
        self._qmp(('device_add', {'driver': 'usb-storage', 'drive': node, 'id': 'usb-%s-%d' % (node, self.n), 'bus': 'usb-bus.1'}))

    def _out(self, node: str):
        self._qmp(('device_del', {'id': 'usb-%s-%d' % (node, self.n)}))
        time.sleep(3)

    def insert(self, folder: str):
        """a new stick with a copy of the folder into the empty socket"""
        self.n += 1
        node = 'stick%d' % self.n if self.n > 1 else 'stick'
        image = os.path.join(self.out, node + '.img')
        fat.make(folder, image)
        self._qmp(('blockdev-add', {'driver': 'raw', 'node-name': node, 'file': {'driver': 'file', 'filename': image}}))
        self._in(node)
        self.inside = node, image
        console.say('USB stick %s plugged in' % folder)

    def again(self):
        """the stick that is in: out of the socket and in again, as by hand"""
        node, _ = self.inside
        self._out(node)
        self.n += 1
        self._in(node)
        console.say('USB stick out and in again')

    def plug(self, folder: str, wait_line, sh) -> str:
        """the stick into the socket (the one before out of it), once the unit's late part of the start is through"""
        if not self.unit:
            raise RuntimeError('the recovery system takes its stick at the start: cic run --recovery DUMP --stick DIR')
        if not os.path.isdir(folder):
            raise RuntimeError('%s: no such folder' % folder)
        if self.inside:
            self.pull()
        if not wait_line('UNIT-INETD-UP', 180, self.guest.boot_mark):
            raise RuntimeError('the unit has not finished its start')
        if 'medialauncher' not in sh('/mnt/EFS_RO/bin/ls /dev/medialauncher 2>/dev/null'):
            sh('(%s)' % PROGRAMS)
            time.sleep(DEAF)
        self.unit.stick = True                     # the guard: the launcher writes the stick's script to the flash
        self.insert(folder)
        return 'ok'

    def pull(self) -> str:
        """out of the socket -> the folder with the stick's files as the unit left them"""
        if not self.inside:
            raise RuntimeError('no stick is in')
        (node, image), self.inside = self.inside, None
        self._out(node)
        self._qmp(('blockdev-del', {'node-name': node}))
        return self._files(image)

    def _files(self, image: str) -> str:
        fat.extract(image, image[:-4])
        os.remove(image)
        console.say('the stick as the unit left it: %s' % image[:-4])
        return image[:-4]

    def close(self):
        """after the end of the machine"""
        if self.inside:
            (_, image), self.inside = self.inside, None
            self._files(image)
