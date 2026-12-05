#!/usr/bin/env python3
"""NetBSD/x68k の .hds から、MCP の text_probe 用プロファイルを作る。

HDS 内の /netbsd（未 strip の ELF カーネル）を取り出し、次の採取点のアドレス・入口署名と
カーネルの SHA-256 を求めて tools-host/mcp/text_profiles/<profile>.toml を書く。
profile の [target] には auto = true を書くので、MCP サーバは NetBSD のカーネルが載ったことを
入口署名で見つけて自動で有効にする（手動で有効にするときだけ、取り出したカーネルを
text_probe(action="enable") の binary_path に渡す）。

  コンソール（ite、source=console.netbsd）: iteputchar・itecnputc の入口
  pty（uxterm など、source=pty.netbsd。すべての pty の出力が混ざる）:
    ttwrite_b_to_q  ttwrite 内の b_to_q 呼び出しの直後。引数はスタックに残っている
                    （S+0=cp、S+4=count、S+8=q）ので、積めた分 count-D0 だけを採る
    ttyoutput       入口（S+4=c、S+8=tp）。改行・ESC など OPOST で変換される文字
  どちらも [tp+t_oproc] == ptsstart のときだけ採る（ite の出力を除く）。
  tp+t_outq（q）= tp+0x68、t_oproc = tp+0x16C は、メモリで確かめた値を NetBSD 11.1 の
  sys/sys/tty.h の struct tty（m68k の offsetof）とも照合した（t_oproc は --tty-oproc-offset で変えられる）。

  make_text_profile.py <image.hds> [--kernel-out <path>] [--profile <name>] [--partition N]
                       [--tty-oproc-offset N]

カーネルは固定ベース（VirtAddr 0）なので、シンボルのアドレスがそのまま実行時 PC になる。
"""

from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import tomllib
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import ffs_cat  # noqa: E402

KERNEL_PATH = "/netbsd"
DEFAULT_PROFILE = "netbsd-local"
DEFAULT_KERNEL_NAME = "netbsd.kernel"
PROFILE_DIR = Path(__file__).resolve().parent.parent / "mcp" / "text_profiles"
PROFILE_NAME_RE = re.compile(r"[a-z0-9][a-z0-9_-]*")  # ix68k_mcp_server.py の _PROFILE_NAME_RE と同じ
SIGNATURE_LEN = 8
SOURCE = "console.netbsd"
PTY_SOURCE = "pty.netbsd"
PTY_PROBE_STRING_MAX = 256
TTY_OUTQ_OFFSET = 0x68  # struct tty の t_outq
TTY_OPROC_OFFSET = 0x16C  # struct tty の t_oproc
WHEN_EQ_SIGNATURE_LEN = 8

ELF_MAGIC = b"\x7fELF"
ELFCLASS32 = 1
ELFDATA2MSB = 2
EM_68K = 4
SHT_PROGBITS = 1
SHT_SYMTAB = 2
SHF_EXECINSTR = 0x4
ELF_HEADER_LEN = 52
SHDR_LEN = 40
SYM_LEN = 16
STT_FUNC = 2


@dataclass(frozen=True)
class ProbeSpec:
    """採取する関数と、文字の引数の位置（入口時の A7 からのオフセット）。"""

    symbol: str
    value: str


# iteputchar(int c, struct ite_softc *ip): c = A7+4
# itecnputc(dev_t dev, int c): dev_t は 64 bit なので c = A7+12
PROBES = (
    ProbeSpec("iteputchar", "s+4"),
    ProbeSpec("itecnputc", "s+c"),
)


class ProfileError(RuntimeError):
    pass


@dataclass(frozen=True)
class Section:
    sh_type: int
    flags: int
    addr: int
    offset: int
    size: int
    link: int


def _sections(data: bytes) -> list[Section]:
    if len(data) < ELF_HEADER_LEN or data[:4] != ELF_MAGIC:
        raise ProfileError("ELF ではありません（a.out や圧縮カーネルには対応していません）")
    if data[4] != ELFCLASS32 or data[5] != ELFDATA2MSB:
        raise ProfileError("32 bit ビッグエンディアンの ELF ではありません")
    (machine,) = struct.unpack_from(">H", data, 18)
    if machine != EM_68K:
        raise ProfileError(f"m68k の ELF ではありません（e_machine={machine}）")
    (shoff,) = struct.unpack_from(">I", data, 32)
    shentsize, shnum = struct.unpack_from(">HH", data, 46)
    if shentsize != SHDR_LEN or shoff + shnum * SHDR_LEN > len(data):
        raise ProfileError("セクションヘッダが壊れています")
    sections = []
    for index in range(shnum):
        fields = struct.unpack_from(">IIIIIIIIII", data, shoff + index * SHDR_LEN)
        sections.append(Section(sh_type=fields[1], flags=fields[2], addr=fields[3], offset=fields[4],
                                size=fields[5], link=fields[6]))
    return sections


@dataclass(frozen=True)
class Symbol:
    value: int
    size: int
    info: int

    @property
    def is_func(self) -> bool:
        return self.info & 0xF == STT_FUNC


def _symbols(data: bytes, sections: list[Section], wanted: set[str]) -> dict[str, list[Symbol]]:
    symtab = next((s for s in sections if s.sh_type == SHT_SYMTAB), None)
    if symtab is None:
        raise ProfileError("シンボル表がありません（strip 済みのカーネルには対応していません）")
    strtab = sections[symtab.link]
    found: dict[str, list[Symbol]] = {}
    for offset in range(symtab.offset, symtab.offset + symtab.size, SYM_LEN):
        name_off, value, size, info = struct.unpack_from(">IIIB", data, offset)
        start = strtab.offset + name_off
        name = data[start:data.index(b"\0", start)].decode("ascii", "replace")
        if name in wanted:
            found.setdefault(name, []).append(Symbol(value, size, info))
    return found


def _unique_func(symbols: dict[str, list[Symbol]], name: str) -> Symbol:
    """名前が STT_FUNC でちょうど 1 つのシンボルを返す（曖昧なら採取点を誤るのでエラー）。"""
    candidates = [sym for sym in symbols.get(name, []) if sym.is_func]
    if len(candidates) != 1:
        raise ProfileError(f"シンボル {name} が関数としてちょうど 1 つ見つかりません: {len(candidates)} 個")
    return candidates[0]


def _code_bytes(data: bytes, sections: list[Section], addr: int, length: int) -> bytes:
    for section in sections:
        if (section.sh_type == SHT_PROGBITS and section.flags & SHF_EXECINSTR
                and section.addr <= addr and addr + length <= section.addr + section.size):
            start = section.offset + addr - section.addr
            return data[start:start + length]
    raise ProfileError(f"アドレス ${addr:X} が実行可能セクションにありません")


def _be16(code: bytes, pos: int) -> int:
    return struct.unpack_from(">H", code, pos)[0]


def _be32(code: bytes, pos: int, signed: bool = False) -> int:
    return struct.unpack_from(">i" if signed else ">I", code, pos)[0]


def find_call_return(code: bytes, base: int, target: int) -> tuple[int, str]:
    """code（アドレス base から）の中の target への呼び出しを探し、その戻り番地と呼び出しの形を返す。

    直接呼び出し（jsr abs.l / jsr d16(pc) / bsr.w / bsr.l）と、lea・movea.l で An に target を入れて
    jsr (An) する間接呼び出しを数え、ちょうど 1 つのときだけ採用する。bsr.b は誤検出しやすいので見ない。
    """
    direct: list[int] = []
    loaded: set[int] = set()  # target を入れたアドレスレジスタ
    for pos in range(0, len(code) - 3, 2):
        word = _be16(code, pos)
        at = base + pos
        if word == 0x4EB9 and pos + 6 <= len(code) and _be32(code, pos + 2) == target:
            direct.append(at + 6)
        elif word in (0x4EBA, 0x6100) and at + 2 + struct.unpack_from(">h", code, pos + 2)[0] == target:
            direct.append(at + 4)
        elif word == 0x61FF and pos + 6 <= len(code) and at + 2 + _be32(code, pos + 2, True) == target:
            direct.append(at + 6)
        elif word & 0xF1FF in (0x41F9, 0x207C) and pos + 6 <= len(code) and _be32(code, pos + 2) == target:
            loaded.add((word >> 9) & 7)
        elif word & 0xF1FF == 0x41FA and at + 2 + struct.unpack_from(">h", code, pos + 2)[0] == target:
            loaded.add((word >> 9) & 7)
    indirect = [base + pos + 2 for pos in range(0, len(code) - 1, 2)
                if _be16(code, pos) & 0xFFF8 == 0x4E90 and _be16(code, pos) & 7 in loaded]
    calls = [(ret, "直接") for ret in direct] + [(ret, "間接 (lea + jsr (An))") for ret in indirect]
    if len(calls) != 1:
        raise ProfileError(f"ttwrite 内の b_to_q 呼び出しがちょうど 1 つ見つかりません: {len(calls)} 個")
    return calls[0]


def _branch_into(code: bytes, base: int, target: int) -> bool:
    """code の中に target へ飛ぶ Bcc/BRA/DBcc があるか（呼び出し以外の経路で採取点が発火しないか）。"""
    for pos in range(0, len(code) - 1, 2):
        word = _be16(code, pos)
        at = base + pos
        if word & 0xF000 == 0x6000 and (word >> 8) & 0xF != 1:  # BRA/Bcc（BSR を除く）
            disp = word & 0xFF
            if disp == 0 and pos + 4 <= len(code):
                dest = at + 2 + struct.unpack_from(">h", code, pos + 2)[0]
            elif disp == 0xFF and pos + 6 <= len(code):
                dest = at + 2 + _be32(code, pos + 2, True)
            else:
                dest = at + 2 + (disp - 256 if disp >= 0x80 else disp)
            if dest == target:
                return True
        elif word & 0xF0F8 == 0x50C8 and pos + 4 <= len(code):  # DBcc
            if at + 2 + struct.unpack_from(">h", code, pos + 2)[0] == target:
                return True
    return False


def _has_outq_lea(code: bytes) -> bool:
    """lea TTY_OUTQ_OFFSET(An),Am があるか（t_outq のオフセットの裏取り）。"""
    return any(_be16(code, pos) & 0xF1F8 == 0x41E8 and _be16(code, pos + 2) == TTY_OUTQ_OFFSET
               for pos in range(0, len(code) - 3, 2))


def _toml_probe(fields: list[tuple[str, object]]) -> list[str]:
    lines = ["", "[[probe]]"]
    for key, value in fields:
        if isinstance(value, str):
            lines.append(f'{key} = "{value}"')
        elif key in ("pc", "when_eq"):
            lines.append(f"{key} = 0x{value:08x}")
        elif key == "when_off":
            lines.append(f"{key} = 0x{value:x}")
        else:
            lines.append(f"{key} = {value}")
    return lines


def build_profile(kernel: bytes, description: str, oproc_offset: int = TTY_OPROC_OFFSET,
                  warnings: list[str] | None = None) -> str:
    """カーネルの ELF から TOML プロファイルの文字列を作る。"""
    warnings = warnings if warnings is not None else []
    sections = _sections(kernel)
    pty_names = {"ttwrite", "b_to_q", "ttyoutput", "ptsstart"}
    symbols = _symbols(kernel, sections, {p.symbol for p in PROBES} | pty_names)
    missing = [p.symbol for p in PROBES if p.symbol not in symbols]
    if missing:
        raise ProfileError(f"シンボルが見つかりません: {', '.join(missing)}")
    ttwrite, b_to_q, ttyoutput, ptsstart = (_unique_func(symbols, name)
                                            for name in ("ttwrite", "b_to_q", "ttyoutput", "ptsstart"))
    ttwrite_code = _code_bytes(kernel, sections, ttwrite.value, ttwrite.size)
    return_pc, call_kind = find_call_return(ttwrite_code, ttwrite.value, b_to_q.value)
    if _branch_into(ttwrite_code, ttwrite.value, return_pc):
        raise ProfileError(f"ttwrite 内に b_to_q の戻り番地 ${return_pc:X} へ飛ぶ分岐があります")
    if call_kind != "直接":
        warnings.append(f"b_to_q は{call_kind}呼び出しです（戻り番地 ${return_pc:X}）")
    if not _has_outq_lea(ttwrite_code):
        warnings.append(f"ttwrite に lea ${TTY_OUTQ_OFFSET:X}(An) が見つかりません（t_outq のオフセットを要確認）")
    when_off_write = oproc_offset - TTY_OUTQ_OFFSET  # ttwrite の採取点の when_ptr は q = tp+t_outq
    ptsstart_signature = _code_bytes(kernel, sections, ptsstart.value, WHEN_EQ_SIGNATURE_LEN).hex()
    lines = [
        f"# {description}",
        "# Generated by tools-host/netbsd/make_text_profile.py. Regenerate it when the kernel changes.",
        "[target]",
        f'sha256 = "{hashlib.sha256(kernel).hexdigest()}"',
        "auto = true  # MCP サーバが入口署名の一致だけで自動で有効にする（binary_path は要らない）",
    ]
    for probe in PROBES:
        pc = symbols[probe.symbol][-1].value
        signature = _code_bytes(kernel, sections, pc, SIGNATURE_LEN)
        lines += _toml_probe([
            ("pc", pc), ("action", "char"), ("value", probe.value), ("size", 1), ("source", SOURCE),
            ("name", probe.symbol), ("encoding", "raw"), ("space", "supervisor"),
            ("signature", signature.hex()),
        ])
    lines += _toml_probe([
        ("pc", return_pc), ("action", "string"), ("value", "s+0"), ("size", PTY_PROBE_STRING_MAX),
        ("source", PTY_SOURCE), ("name", "ttwrite_b_to_q"), ("encoding", "raw"), ("space", "supervisor"),
        ("signature", _code_bytes(kernel, sections, return_pc, SIGNATURE_LEN).hex()),
        ("length", "s+4-d0"), ("when_ptr", "s+8"), ("when_off", when_off_write),
        ("when_eq", ptsstart.value), ("when_eq_signature", ptsstart_signature),
    ])
    lines += _toml_probe([
        ("pc", ttyoutput.value), ("action", "char"), ("value", "s+4"), ("size", 1),
        ("source", PTY_SOURCE), ("name", "ttyoutput"), ("encoding", "raw"), ("space", "supervisor"),
        ("signature", _code_bytes(kernel, sections, ttyoutput.value, SIGNATURE_LEN).hex()),
        ("when_ptr", "s+8"), ("when_off", oproc_offset),
        ("when_eq", ptsstart.value), ("when_eq_signature", ptsstart_signature),
    ])
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("image", type=Path, help="NetBSD をインストールした .hds")
    parser.add_argument("--kernel-out", type=Path, default=None,
                        help=f"取り出したカーネルの保存先（既定: HDS と同じディレクトリの {DEFAULT_KERNEL_NAME}）")
    parser.add_argument("--profile", default=DEFAULT_PROFILE, help=f"プロファイル名（既定: {DEFAULT_PROFILE}）")
    parser.add_argument("--partition", type=int, default=None, help="X68K パーティション表の番号（既定: 最初の BSD ffs）")
    parser.add_argument("--tty-oproc-offset", type=lambda text: int(text, 0), default=TTY_OPROC_OFFSET,
                        help=f"struct tty の t_oproc のオフセット（既定: 0x{TTY_OPROC_OFFSET:X}）")
    args = parser.parse_args()
    if not PROFILE_NAME_RE.fullmatch(args.profile):
        print(f"エラー: プロファイル名は {PROFILE_NAME_RE.pattern} の形にします: {args.profile}", file=sys.stderr)
        return 1
    kernel_out = args.kernel_out or args.image.with_name(DEFAULT_KERNEL_NAME)
    profile_path = PROFILE_DIR / f"{args.profile}.toml"
    try:
        kernel = ffs_cat.extract(args.image, KERNEL_PATH, args.partition)
        warnings: list[str] = []
        profile = build_profile(kernel, f"NetBSD/x68k kernel {KERNEL_PATH} from {args.image.name}",
                                args.tty_oproc_offset, warnings)
        kernel_out.write_bytes(kernel)
        profile_path.write_text(profile, encoding="utf-8")
    except (ffs_cat.FfsError, ProfileError, OSError) as error:
        print(f"エラー: {error}", file=sys.stderr)
        return 1
    for warning in warnings:
        print(f"注意: {warning}", file=sys.stderr)
    entry_pc = next(p["pc"] for p in tomllib.loads(profile)["probe"] if p["name"] == PROBES[0].symbol)
    print(f"プロファイル: {profile_path}")
    print(f"カーネル:     {kernel_out}")
    print("自動:         MCP サーバがカーネルのロード後に自動で有効にする（text_probe(action=\"status\") の AUTO=）")
    print(f"手動で止める: breakpoint(action=\"wait\", address=0x{entry_pc:x}, timeout_ms=25000)  # {PROBES[0].symbol}")
    print(f"pty の出力は source={PTY_SOURCE}（すべての pty が混ざる）。オフセット $68・${args.tty_oproc_offset:X}"
          "（既定値は NetBSD 11.1 の struct tty と照合済み）")
    print(f'手動で有効に: text_probe(action="enable", profile="{args.profile}", binary_path="{kernel_out.resolve()}")')
    return 0


if __name__ == "__main__":
    sys.exit(main())
