"""What the commands show (Rich).  Two rules, because most of the text comes from a unit, a path or a log:
  - text is never read as Rich markup ("[snapshot] x" stays as it is);
  - not a terminal (a pipe, a log, a test): no colour, no animation, no wrapping, one line per fact."""
import contextlib
import re
import time

from rich.box import SIMPLE_HEAD
from rich.console import Console
from rich.progress import BarColumn, Progress, TaskProgressColumn, TextColumn, TimeElapsedColumn
from rich.table import Table
from rich.text import Text

_OPT = dict(markup=False, emoji=False, highlight=False)
out, err = Console(**_OPT), Console(stderr=True, **_OPT)
waited = 0.0                               # seconds spent waiting for the user's answers (car.py takes them off its times)
record: list[str] | None = None            # a list while a command keeps a report: every line shown, as plain text


def _show(console: Console, text: str, style: str | None):
    if record is not None:
        record.append(text + '\n')
    if console.is_terminal:
        console.print(Text(text, style=style or ''), soft_wrap=True)
    else:
        console.out(text, highlight=False)


def say(text: str = ''):
    _show(out, text, None)


def head(text: str):
    """a new part of the output"""
    _show(out, '', None)
    _show(out, text, 'bold')


def good(text: str):
    _show(out, text, 'green')


def warn(text: str):
    _show(out, text, 'yellow')


def bad(text: str):
    """a failed result (part of the output; a command that cannot go on: error)"""
    _show(out, text, 'bold red')


def error(text: str):
    _show(err, text, 'bold red')


def table(title: str, columns: list[str], rows: list[list], styles: dict[str, str] | None = None):
    """rows under a title; STYLES: colour of a row by its first cell.  Not a terminal: one line per row"""
    head(title)
    rows = [[str(c) for c in r] for r in rows]
    width = [max((len(r[i]) for r in rows), default=0) for i in range(len(columns) - 1)]
    lines = ['  ' + '  '.join([c.ljust(w) for c, w in zip(r, width)] + [r[-1]]) for r in rows]
    if not out.is_terminal:
        for l in lines:
            say(l)
        return
    if record is not None:
        record.extend(l + '\n' for l in lines)
    t = Table(box=SIMPLE_HEAD, pad_edge=False)
    for c in columns:
        t.add_column(Text(c), overflow='fold')
    for r in rows:
        t.add_row(*(Text(c) for c in r), style=(styles or {}).get(r[0], ''))
    out.print(t)


def ask(question: str) -> str:
    """a line typed by the user; EOFError when there is no input"""
    global waited
    t = time.monotonic()
    try:
        a = out.input(Text(question)).strip()
    finally:
        waited += time.monotonic() - t
    if record is not None:
        record.append('%s%s\n' % (question, a))
    return a


@contextlib.contextmanager
def progress(what: str, total: int):
    """yields step(n, name=None): N of TOTAL more done, now at NAME.  Only a terminal shows it"""
    if not out.is_terminal:
        yield lambda n, name=None: None
        return
    with Progress(TextColumn('{task.description}', markup=False), BarColumn(), TaskProgressColumn(), TimeElapsedColumn(), console=out, transient=True) as p:
        task = p.add_task(what, total=total)
        yield lambda n, name=None: p.update(task, advance=n, description='%s  %s' % (what, name[-50:]) if name else None)


def plain(text: str) -> str:
    """text of a unit without what would move the cursor or change the colours"""
    return re.sub(r'\x1b\[[0-9;?]*[A-Za-z]|[\x00-\x08\x0b-\x1f\x7f]', '', text)
