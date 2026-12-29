"""Tests that stay scripts of their own: the installer rehearsal (car/installer/rehearse.py) and the negative guard test
(emulator/cic/tests/negtest.py).  Both start and drive the emulator through `cic run` and the control socket."""
import os
import re
import subprocess
import sys

import paths

from .. import console
from .harness import Test


def _run(t: Test, cmd: list[str], env: dict, pattern: str) -> int:
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, **env))
    last = None
    for line in p.stdout:
        console.say(line.rstrip('\n'))
        m = re.search(pattern, line)
        if m:
            last = m
    rc = p.wait()
    if last:
        ok, n = int(last.group(1)), int(last.group(2))
        t.result.update(passed=ok, total=n, ok=rc == 0)
        console.say('%d/%d' % (ok, n))
    return rc


def run_installer(t: Test) -> int:
    """a fresh unit, the installer over FTP and telnet, reboot, ssh from your computer, a new session of the same unit, uninstall, guard report"""
    return _run(t, [sys.executable, os.path.join(paths.CAR_INSTALLER, 'rehearse.py'), 'full', '--out', t.out], {}, r'full: (\d+)/(\d+)')


def run_guard(t: Test) -> int:
    """every CLAUDE.md H1-H8 action through the guarded tool and raw in a throwaway unit's shell; the tripwires must call it"""
    return _run(t, [sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), 'negtest.py'), '--out', t.out], {}, r'negtest \S+: (\d+)/(\d+)')
