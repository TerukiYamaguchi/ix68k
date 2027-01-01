import unittest

from helpers import KANJI_ON, items, positions, run


class Wrapping(unittest.TestCase):
    def test_full_width_with_rom_spacing(self):
        got = items(b"\x1cS\x06\x06" + KANJI_ON + b"$\"" * 49)
        self.assertEqual((got[47].x, got[47].x + got[47].left, got[47].y), (2820, 2826, 0))
        self.assertEqual((got[48].x, got[48].y), (0, 60))

    def test_full_width_default_spacing(self):
        got = items(KANJI_ON + b"$\"" * 52)
        self.assertEqual((got[50].x, got[50].y), (2800, 0))
        self.assertEqual((got[51].x, got[51].y), (0, 60))

    def test_pica_80_columns(self):
        got = items(b"A" * 81)
        self.assertEqual((got[79].x, got[79].y), (2844, 0))
        self.assertEqual((got[80].x, got[80].y), (0, 60))

    def test_last_line(self):
        pages = run(b"A\r\n" * 66)[0]
        self.assertEqual([len(p) for p in pages], [65, 1])
        self.assertEqual(pages[0][-1][0].y, 3840)
        self.assertEqual(pages[1][0][0].y, 0)

    def test_double_height(self):
        got = items(b"\x1aV" + b"A" * 81 + b"\nB")
        self.assertEqual((got[80].x, got[80].y), (0, 60))
        self.assertEqual(got[81].y, 180)


class Pages(unittest.TestCase):
    def test_blank_page_is_omitted(self):
        pages = run(b"A\x0c\x0cB")[0]
        self.assertEqual([[(i.char, i.x, i.y) for i, _ in p] for p in pages],
                         [[("A", 0, 0)], [("B", 0, 0)]])

    def test_reset_ejects(self):
        pages = run(b"A\x1bc1B")[0]
        self.assertEqual((len(pages), pages[1][0][0].x), (2, 0))

    def test_erase(self):
        pages = run(b"A\x1a\x1aB")[0]
        self.assertEqual([[(i.char, i.x, i.y) for i, _ in p] for p in pages], [[("B", 0, 0)]])

    def test_bottom_margin_not_less_than_page_is_ignored(self):
        pages = run(b"\x1bF01\x1bC03A\nB")[0]
        self.assertEqual((len(pages), pages[0][1][0].y), (1, 60))

    def test_page_start(self):
        for command in (b"\x1b5", b"\x1bF01", b"\x1bF00"):
            self.assertEqual(positions(b"A\n" + command + b"B")[1], ("B", 0, 60), command)

    def test_position_after_page_break(self):
        for data in (b"\x1bF01A\x0cB", b"\x1bF01A\x1b\x0b03B"):
            pages = run(data)[0]
            self.assertEqual(len(pages), 1)
            self.assertEqual((pages[0][1][0].x, pages[0][1][0].y), (0, 180), data)

    def test_initial_page_length_is_rounded_up(self):
        self.assertEqual(positions(b"\x1bC05" + b"\n" * 60 + b"A"), [("A", 0, 3600)])

    def test_new_paper_restores_page_length(self):
        printer = run()[2]
        printer.feed(b"\x1bF01A")
        self.assertEqual(len(printer.take_pages()), 1)
        printer.feed(b"B\x0cC")
        self.assertEqual(len(printer.take_pages()), 2)
        # ESC F 07 の 4 ページ目で用紙の下端を越え、次の用紙は初期のページ長になる
        pages = run(b"\x1bF07" + b"\x0c" * 4 + b"A\x0cB")[0]
        self.assertEqual(len(pages), 2)

    def test_new_paper_keeps_bottom_margin(self):
        pages = run(b"\x1bC05A\x1a\x0c" + b"\n" * 61 + b"B")[0]
        self.assertEqual((len(pages), pages[1][0][0].y), (2, 0))

    def test_image_only(self):
        self.assertEqual(len(run(b"\x1bJ\x00\x01\x80\x00\x00")[0]), 1)
        self.assertEqual(run(b"\x1bJ\x00\x01\x00\x00\x00")[0], [])

    def test_vertical_tab_channel_is_low_bits(self):
        self.assertEqual(positions(b"\x14002?\x0b2A"), [("A", 0, 120)])

    def test_vertical_tab(self):
        self.assertEqual(positions(b"A\n\x14001?\x0b1B")[1], ("B", 0, 180))

    def test_image_is_cut_at_bottom(self):
        pages = run(b"\x1bF01\x1b%9\x32\n\x1bI0001\xff\xff")[0]
        self.assertEqual(len(pages), 1)
        image = pages[0][0][0]
        self.assertEqual((image.y, image.rows, image.height), (150, 10, 30))


class Margins(unittest.TestCase):
    def test_left_margin_moves_head(self):
        self.assertEqual(positions(b"\x1bL010A"), [("A", 360, 0)])

    def test_position_outside_margin_is_ignored(self):
        self.assertEqual(positions(b"A\x10080B")[1], ("B", 36, 0))

    def test_tabs(self):
        self.assertEqual(positions(b"\x1bL010\tA"), [("A", 360, 0)])
        self.assertEqual(positions(b"\x1bL010\x1b(005.\tA"), [("A", 540, 0)])
        self.assertEqual(positions(b"\x1b2\tA"), [("A", 0, 0)])


class Overprint(unittest.TestCase):
    def test_same_glyph_is_merged(self):
        self.assertEqual(len(items(b"A\rA")), 1)
        self.assertEqual(len(items(b"A\r\x1b!A")), 2)

    def test_colors(self):
        page = run(b"\x1b\x19A\rB")[0][0]
        self.assertEqual([color for _, color in page], [6, 5])
        page = run(b"\x1b\x19A\rA\rA")[0][0]
        self.assertEqual([color for _, color in page], [0])

    def test_line_feed_cancels_color(self):
        for lines in (b"00", b"01"):
            page = run(b"\x1b\x19A\x1b\x0b" + lines + b"B")[0][0]
            self.assertEqual([color for _, color in page], [6, 0], lines)


if __name__ == "__main__":
    unittest.main()
