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
ITEPUTCHAR_OFF = 0x10
ITECNPUTC_OFF = 0x40
SHF_ALLOC = 0x2
SHT_STRTAB = 3


def _section_header(name: int, sh_type: int, flags: int, addr: int, offset: int, size: int,
                    link: int = 0, entsize: int = 0) -> bytes:
    return struct.pack(">IIIIIIIIII", name, sh_type, flags, addr, offset, size, link, 0, 0, entsize)


def _make_elf(symbols: dict[str, int], machine: int = mtp.EM_68K) -> bytes:
    text = bytearray(0x80)
    text[ITEPUTCHAR_OFF:ITEPUTCHAR_OFF + 8] = bytes.fromhex("2f0e2c4f48e7303c")
    text[ITECNPUTC_OFF:ITECNPUTC_OFF + 8] = bytes.fromhex("4e56fff848e73038")
    strtab = bytearray(b"\0")
    symtab = bytearray(mtp.SYM_LEN)  # 先頭は空シンボル
    for name, value in symbols.items():
        symtab += struct.pack(">IIIBBH", len(strtab), value, 0, 0x12, 0, 1)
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


VALID_SYMBOLS = {
    "iteputchar": TEXT_ADDR + ITEPUTCHAR_OFF,
    "itecnputc": TEXT_ADDR + ITECNPUTC_OFF,
}


class BuildProfileTest(unittest.TestCase):
    def test_profile_values(self):
        kernel = _make_elf(VALID_SYMBOLS)
        profile = tomllib.loads(mtp.build_profile(kernel, "test"))
        self.assertEqual(profile["target"]["sha256"], hashlib.sha256(kernel).hexdigest())
        probes = {p["name"]: p for p in profile["probe"]}
        self.assertEqual(probes["iteputchar"]["pc"], TEXT_ADDR + ITEPUTCHAR_OFF)
        self.assertEqual(probes["iteputchar"]["signature"], "2f0e2c4f48e7303c")
        self.assertEqual(probes["iteputchar"]["value"], "s+4")
        self.assertEqual(probes["itecnputc"]["pc"], TEXT_ADDR + ITECNPUTC_OFF)
        self.assertEqual(probes["itecnputc"]["signature"], "4e56fff848e73038")
        self.assertEqual(probes["itecnputc"]["value"], "s+c")
        for probe in probes.values():
            self.assertEqual(probe["action"], "char")
            self.assertEqual(probe["space"], "supervisor")

    def test_missing_symbol(self):
        kernel = _make_elf({"iteputchar": TEXT_ADDR + ITEPUTCHAR_OFF})
        with self.assertRaisesRegex(mtp.ProfileError, "itecnputc"):
            mtp.build_profile(kernel, "test")

    def test_symbol_outside_text(self):
        kernel = _make_elf({**VALID_SYMBOLS, "itecnputc": 0x100000})
        with self.assertRaisesRegex(mtp.ProfileError, "実行可能セクション"):
            mtp.build_profile(kernel, "test")

    def test_not_elf(self):
        with self.assertRaisesRegex(mtp.ProfileError, "ELF ではありません"):
            mtp.build_profile(bytes(64), "test")

    def test_wrong_machine(self):
        with self.assertRaisesRegex(mtp.ProfileError, "m68k"):
            mtp.build_profile(_make_elf(VALID_SYMBOLS, machine=3), "test")


if __name__ == "__main__":
    unittest.main()
