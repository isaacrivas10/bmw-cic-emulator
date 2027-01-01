"""Screenshot helpers: reading frames, comparing them, finding the menu selection, and waiting for the picture to settle.
`shot` arguments are callables name -> path of a .ppm (the control client's `shot`, or the guest's own screendump)."""
import re
import shutil
import time
from typing import Callable

Shot = Callable[[str], 'str | None']


def read_ppm(path: str) -> tuple[int, int, bytes]:
    with open(path, 'rb') as f:
        d = f.read()
    m = re.match(rb'P6\s+(\d+)\s+(\d+)\s+(\d+)\s', d)
    return int(m.group(1)), int(m.group(2)), d[m.end():]


def pdiff(p1: str, p2: str) -> int:
    """number of differing pixels (-1 when the sizes differ)"""
    w, h, a = read_ppm(p1)
    w2, h2, b = read_ppm(p2)
    if (w, h) != (w2, h2):
        return -1
    n = 0
    for y in range(h):
        ra, rb = a[y * w * 3:(y + 1) * w * 3], b[y * w * 3:(y + 1) * w * 3]
        if ra == rb:
            continue
        for x in range(w):
            if ra[3 * x:3 * x + 3] != rb[3 * x:3 * x + 3]:
                n += 1
    return n


def rdiff(p1: str, p2: str, box=None, tol: int = 40) -> int:
    """pixels inside box (x0, y0, x1, y1; None = whole frame) whose largest channel difference exceeds tol
    (decoded H.264 frames of an unchanged screen differ by a few levels everywhere)"""
    w, h, a = read_ppm(p1)
    w2, h2, b = read_ppm(p2)
    if (w, h) != (w2, h2):
        return -1
    x0, y0, x1, y1 = box or (0, 0, w, h)
    n = 0
    for y in range(y0, min(y1, h)):
        ra, rb = a[(y * w + x0) * 3:(y * w + min(x1, w)) * 3], b[(y * w + x0) * 3:(y * w + min(x1, w)) * 3]
        if ra == rb:
            continue
        for i in range(0, len(ra), 3):
            if max(abs(ra[i] - rb[i]), abs(ra[i + 1] - rb[i + 1]), abs(ra[i + 2] - rb[i + 2])) > tol:
                n += 1
    return n


def pdiff_hdr(p1: str, p2: str) -> int:
    """pdiff without the status box and what is right of it (x >= 750, y < 56): the clock runs there, and the HMI re-lays the right panel's
    title out after a submenu visit ('Entertainment details' becomes 'Entertainment d...' with the US coding)"""
    w, h, a = read_ppm(p1)
    w2, h2, b = read_ppm(p2)
    if (w, h) != (w2, h2):
        return -1
    n = 0
    for y in range(h):
        x1 = 750 if y < 56 else w
        for x in range(x1):
            i = (y * w + x) * 3
            if a[i:i + 3] != b[i:i + 3]:
                n += 1
    return n


def nonblack(path: str) -> int:
    w, h, a = read_ppm(path)
    z = bytes(3)
    return sum(1 for i in range(0, len(a), 3) if a[i:i + 3] != z)


def _orange(a: bytes, i: int) -> bool:
    return a[i] > 200 and 30 < a[i + 1] < 110 and a[i + 2] < 60


def sel_row(path: str):
    """main-menu row with the orange selection frame (rows 50 px apart, row 0 at y=69), None if there is none"""
    w, h, a = read_ppm(path)
    for y in range(h):
        n = sum(1 for x in range(200, min(w, 1230)) if _orange(a, (y * w + x) * 3))
        if n > 300:
            return (y - 69) // 50 if (y - 69) % 50 < 4 else None
    return None


def opt_row(path: str):
    """Options panel row with the orange selection frame (rows 58 px apart, row 0 at y=71), None if there is none"""
    w, h, a = read_ppm(path)
    for y in range(h):
        n = sum(1 for x in range(470, min(w, 1230)) if _orange(a, (y * w + x) * 3))
        if n > 300:
            return (y - 71) // 58 if (y - 71) % 58 < 4 else None
    return None


def frame(path: str):
    """(left edge, row) of the orange selection frame of a list or an app page (rows 58 px apart, row 0 at y=71), whichever panel it is in;
    None if there is none, or while it moves between two rows"""
    w, h, a = read_ppm(path)
    for y in range(h):
        xs = [x for x in range(w) if _orange(a, (y * w + x) * 3)]
        if len(xs) > 300:
            return (xs[0], (y - 71) // 58) if 0 <= (y - 71) % 58 < 4 else None
    return None


def garbage(path: str) -> int:
    """pixels in colours the HMI never draws: saturated yellow (a blit-path or byte-order fault) and saturated blue (VRAM exhaustion)"""
    w, h, a = read_ppm(path)
    n = 0
    for i in range(0, len(a), 3):
        r, g, b = a[i], a[i + 1], a[i + 2]
        if (r > 200 and g > 200 and b < 60) or (b > 200 and r < 60 and g < 60):
            n += 1
    return n


def settle(shot: Shot, name: str, ref: str | None, quiet: float = 4, cap: float = 90) -> str | None:
    """poll screendumps until the frame has changed from ref and then stayed unchanged for `quiet` s (or cap); returns the final ppm"""
    t0 = time.time()
    prev = open(ref, 'rb').read() if ref else b''
    last = t0
    while time.time() - t0 < cap:
        time.sleep(0.5)
        p = shot(name + '_t')
        if not p:
            continue
        b = open(p, 'rb').read()
        if b != prev:
            last = time.time()
            prev = b
        elif last > t0 and time.time() - last >= quiet:
            break
    time.sleep(1)
    return shot(name)


def settle_big(shot: Shot, name: str, ref: str, minpx: int, cap: float = 150, quiet: float = 4) -> str | None:
    """like settle() but only accepts a frame that differs from ref by more than minpx pixels (a submenu appears after a 'please wait' stage)"""
    t0 = time.time()
    last = None
    lastt = t0
    while time.time() - t0 < cap:
        time.sleep(1)
        p = shot(name + '_t')
        if not p or pdiff(ref, p) <= minpx:
            continue
        b = open(p, 'rb').read()
        if b != last:
            last = b
            lastt = time.time()
        elif time.time() - lastt >= quiet:
            break
    time.sleep(1)
    return shot(name)


def copy_frame(src: str, dst_suffix_from: str, dst_suffix_to: str) -> str:
    """copy a screenshot to a sibling name (the file name with one part replaced)"""
    dst = src.replace(dst_suffix_from, dst_suffix_to)
    shutil.copy(src, dst)
    return dst


def find_bar_end(path: str, x_min: int = 700, x_max: int = 1180, y_min: int = 100, y_max: int = 175, bright: int = 330):
    """right end (x) of the filled part of a horizontal slider, found by scanning: the longest run of bright pixels in the content area
    right of the page's labels (the slider's '-' and '+' marks are far shorter); only grey pixels count, so the orange selection frame
    does not.  None if there is no run of at least 30 px."""
    w, h, a = read_ppm(path)
    best = None

    def lit(x, y):
        r, g, b = a[(y * w + x) * 3:(y * w + x) * 3 + 3]
        return r + g + b > bright and abs(r - g) < 30 and abs(g - b) < 30
    for y in range(y_min, min(y_max, h)):
        x = x_min
        while x < min(x_max, w):
            if lit(x, y):
                x0 = x
                while x < min(x_max, w) and lit(x, y):
                    x += 1
                if x - x0 >= 30 and (best is None or x - x0 > best[0]):
                    best = (x - x0, x - 1)
            x += 1
    return best[1] if best else None
