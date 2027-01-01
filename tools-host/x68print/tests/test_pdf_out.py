import re
import shutil
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

import helpers
import charset
import x68print

try:
    import pdf_out
    FONTS = x68print.select_fonts(None, None)
except (ImportError, FileNotFoundError) as error:
    pdf_out, REASON = None, str(error)
else:
    REASON = ""

RENDER_DPI = 360


def render(data, paper="a4"):
    return pdf_out.render(helpers.run(data, paper=paper)[0], paper, FONTS)


def streams(document):
    result = []
    for match in re.finditer(rb"stream\n(.*?)\nendstream", document, re.S):
        try:
            result.append(zlib.decompress(match.group(1)))
        except zlib.error:
            pass
    return b"\n".join(result)


def page_count(document):
    return len(re.findall(rb"/Type /Page\b", document))


@unittest.skipIf(pdf_out is None, f"fpdf2 か日本語フォントがない: {REASON}")
class Pdf(unittest.TestCase):
    def path(self, document):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        path = Path(directory.name) / "out.pdf"
        path.write_bytes(document)
        return path

    @unittest.skipUnless(shutil.which("pdftotext"), "pdftotext がない")
    def test_text(self):
        data = b"Hello\rHello\r\n\x1bK" + "漢字".encode("cp932") + b"\x1bH\r\n\x1bq\x02SHADOW"
        text = subprocess.run(["pdftotext", "-layout", self.path(render(data)), "-"],
                              capture_output=True, check=True, encoding="utf-8").stdout
        self.assertEqual("".join(text.split()), "Hello漢字SHADOW")

    @unittest.skipUnless(shutil.which("pdftotext"), "pdftotext がない")
    def test_cells_are_contiguous(self):
        # ROM と同じ字間。字の間に空白が入ると検索できない
        data = b"\x1cS\x06\x06\x1bK" + "漢字の印字".encode("cp932") + b"\x1bH CONFIG"
        text = subprocess.run(["pdftotext", "-layout", self.path(render(data)), "-"],
                              capture_output=True, check=True, encoding="utf-8").stdout
        self.assertEqual(text.split(), ["漢字の印字", "CONFIG"])

    def test_every_ank_code_has_a_glyph(self):
        import charset
        import truetype
        chars = set(charset.ANK_KATAKANA.values()) | set(charset.ANK_HIRAGANA.values())
        for path, number in FONTS:
            source = truetype.Source(path, number)
            self.addCleanup(source.close)
            missing = [c for c in chars - {" "} if source.width(c) is None]
            self.assertEqual(missing, [], path)

    def test_pages(self):
        self.assertEqual(page_count(render(b"A\x0c\x0cB")), 2)

    def test_underline_position_color_and_blend(self):
        document = render(b"\x1b\x19\x1bXA")
        content = streams(document)
        left = (210 - 8 * 25.4) / 2 * 72 / 25.4
        bottom = 297 * 72 / 25.4 - 11 * 72 / 25.4 - 46 * 0.2
        self.assertIn(f"{left:.3f} {bottom:.3f} 7.200 0.200 re f".encode(), content)
        self.assertIn(b"1 1 0 rg", content)
        self.assertIn(b"/BM /Multiply", document)

    def test_images_and_styles(self):
        data = (b"\x1bJ\x00\x01\xff\x00\x00\x1b*\x76\x21" + b"\xaa" * 32 + b"\x1bKv!\x1bH"
                b"\x1cJ\x1bK$\"!\"\x1bH\x1cK\x1bq\x03Z\x1b!Z")
        self.assertIn(b"re f", streams(render(data)))

    @unittest.skipUnless(shutil.which("pdftoppm"), "pdftoppm がない")
    def test_overprint_colors(self):
        # 左右に重なる別々の画像: 黄の上にマゼンタを打つと交差部は赤
        block = b"\x1bM\x00\x30" + b"\xff" * (6 * 48)
        data = b"\x1b\x19" + block + b"\r\x1b\\\x0c\x00" + block
        path = self.path(render(data))
        subprocess.run(["pdftoppm", "-r", str(RENDER_DPI), "-singlefile", path, path.with_suffix("")],
                       check=True)
        image = path.with_suffix(".ppm").read_bytes()
        _, size, _, pixels = image.split(b"\n", 3)
        width = int(size.split()[0])
        left = (210 - 8 * 25.4) / 2 / 25.4 * RENDER_DPI
        top = 11 / 25.4 * RENDER_DPI

        def pixel(x, y):
            offset = (int(top + y) * width + int(left + x)) * 3
            return tuple(pixels[offset:offset + 3])

        self.assertEqual(pixel(12, 24), (255, 255, 0))
        self.assertEqual(pixel(36, 24), (255, 0, 0))
        self.assertEqual(pixel(60, 24), (255, 0, 255))


@unittest.skipUnless(pdf_out, REASON)
class Glyphs(unittest.TestCase):
    def test_turns_map_the_cell(self):
        # 2x1 の枠(左上 (10, 20))。枠の中の割合で指定した点の移り先
        left, top, width, height = 10, 20, 2, 1
        cases = (("ccw", (1, 0), (0, 0)), ("flip", (0, 0), (0, 1)),
                 ("punct", (0, 1), (1 / 3, 1 / 3)), ("small", (0, 1), (7 / 8, 7 / 8)))
        for turn, (u, v), (to_u, to_v) in cases:
            a, b, c, d, e, f = pdf_out._turn_matrix(turn, left, top, width, height)
            x, y = left + u * width, top - v * height
            self.assertAlmostEqual(a * x + c * y + e, left + to_u * width, msg=turn)
            self.assertAlmostEqual(b * x + d * y + f, top - to_v * height, msg=turn)

    def test_missing_glyph_is_drawn(self):
        import truetype
        source = truetype.Source(*FONTS[0])
        self.addCleanup(source.close)
        source.cmap = {}      # どの字も持たないフォントとして扱う
        for char in set(charset.ANK_KATAKANA.values()) | {"亜"}:
            if char.strip():
                self.assertTrue(source.path(char), f"U+{ord(char):04X}")


if __name__ == "__main__":
    unittest.main()
