"""catalog.py CATALOG OUT.tar.gz -- the fault tables as the app needs them: without the German texts, the same bytes every time"""
import gzip
import io
import os
import sys
import tarfile

src, out = sys.argv[1:]
with open(out, 'wb') as z, gzip.GzipFile('', 'wb', 9, z, 0) as g, tarfile.open(fileobj=g, mode='w', format=tarfile.USTAR_FORMAT) as t:
    dirs = set()
    for r, d, fs in os.walk(src):
        d[:] = sorted(x for x in d if x != 'dtc_de')
        rel = os.path.normpath(os.path.join('catalog', os.path.relpath(r, src)))
        if rel not in dirs:
            i = tarfile.TarInfo(rel)
            i.mtime = 1700000000      # fixed (same bytes at every build), and not 1970: the unit's tar warns about each such file
            i.type, i.mode = tarfile.DIRTYPE, 0o755
            t.addfile(i)
            dirs.add(rel)
        for f in sorted(fs):
            if f.endswith(('.txt', '.tsv')):
                with open(os.path.join(r, f), 'rb') as h:
                    b = h.read()
                i = tarfile.TarInfo(rel + '/' + f)
                i.mtime = 1700000000      # fixed (same bytes at every build), and not 1970: the unit's tar warns about each such file
                i.size, i.mode = len(b), 0o644
                t.addfile(i, io.BytesIO(b))
