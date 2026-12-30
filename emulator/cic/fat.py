"""A folder as the FAT32 image of a USB stick, and the files of such an image back into a folder.  (QEMU's own folder disk, vvfat, loses data
when the guest appends to a file.)"""
import os
import struct
import time

SECTOR, START, RESERVED = 512, 2048, 32        # START: first sector of the one partition
END = 0x0fffffff
FORBIDDEN = set('"*+,./:;<=>?[\\]| ')


def _stamp(t: float) -> tuple[int, int]:
    d = time.localtime(t)
    return max(d.tm_year - 1980, 0) << 9 | d.tm_mon << 5 | d.tm_mday, d.tm_hour << 11 | d.tm_min << 5 | d.tm_sec // 2


def _short(name: str, used: set) -> bytes:
    """a unique 8.3 name for NAME"""
    base, _, ext = name.rpartition('.') if '.' in name[1:] else (name, '', '')
    clean = lambda s, n: ''.join(c for c in s.upper() if c.isascii() and c not in FORBIDDEN)[:n]
    for i in range(1, 100000):
        tail = '~%d' % i
        s = (clean(base, 8 - len(tail)) + tail).ljust(8).encode() + clean(ext, 3).ljust(3).encode()
        if s not in used:
            used.add(s)
            return s


def _entries(name: str, short: bytes, attr: int, cluster: int, size: int, mtime: float) -> bytes:
    """the directory entry of a file or folder, its long name first"""
    check = 0
    for c in short:
        check = ((check & 1) << 7) + (check >> 1) + c & 0xff
    u = name.encode('utf-16-le')
    if len(u) % 26:
        u = (u + b'\0\0').ljust((len(u) + 27) // 26 * 26, b'\xff')
    parts = [u[i:i + 26] for i in range(0, len(u), 26)]
    out = b''
    for n in range(len(parts), 0, -1):
        p = parts[n - 1]
        out += bytes([n | (0x40 if n == len(parts) else 0)]) + p[:10] + bytes([0x0f, 0, check]) + p[10:22] + b'\0\0' + p[22:]
    return out + _entry(short, attr, cluster, size, mtime)


def _entry(short: bytes, attr: int, cluster: int, size: int, mtime: float) -> bytes:
    day, clock = _stamp(mtime)
    return struct.pack('<11sBBBHHHHHHHI', short, attr, 0, 0, clock, day, day, cluster >> 16, clock, day, cluster & 0xffff, size)


def make(folder: str, image: str):
    content = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(folder) for f in fs)
    total = max(64 << 20, content * 2 + (32 << 20)) // SECTOR          # as much free space as content
    per = 1                                                           # sectors per cluster; FAT32 needs at least 65525 clusters
    while per < 64 and total // (per * 2) > 70000:
        per *= 2
    fat_sectors = (total // per + 2) * 4 // SECTOR + 1
    clusters = (total - RESERVED - 2 * fat_sectors) // per
    data, size = (START + RESERVED + 2 * fat_sectors) * SECTOR, per * SECTOR
    fat = [0x0ffffff8, END]

    with open(image, 'wb') as f:
        f.truncate((START + total) * SECTOR)

        def store(b: bytes) -> int:
            """b into the next free clusters; returns the first"""
            first, n = len(fat), -(-len(b) // size)
            if first + n > clusters + 2:
                raise SystemExit('%s does not fit on the stick image' % folder)
            fat.extend([*range(first + 1, first + n), END])
            f.seek(data + (first - 2) * size)
            f.write(b)
            return first

        def tree(path: str, parent: int, root: bool = False) -> int:
            """writes a folder and what is in it; its own clusters come first, so that its children can point to it"""
            items = sorted(os.scandir(path), key=lambda e: e.name)
            room = (3 + sum(2 + len(e.name.encode('utf-16-le')) // 26 + 1 for e in items)) * 32
            me = store(b'\0' * room)
            used: set = set()
            out = _entry(b'STICK      ', 8, 0, 0, time.time()) if root else (
                _entry(b'.          ', 0x10, me, 0, time.time()) + _entry(b'..         ', 0x10, 0 if parent == 2 else parent, 0, time.time()))
            for e in items:
                st = e.stat()
                if e.is_dir():
                    c, n, attr = tree(e.path, me), 0, 0x10
                else:
                    with open(e.path, 'rb') as g:
                        b = g.read()
                    c, n, attr = store(b) if b else 0, len(b), 0x20
                out += _entries(e.name, _short(e.name, used), attr, c, n, st.st_mtime)
            f.seek(data + (me - 2) * size)
            f.write(out)
            return me
        root = tree(folder, 0, True)
        boot = bytearray(SECTOR)
        struct.pack_into('<3s8sHBHBHHBHHHII', boot, 0, b'\xeb\x58\x90', b'MSWIN4.1', SECTOR, per, RESERVED, 2, 0, 0, 0xf8, 0, 63, 255, START, total)
        struct.pack_into('<IHHIHH12xBBBI11s8s', boot, 36, fat_sectors, 0, 0, root, 1, 6, 0x80, 0, 0x29, 0x20261230, b'STICK      ', b'FAT32   ')
        boot[510:] = b'\x55\xaa'
        info = bytearray(SECTOR)
        struct.pack_into('<I', info, 0, 0x41615252)
        struct.pack_into('<III', info, 484, 0x61417272, clusters + 2 - len(fat), len(fat))
        info[510:] = b'\x55\xaa'
        for at in (0, 6):
            f.seek((START + at) * SECTOR)
            f.write(boot + info)
        table = struct.pack('<%dI' % len(fat), *fat)
        for k in (0, 1):
            f.seek((START + RESERVED + k * fat_sectors) * SECTOR)
            f.write(table)
        mbr = bytearray(SECTOR)
        struct.pack_into('<B3sB3sII', mbr, 446, 0, b'\xfe\xff\xff', 0x0c, b'\xfe\xff\xff', START, total)
        mbr[510:] = b'\x55\xaa'
        f.seek(0)
        f.write(mbr)


def extract(image: str, folder: str):
    """every file of the image into FOLDER (written over what is there)"""
    with open(image, 'rb') as f:
        def at(sector, n):
            f.seek((START + sector) * SECTOR)
            return f.read(n)
        boot = at(0, SECTOR)
        size, fat_sectors, root = boot[13] * SECTOR, struct.unpack_from('<I', boot, 36)[0], struct.unpack_from('<I', boot, 44)[0]
        fat = struct.unpack('<%dI' % (fat_sectors * SECTOR // 4), at(RESERVED, fat_sectors * SECTOR))

        def chain(c: int) -> bytes:
            out, seen = [], 0
            while 2 <= c < 0x0ffffff8 and seen < len(fat):
                out.append(at(RESERVED + 2 * fat_sectors + (c - 2) * size // SECTOR, size))
                c, seen = fat[c] & END, seen + 1
            return b''.join(out)

        entered = set()

        def tree(c: int, path: str):
            entered.add(c)
            os.makedirs(path, exist_ok=True)
            d, long = chain(c), b''
            for i in range(0, len(d), 32):
                e = d[i:i + 32]
                if e[0] == 0:
                    break
                if e[0] != 0xe5 and e[11] == 0x0f:
                    long = e[1:11] + e[14:26] + e[28:32] + long
                    continue
                name, long = long.decode('utf-16-le', 'replace').split('\0')[0].rstrip('\uffff'), b''
                if e[0] in (0xe5, 0x2e) or e[11] & 8:
                    continue
                if not name:
                    name = e[:8].decode('cp850').rstrip() + ('.' + e[8:11].decode('cp850').rstrip()).rstrip('.')
                    name = name.lower()
                name = os.path.basename(name)
                if name in ('', '.', '..'):         # a name from the image never leaves FOLDER
                    continue
                p = os.path.join(path, name)
                first, n = struct.unpack_from('<H', e, 20)[0] << 16 | struct.unpack_from('<H', e, 26)[0], struct.unpack_from('<I', e, 28)[0]
                if e[11] & 0x10:
                    if first not in entered:        # a damaged image: a folder that leads back to itself
                        tree(first, p)
                else:
                    with open(p, 'wb') as o:
                        o.write(chain(first)[:n])
        tree(root, folder)
