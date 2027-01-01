import unittest

from helpers import KANJI_OFF, KANJI_ON, items, positions, run

# `copy` で PRN へ「A漢字B」を出力して ROM が出したバイト列
ROM_KANJI = b"A\x1bK\x1cS\x06\x064A;z\x1bHB\r\n"


class Splitting(unittest.TestCase):
    def assert_same_at_every_split(self, data):
        whole = run(data)[0]
        for i in range(len(data) + 1):
            self.assertEqual(run(data[:i], data[i:])[0], whole, f"split at {i}")
        return [(it.char, it.x, it.y) for page in whole for it, _ in page]

    def test_image_data_is_not_a_command(self):
        data = b"\x1bJ\x00\x02\x1b\x0c\x00\x1b\x0c\x00A"
        got = self.assert_same_at_every_split(data)
        self.assertEqual([p for p in got if p[0]], [("A", 4, 0)])

    def test_image_column_count_is_big_endian(self):
        got = self.assert_same_at_every_split(b"\x1bJ\x00\x01\x1b\x0c\x00A")
        self.assertEqual([p for p in got if p[0]], [("A", 2, 0)])

    def test_can_in_kanji_mode(self):
        got = self.assert_same_at_every_split(b"\x1bK\x18$\"\x1bHA")
        self.assertEqual([c for c, _, _ in got], ["あ", "A"])

    def test_cr_in_kanji_mode(self):
        got = self.assert_same_at_every_split(b"\x1bK$\"\r$$\x1bHA")
        self.assertEqual(got, [("あ", 0, 0), ("い", 0, 0), ("A", 56, 0)])


class Characters(unittest.TestCase):
    def test_rom_kanji(self):
        got = [(i.char, i.x + i.left, i.y) for i in items(ROM_KANJI)]
        self.assertEqual(got, [("A", 0, 0), ("漢", 42, 0), ("字", 102, 0), ("B", 156, 0)])

    def test_kana_modes(self):
        self.assertEqual([i.char for i in items(b"\xb1\x1b&\xb1\x1b$\xb1")], ["ｱ", "あ", "ｱ"])
        self.assertEqual([i.char for i in items(b"\x1b&\x1bK\x00\xb1")], ["ｱ"])

    def test_esc_p_leaves_kanji_mode(self):
        self.assertEqual([i.char for i in items(b"\x1bK\x1bPAB")], ["A", "B"])

    def test_null(self):
        self.assertEqual(positions(b"A\x00B"), [("A", 0, 0), ("B", 36, 0)])
        self.assertEqual(positions(b"\x1bK\x00\x00\x1bHA"), [("A", 0, 0)])

    def test_second_byte_may_be_esc(self):
        self.assertEqual(positions(b"\x1bK$\x1b\x1bHA"), [("〓", 0, 0), ("A", 56, 0)])

    def test_shift_jis(self):
        self.assertEqual([i.char for i in items(KANJI_ON + "漢あ".encode("cp932"))],
                         ["漢", "あ"])

    def test_gaiji_range(self):
        for code in (b"\x76\x21", b"\x76\x7e", b"\x77\x21", b"\x77\x26"):
            pages, warnings, _ = run(KANJI_ON + code)
            self.assertEqual((pages[0][0][0].char, warnings), ("〓", []), code)
        for code in (b"\x76\x7f", b"\x77\x27"):
            pages, warnings, _ = run(KANJI_ON + code)
            self.assertEqual((pages[0][0][0].char, len(warnings)), ("〓", 1), code)

    def test_gaiji_is_defined_by_jis_only(self):
        pattern = b"\xff" * 32
        for code, defined in ((b"\x76\x21", True), (b"\xeb\x9f", False)):
            for use in (b"\x76\x21", b"\xeb\x9f"):
                got = items(b"\x1b*" + code + pattern + KANJI_ON + use)
                self.assertEqual(bool(got[0].bitmap), defined, (code, use))


class Commands(unittest.TestCase):
    def test_unknown_is_dropped_and_reported_once(self):
        pages, warnings, _ = run(b"\x1bzA\x1bzB")
        self.assertEqual([i.char for i, _ in pages[0]], ["A", "B"])
        self.assertEqual(len(warnings), 1)

    def test_partial_command_is_reported_once(self):
        _, warnings, printer = run(b"A\x1bM\x00\x01\xff")
        printer.abort_partial()
        self.assertEqual(len(warnings), 1)

    def test_line_height_reset(self):
        self.assertEqual(positions(b"A\r\x1b%9\x00\nB")[1], ("B", 0, 60))
        _, _, printer = run(b"\x1b8\x1bM\x00\x00")
        self.assertEqual(printer.layout.line_height, 47)
        printer.feed(b"\x1b%9\x00")
        self.assertEqual(printer.layout.line_height, 45)

    def test_position_after_image(self):
        image = b"\x1bJ\x00\x01\xff\xff\xff"
        self.assertEqual(positions(image + b"\nA")[-1], ("A", 2, 60))
        self.assertEqual(positions(b"\x1b8" + image + b"\nA")[-1], ("A", 2, 48))


if __name__ == "__main__":
    unittest.main()


class Review(unittest.TestCase):
    def test_long_column_number_is_ignored(self):
        got = items(b"\x1b(8," + b"9" * 1000 + b".\tA")
        self.assertEqual([(i.char, i.x) for i in got], [("A", 288)])

    def test_vertical_turns(self):
        pairs = ((0x21, 0x22, "punct"), (0x21, 0x3C, "flip"), (0x21, 0x41, "flip"),
                 (0x24, 0x43, "small"), (0x25, 0x76, "small"), (0x24, 0x22, "ccw"),
                 (0x21, 0x4A, ""))
        for high, low, turn in pairs:
            got = items(KANJI_ON + b"\x1cJ" + bytes((high, low)))
            self.assertEqual(got[0].turn, turn, (high, low))

    def test_empty_gaiji_prints_only_underline(self):
        define = KANJI_ON + b"\x1b*\x76\x21" + bytes(32)
        self.assertEqual(run(define + b"\x76\x21")[0], [])
        got = items(define + b"\x1bX\x76\x21")
        self.assertEqual([(i.underline, any(i.bitmap)) for i in got], [(True, False)])
