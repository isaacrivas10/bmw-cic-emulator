"""Developer tuning for `cic`: emulator/cic.toml with built-in defaults, overridable per run as CIC_<SECTION>_<KEY>."""
import os
import tomllib
from types import SimpleNamespace

import paths

DEFAULTS: dict[str, dict] = {
    'boot': {'netdelay': 45, 'menu_wait': 240},
    'watchdog': {'tick_ms': 30000, 'grace_ms': 60000},
    'keys': {'guest_speed': 0.4, 'tap_gap': 0.3, 'rotate_gap': 0.4},
    'qemu': {'max_machines': 4},
    'aa': {'phone_port': 5277},
    'combox': {'start': True},
    'sound': {'output': 'auto', 'input': 'auto'},
    'shadow': {'port': 15302, 'knob': 'most', 'speed': 1.0, 'seconds': 900, 'trace': 'car', 'autostart': True,
               'engine': '169.254.199.99:10200'},          # the car's diagnosis service, for the apps
}
FILE = os.path.join(paths.EMULATOR, 'cic.toml')


def _coerce(default, text: str):
    if isinstance(default, bool):
        return text.strip().lower() in ('1', 'true', 'yes', 'on')
    return type(default)(text)


def load() -> SimpleNamespace:
    """the effective settings: defaults, then cic.toml, then CIC_<SECTION>_<KEY> from the environment"""
    data: dict = {}
    try:
        with open(FILE, 'rb') as f:
            data = tomllib.load(f)
    except FileNotFoundError:
        pass
    out = {}
    for sec, keys in DEFAULTS.items():
        out[sec] = {}
        for key, default in keys.items():
            val = data.get(sec, {}).get(key, default)
            env = os.environ.get('CIC_%s_%s' % (sec.upper(), key.upper()))
            out[sec][key] = _coerce(default, env) if env is not None else val
    return SimpleNamespace(**{sec: SimpleNamespace(**keys) for sec, keys in out.items()})


cfg = load()
