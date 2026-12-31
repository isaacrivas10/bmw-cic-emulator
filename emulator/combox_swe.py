#!/usr/bin/env python3
"""BMW flash containers of the Combox (PSdZ data: NAME.bin.VERSION + NAME.xml.VERSION) -> the flash's bytes, and the files in them.

  python3 emulator/combox_swe.py XML BIN OUTDIR     every flash segment: OUTDIR/<address>.bin, or, when it holds a QNX flash file system, its files

The containers' files hold no names: 00000b86 is the loader, 00000b87 to 00000b8d the other seven parts (docs/research/COMBOX-EMULATION.md)."""
import os
import re
import struct
import sys


def nrv2b(src: bytes, size: int) -> bytes:
    """the UCL library's NRV2B with its control bits in single bytes; SIZE: of the result"""
    out, pos, last, word, left = bytearray(), 0, 1, 0, 0

    def bit() -> int:
        nonlocal pos, word, left
        if not left:
            word, left, pos = src[pos], 8, pos + 1
        left -= 1
        return word >> left & 1
    while True:
        while bit():
            out.append(src[pos])
            pos += 1
        off = 2 + bit()
        while not bit():
            off = off * 2 + bit()
        if off == 2:
            off = last
        else:
            off = (off - 3) * 256 + src[pos]
            pos += 1
            if off == 0xffffffff:
                break
            last = off = off + 1
        n = bit() * 2
        n += bit()
        if not n:
            n = 2 + bit()
            while not bit():
                n = n * 2 + bit()
            n += 2
        n += 1 + (off > 0xd00)
        at = len(out) - off
        if at < 0 or len(out) + n > size:
            raise SystemExit('not an NRV2B stream')
        out += out[at:at + n] if off >= n else (bytes(out[at:]) * (n // off + 1))[:n]
    if len(out) != size or pos != len(src):
        raise SystemExit('NRV2B: %d of %d bytes, %d of %d read' % (len(out), size, pos, len(src)))
    return bytes(out)


def segments(xml: str) -> list[dict]:
    out = []
    for s in re.findall(r'<FLASH-SEGMENT .*?</FLASH-SEGMENT>', xml, re.S):
        def val(tag):
            return int(re.search('<%s>([0-9A-Fa-f]+)<' % tag, s)[1], 16)
        out.append({'from': val('SOURCE-START-ADDRESS'), 'to': val('SOURCE-END-ADDRESS'), 'at': val('TARGET-START-ADDRESS'), 'end': val('TARGET-END-ADDRESS'),
                    'method': (re.search('<COMPRESSION-METHOD>(.*?)<', s) or [0, ''])[1]})
    return out


def unpack(xml: str, data: bytes) -> list[tuple[int, bytes]]:
    """[(flash address, bytes)]"""
    out = []
    for s in segments(xml):
        src, size = data[s['from']:s['to'] + 1], s['end'] - s['at'] + 1
        if s['method'] == 'NRV':
            src = nrv2b(src, size)
        if len(src) != size:                                     # "UNKNOWN": as it is
            raise SystemExit('segment %08x: method %r is not known' % (s['at'], s['method']))
        out.append((s['at'], src))
    return out


def inflate(b: bytes) -> bytes:
    """a file stored compressed (QNX's inflator: magic, size32, block size16, type 1 = NRV2B, then blocks behind each other)"""
    if b[:8] != b'iwlyfmbp':
        return b
    size, block, kind = struct.unpack_from('<IHB', b, 8)
    if kind != 1:
        raise SystemExit('compressed file of type %d' % kind)
    out, at = bytearray(), 16
    while True:
        _, step, _, n = struct.unpack_from('<4H', b, at)         # previous, next, size of the previous, size of this one
        if not step:
            break
        data = b[at + 8:at + step]
        out += data[:n] if n == step - 8 else nrv2b(data, n)
        at += step
    if len(out) != size:
        raise SystemExit('compressed file: %d of %d bytes' % (len(out), size))
    return bytes(out)


def is_f3s(b: bytes) -> bool:
    return b'QSSL_F3S' in b[40:60]


def files(b: bytes) -> dict:
    """{path: bytes} of a QNX flash file system, version 3 (the SDK's fs/f3s_spec.h): each unit's extent headers grow down from its end"""
    unit = 1 << struct.unpack_from('<H', b, 4)[0]
    logical, out = {}, {}

    def head(base, index):
        at = base + unit - 32 * (index + 1)
        status = struct.unpack_from('<H', b, at)[0]
        hi, lo, size, nl, ni = struct.unpack_from('<xBHHHH', b, at + 18)
        off = base + ((hi << 16 | lo) << 2)
        return status, b[off:off + size], (nl, ni)

    for base in range(0, len(b) - unit + 1, unit):
        t = head(base, 1)[1] if b[base:base + 3] == b'\x10\0L' else b''
        if len(t) >= 4:                                          # not a spare unit
            logical[struct.unpack_from('<H', t, 2)[0]] = base

    def chain(ptr):
        """the extents from PTR on"""
        while ptr[0] in logical:
            status, text, ptr = head(logical[ptr[0]], ptr[1])
            if status & 0x70 == 0x30:                            # allocated, not deleted
                yield status, text
            if status & 2:                                       # the last one
                return

    def walk(first, path):
        for _, t in chain(first):
            n, first_ = t[3], struct.unpack_from('<HH', t, 4)
            name = t[8:8 + n].split(b'\0')[0].decode('latin1')
            mode = struct.unpack_from('<H', t, 8 + (n + 3 & ~3) + 2)[0]
            sub = path + '/' + name.strip('/') if path else name.strip('/')
            if mode & 0o170000 == 0o040000:
                walk(first_, sub)
            elif mode & 0o170000 == 0o100000:
                out[sub] = inflate(b''.join(x for _, x in chain(first_)))
    walk((1, 3), '')
    return out


if __name__ == '__main__':
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    for at, b in unpack(open(sys.argv[1], encoding='utf-8').read(), open(sys.argv[2], 'rb').read()):
        for name, data in (files(b) if is_f3s(b) else {'%08x.bin' % at: b}).items():
            p = os.path.join(sys.argv[3], name)
            if '..' in name.split('/'):
                sys.exit('a file outside: ' + name)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, 'wb') as f:
                f.write(data)
