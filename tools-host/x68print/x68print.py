#!/usr/bin/env python3
"""x68print (X68000 用仮想プリンタ): CZ-8PC4 の生バイト列を PDF にする。"""

import argparse
import os
import select
import signal
import socket
import sys
import time
from pathlib import Path

from cz8pc4 import Printer
from page import PAGE_HEIGHTS

DEFAULT_PORT = 9100
DEFAULT_LISTEN = "127.0.0.1"
DEFAULT_IDLE = 5.0
RECEIVE_SIZE = 4096
POLL_SECONDS = 0.2   # Windows でも Ctrl+C が届くように待ちを区切る

MAC_FONTS = "/System/Library/Fonts"
NOTO_DIRS = ("/usr/share/fonts/opentype/noto", "/usr/share/fonts/noto-cjk",
             "/usr/share/fonts/google-noto-cjk")


def font_candidates(platform=sys.platform, environ=os.environ):
    """(明朝の候補, ゴシックの候補)。各候補は (パス, TTC 内の番号)。"""
    if platform == "darwin":
        return ([(f"{MAC_FONTS}/ヒラギノ明朝 ProN.ttc", 0)],
                [(f"{MAC_FONTS}/ヒラギノ角ゴシック W3.ttc", 0)])
    if platform == "win32":
        directory = Path(environ.get("WINDIR", r"C:\Windows")) / "Fonts"
        return ([(directory / "msmincho.ttc", 0)], [(directory / "msgothic.ttc", 0)])
    return tuple([(f"{d}/{name}-Regular.ttc", 0) for d in NOTO_DIRS]
                 for name in ("NotoSerifCJK", "NotoSansCJK"))


def parse_font(spec):
    """PATH[:N]"""
    path, separator, number = spec.rpartition(":")
    if separator and number.isdigit():
        return path, int(number)
    return spec, 0


def select_fonts(mincho, gothic, candidates=None):
    """指定がなければ OS ごとの候補から選ぶ。片方だけなら両方に使う。"""
    candidates = candidates or font_candidates()
    found = []
    for spec, options, name in zip((mincho, gothic), candidates, ("--mincho", "--gothic")):
        if spec:
            font = parse_font(spec)
            if not Path(font[0]).is_file():
                raise FileNotFoundError(f"{name} のフォントがありません: {font[0]}")
        else:
            font = next((f for f in options if Path(f[0]).is_file()), None)
        found.append(font)
    if not any(found):
        raise FileNotFoundError(
            "日本語フォントが見つかりません。--mincho PATH[:N] と --gothic PATH[:N] で指定してください")
    if not all(found):
        print("x68print: 片方のフォントがないため、両方に同じフォントを使います", file=sys.stderr)
        found = [f or next(filter(None, found)) for f in found]
    return tuple(found)


def unused_path(directory, stem):
    path = directory / f"{stem}.pdf"
    number = 2
    while path.exists():
        path = directory / f"{stem}-{number}.pdf"
        number += 1
    return path


class Server:
    """接続を 1 個ずつ受け、無通信・切断・終了でジョブを区切る。"""

    def __init__(self, printer, write_job, idle, listener, clock=time.monotonic):
        self.printer = printer
        self.write_job = write_job
        self.idle = idle
        self.listener = listener
        self.clock = clock
        self.connection = None
        self.deadline = None

    def step(self, timeout=POLL_SECONDS):
        if self.deadline is not None:
            timeout = max(0, min(timeout, self.deadline - self.clock()))
        source = self.connection or self.listener
        ready = select.select([source], [], [], timeout)[0]
        # 期限が過ぎていたら、届いたデータを読む前に前のジョブを確定する
        self._finish_expired()
        if ready and source is self.listener:
            self.connection = self.listener.accept()[0]
        elif ready:
            self._receive()
        self._finish_expired()

    def _finish_expired(self):
        if self.deadline is not None and self.clock() >= self.deadline:
            self.finish_job()

    def _receive(self):
        try:
            data = self.connection.recv(RECEIVE_SIZE)
        except ConnectionError:
            data = b""
        if data:
            self.printer.feed(data)
            self.deadline = self.clock() + self.idle
        else:
            self.disconnect()

    def finish_job(self):
        self.deadline = None
        pages = self.printer.take_pages()
        if pages:
            self.write_job(pages)

    def disconnect(self):
        """途中のコマンドを捨て、ジョブを書き出す。"""
        if self.connection:
            self.connection.close()
            self.connection = None
        self.printer.abort_partial()
        self.finish_job()


def _make_renderer(args):
    try:
        import pdf_out
    except ImportError as error:
        raise SystemExit(f"x68print: fpdf2 が必要です: pip install fpdf2 ({error})")
    try:
        fonts = select_fonts(args.mincho, args.gothic)
    except FileNotFoundError as error:
        raise SystemExit(f"x68print: {error}")
    return lambda pages: pdf_out.render(pages, args.paper, fonts)


def convert(args):
    render = _make_renderer(args)
    printer = Printer(args.paper)
    try:
        data = Path(args.input).read_bytes()
    except OSError as error:
        raise SystemExit(f"x68print: {error}")
    printer.feed(data)
    printer.abort_partial()
    pages = printer.take_pages()
    if not pages:
        print("x68print: 印字がないため PDF を作りません", file=sys.stderr)
        return
    try:
        Path(args.output).write_bytes(render(pages))
    except OSError as error:
        raise SystemExit(f"x68print: {error}")
    print(args.output)


def _run_until_interrupt(server):
    """Ctrl+C は終了の要求として覚え、処理中のジョブを保存してから終える。

    2 回目の Ctrl+C は元の扱いに戻るので、待たずに終了できる。
    """
    requested = []

    def request(signum, frame):
        requested.append(signum)
        signal.signal(signal.SIGINT, previous)

    previous = signal.signal(signal.SIGINT, request)
    try:
        while not requested:
            server.step()
        server.disconnect()
    finally:
        signal.signal(signal.SIGINT, previous)


def serve(args):
    render = _make_renderer(args)
    directory = Path(args.dir)

    def write_job(pages):
        try:
            document = render(pages)
            path = unused_path(directory, time.strftime("print-%Y%m%d-%H%M%S"))
            with open(path, "xb") as file:
                file.write(document)
        except Exception as error:   # 1 ジョブの失敗で待ち受けを止めない
            print(f"x68print: PDF を書けません: {error}", file=sys.stderr)
            return
        print(path, flush=True)

    try:
        directory.mkdir(parents=True, exist_ok=True)
        listener = socket.create_server((args.listen, args.port))
    except OSError as error:
        raise SystemExit(f"x68print: {error}")
    with listener:
        server = Server(Printer(args.paper), write_job, args.idle, listener)
        print(f"x68print: {args.listen}:{args.port} で待ち受けます(Ctrl+C で終了)",
              file=sys.stderr)
        _run_until_interrupt(server)


def _positive_seconds(text):
    value = float(text)
    if not value > 0:
        raise argparse.ArgumentTypeError("正の値を指定してください")
    return value


def main(argv=None):
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument("--paper", choices=sorted(PAGE_HEIGHTS), default="a4")
    common.add_argument("--mincho", metavar="PATH[:N]")
    common.add_argument("--gothic", metavar="PATH[:N]")
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    one = commands.add_parser("convert", parents=[common], help="ファイルを PDF にする")
    one.add_argument("input")
    one.add_argument("-o", "--output", required=True)
    one.set_defaults(run=convert)
    server = commands.add_parser("serve", parents=[common], help="TCP で待ち受ける")
    server.add_argument("--port", type=int, default=DEFAULT_PORT)
    server.add_argument("--listen", default=DEFAULT_LISTEN)
    server.add_argument("--dir", default=".")
    server.add_argument("--idle", type=_positive_seconds, default=DEFAULT_IDLE)
    server.set_defaults(run=serve)
    args = parser.parse_args(argv)
    # 出力先の文字コードで表せないファイル名は、エスケープして表示する
    reconfigure = getattr(sys.stdout, "reconfigure", None)
    if reconfigure:
        reconfigure(errors="backslashreplace")
    args.run(args)


if __name__ == "__main__":
    main()
