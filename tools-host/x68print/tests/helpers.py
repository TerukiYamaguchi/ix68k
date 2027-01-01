import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from cz8pc4 import Printer   # noqa: E402

KANJI_ON, KANJI_OFF = b"\x1bK", b"\x1bH"


def run(*chunks, paper="a4"):
    """(ページの一覧, 警告, Printer) を返す。ページは (Item, 色) の一覧。"""
    warnings = []
    printer = Printer(paper, warn=warnings.append)
    for chunk in chunks:
        printer.feed(chunk)
    printer.abort_partial()
    return printer.take_pages(), warnings, printer


def items(*chunks):
    pages = run(*chunks)[0]
    return [item for page in pages for item, _ in page]


def positions(data):
    return [(i.char, i.x, i.y) for i in items(data)]
