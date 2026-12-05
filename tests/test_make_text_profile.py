#!/usr/bin/env python3
"""tools-host/netbsd/make_text_profile.py の単体テスト。

最小の m68k ELF（.text・.symtab・.strtab）を組み立て、生成したプロファイルの
アドレス・入口署名・SHA-256 を確認する。
"""

import hashlib
import struct
import sys
import tomllib
import unittest
from pathlib import Path

_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(_ROOT / "tools-host" / "netbsd"))
import make_text_profile as mtp  # noqa: E402

TEXT_ADDR = 0x8000
TEXT_OFFSET = 0x100
TEXT_SIZE = 0x200
ITEPUTCHAR_OFF = 0x10
ITECNPUTC_OFF = 0x40
TTWRITE_OFF, TTWRITE_SIZE = 0x80, 0x40
B_TO_Q_OFF = 0xE0
TTYOUTPUT_OFF = 0x100
PTSSTART_OFF = 0x120
SHF_ALLOC = 0x2
SHT_STRTAB = 3
STT_FUNC_GLOBAL = 0x12
STT_OBJECT_GLOBAL = 0x11

# 命令列（ttwrite 本体に置く）。b_to_q の絶対アドレスを埋め込む。
B_TO_Q = TEXT_ADDR + B_TO_Q_OFF
LEA_OUTQ = bytes.fromhex("41ec0068")  # lea $68(a4),a0
NOP = bytes.fromhex("4e71")
JSR_DIRECT = bytes.fromhex("4eb9") + B_TO_Q.to_bytes(4, "big")
LEA_A3 = bytes.fromhex("47f9") + B_TO_Q.to_bytes(4, "big")  # lea b_to_q,a3
JSR_A3 = bytes.fromhex("4e93")
AFTER_CALL = bytes.fromhex("22029280d36d017c")  # 戻り番地の命令列（署名になる）


def _section_header(name: int, sh_type: int, flags: int, addr: int, offset: int, size: int,
                    link: int = 0, entsize: int = 0) -> bytes:
    return struct.pack(">IIIIIIIIII", name, sh_type, flags, addr, offset, size, link, 0, 0, entsize)


def _ttwrite_code(*parts: bytes) -> bytes:
    code = b"".join(parts)
    assert len(code) <= TTWRITE_SIZE
    return code + NOP * ((TTWRITE_SIZE - len(code)) // len(NOP))


# 11.1 と同じ形（lea + jsr (a3)）。戻り番地は ttwrite + 0x8 + 0x6 + 0x2 の位置。
TTWRITE_INDIRECT = _ttwrite_code(LEA_OUTQ, NOP, LEA_A3, JSR_A3, AFTER_CALL)
TTWRITE_DIRECT = _ttwrite_code(LEA_OUTQ, JSR_DIRECT, AFTER_CALL)
RETURN_INDIRECT = TEXT_ADDR + TTWRITE_OFF + len(LEA_OUTQ + NOP + LEA_A3 + JSR_A3)
RETURN_DIRECT = TEXT_ADDR + TTWRITE_OFF + len(LEA_OUTQ + JSR_DIRECT)


def _make_elf(symbols: list[tuple[str, int, int, int]], ttwrite: bytes = TTWRITE_INDIRECT,
              machine: int = mtp.EM_68K) -> bytes:
    """symbols は (名前, アドレス, サイズ, st_info) のリスト。"""
    text = bytearray(TEXT_SIZE)
    text[ITEPUTCHAR_OFF:ITEPUTCHAR_OFF + 8] = bytes.fromhex("2f0e2c4f48e7303c")
    text[ITECNPUTC_OFF:ITECNPUTC_OFF + 8] = bytes.fromhex("4e56fff848e73038")
    text[TTWRITE_OFF:TTWRITE_OFF + TTWRITE_SIZE] = ttwrite
    text[TTYOUTPUT_OFF:TTYOUTPUT_OFF + 8] = bytes.fromhex("2f0e2c4f48e73f20")
    text[PTSSTART_OFF:PTSSTART_OFF + 8] = bytes.fromhex("2f0e2c4f2f0a2f02")
    strtab = bytearray(b"\0")
    symtab = bytearray(mtp.SYM_LEN)  # 先頭は空シンボル
    for name, value, size, info in symbols:
        symtab += struct.pack(">IIIBBH", len(strtab), value, size, info, 0, 1)
        strtab += name.encode() + b"\0"
    symtab_off = TEXT_OFFSET + len(text)
    strtab_off = symtab_off + len(symtab)
    shoff = strtab_off + len(strtab)
    sections = [
        _section_header(0, 0, 0, 0, 0, 0),
        _section_header(0, mtp.SHT_PROGBITS, SHF_ALLOC | mtp.SHF_EXECINSTR, TEXT_ADDR, TEXT_OFFSET, len(text)),
        _section_header(0, mtp.SHT_SYMTAB, 0, 0, symtab_off, len(symtab), link=3, entsize=mtp.SYM_LEN),
        _section_header(0, SHT_STRTAB, 0, 0, strtab_off, len(strtab)),
    ]
    header = bytearray(mtp.ELF_HEADER_LEN)
    header[0:4] = mtp.ELF_MAGIC
    header[4] = mtp.ELFCLASS32
    header[5] = mtp.ELFDATA2MSB
    header[6] = 1
    struct.pack_into(">HHI", header, 16, 2, machine, 1)
    struct.pack_into(">I", header, 32, shoff)
    struct.pack_into(">HHHHHH", header, 40, mtp.ELF_HEADER_LEN, 0, 0, mtp.SHDR_LEN, len(sections), 3)
    out = bytearray(header)
    out += bytes(TEXT_OFFSET - len(out))
    out += text + symtab + strtab
    for section in sections:
        out += section
    return bytes(out)


def _sym(name: str, offset: int, size: int = 0x10, info: int = STT_FUNC_GLOBAL) -> tuple[str, int, int, int]:
    return name, TEXT_ADDR + offset, size, info


VALID_SYMBOLS = [
    _sym("iteputchar", ITEPUTCHAR_OFF),
    _sym("itecnputc", ITECNPUTC_OFF),
    _sym("ttwrite", TTWRITE_OFF, TTWRITE_SIZE),
    _sym("b_to_q", B_TO_Q_OFF),
    _sym("ttyoutput", TTYOUTPUT_OFF),
    _sym("ptsstart", PTSSTART_OFF),
]


def _replace(symbols: list, name: str, new: tuple | None) -> list:
    rest = [s for s in symbols if s[0] != name]
    return rest + ([new] if new else [])


class BuildProfileTest(unittest.TestCase):
    def _build(self, symbols=VALID_SYMBOLS, **kwargs):
        warnings: list[str] = []
        text = mtp.build_profile(_make_elf(symbols, **kwargs), "test", warnings=warnings)
        return tomllib.loads(text), warnings

    def test_profile_values(self):
        kernel = _make_elf(VALID_SYMBOLS)
        profile = tomllib.loads(mtp.build_profile(kernel, "test"))
        self.assertEqual(profile["target"]["sha256"], hashlib.sha256(kernel).hexdigest())
        self.assertIs(profile["target"]["auto"], True)  # MCP サーバの自動有効化の対象にする
        probes = {p["name"]: p for p in profile["probe"]}
        self.assertEqual(probes["iteputchar"]["pc"], TEXT_ADDR + ITEPUTCHAR_OFF)
        self.assertEqual(probes["iteputchar"]["signature"], "2f0e2c4f48e7303c")
        self.assertEqual(probes["iteputchar"]["value"], "s+4")
        self.assertEqual(probes["itecnputc"]["pc"], TEXT_ADDR + ITECNPUTC_OFF)
        self.assertEqual(probes["itecnputc"]["signature"], "4e56fff848e73038")
        self.assertEqual(probes["itecnputc"]["value"], "s+c")
        for probe in probes.values():
            self.assertEqual(probe["space"], "supervisor")
        for name in ("iteputchar", "itecnputc"):
            self.assertEqual(probes[name]["action"], "char")
            self.assertEqual(probes[name]["source"], "console.netbsd")
            self.assertNotIn("when_ptr", probes[name])

    def test_pty_probes_indirect_call(self):
        profile, warnings = self._build()
        probes = {p["name"]: p for p in profile["probe"]}
        write = probes["ttwrite_b_to_q"]
        self.assertEqual(write["pc"], RETURN_INDIRECT)
        self.assertEqual(write["signature"], AFTER_CALL.hex())
        self.assertEqual((write["action"], write["value"], write["length"]), ("string", "s+0", "s+4-d0"))
        self.assertEqual((write["when_ptr"], write["when_off"]), ("s+8", 0x16C - 0x68))
        self.assertEqual(write["when_eq"], TEXT_ADDR + PTSSTART_OFF)
        self.assertEqual(write["when_eq_signature"], "2f0e2c4f2f0a2f02")
        out = probes["ttyoutput"]
        self.assertEqual(out["pc"], TEXT_ADDR + TTYOUTPUT_OFF)
        self.assertEqual((out["action"], out["value"], out["size"]), ("char", "s+4", 1))
        self.assertEqual((out["when_ptr"], out["when_off"], out["when_eq"]),
                         ("s+8", 0x16C, TEXT_ADDR + PTSSTART_OFF))
        for probe in (write, out):
            self.assertEqual(probe["source"], "pty.netbsd")
        self.assertEqual(len(warnings), 1)
        self.assertIn("間接", warnings[0])

    def test_pty_probe_direct_call(self):
        profile, warnings = self._build(ttwrite=TTWRITE_DIRECT)
        write = next(p for p in profile["probe"] if p["name"] == "ttwrite_b_to_q")
        self.assertEqual(write["pc"], RETURN_DIRECT)
        self.assertEqual(warnings, [])

    def test_oproc_offset_override(self):
        text = mtp.build_profile(_make_elf(VALID_SYMBOLS), "test", oproc_offset=0x170)
        probes = {p["name"]: p for p in tomllib.loads(text)["probe"]}
        self.assertEqual(probes["ttyoutput"]["when_off"], 0x170)
        self.assertEqual(probes["ttwrite_b_to_q"]["when_off"], 0x170 - 0x68)

    def test_no_call(self):
        with self.assertRaisesRegex(mtp.ProfileError, "ちょうど 1 つ.*0 個"):
            self._build(ttwrite=_ttwrite_code(LEA_OUTQ, AFTER_CALL))

    def test_lea_without_jsr(self):
        with self.assertRaisesRegex(mtp.ProfileError, "0 個"):
            self._build(ttwrite=_ttwrite_code(LEA_OUTQ, LEA_A3, AFTER_CALL))

    def test_two_calls(self):
        with self.assertRaisesRegex(mtp.ProfileError, "2 個"):
            self._build(ttwrite=_ttwrite_code(LEA_OUTQ, JSR_DIRECT, AFTER_CALL, JSR_DIRECT))

    def test_branch_into_return_address(self):
        # JSR_DIRECT（6 バイト）の直後（= 戻り番地）へ飛ぶ bra.b を末尾に置く。
        head = LEA_OUTQ + JSR_DIRECT
        branch_at = len(head) + len(AFTER_CALL)
        displacement = (len(head) - (branch_at + 2)) & 0xFF
        code = _ttwrite_code(head, AFTER_CALL, bytes([0x60, displacement]))
        with self.assertRaisesRegex(mtp.ProfileError, "分岐"):
            self._build(ttwrite=code)

    def test_missing_outq_lea_warns(self):
        _, warnings = self._build(ttwrite=_ttwrite_code(JSR_DIRECT, AFTER_CALL))
        self.assertTrue(any("t_outq" in w for w in warnings))

    def test_duplicate_symbol(self):
        symbols = VALID_SYMBOLS + [_sym("ptsstart", PTSSTART_OFF + 0x20)]
        with self.assertRaisesRegex(mtp.ProfileError, "ptsstart.*2 個"):
            self._build(symbols)

    def test_non_function_symbol(self):
        symbols = _replace(VALID_SYMBOLS, "ptsstart", _sym("ptsstart", PTSSTART_OFF, info=STT_OBJECT_GLOBAL))
        with self.assertRaisesRegex(mtp.ProfileError, "ptsstart.*0 個"):
            self._build(symbols)

    def test_missing_symbol(self):
        with self.assertRaisesRegex(mtp.ProfileError, "itecnputc"):
            self._build(_replace(VALID_SYMBOLS, "itecnputc", None))
        with self.assertRaisesRegex(mtp.ProfileError, "ttyoutput.*0 個"):
            self._build(_replace(VALID_SYMBOLS, "ttyoutput", None))

    def test_symbol_outside_text(self):
        symbols = _replace(VALID_SYMBOLS, "itecnputc", ("itecnputc", 0x100000, 0x10, STT_FUNC_GLOBAL))
        with self.assertRaisesRegex(mtp.ProfileError, "実行可能セクション"):
            self._build(symbols)

    def test_not_elf(self):
        with self.assertRaisesRegex(mtp.ProfileError, "ELF ではありません"):
            mtp.build_profile(bytes(64), "test")

    def test_wrong_machine(self):
        with self.assertRaisesRegex(mtp.ProfileError, "m68k"):
            mtp.build_profile(_make_elf(VALID_SYMBOLS, machine=3), "test")


if __name__ == "__main__":
    unittest.main()
