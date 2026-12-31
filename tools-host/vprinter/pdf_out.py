"""ページモデルを PDF にする。fpdf2 に依存する。"""

import sys
import tempfile
import unicodedata
from pathlib import Path

from fpdf import FPDF

import truetype
from page import DOTS_PER_INCH, PAGE_WIDTH
from truetype import BASELINE

POINTS_PER_INCH = 72
POINTS_PER_MM = POINTS_PER_INCH / 25.4
PT = POINTS_PER_INCH / DOTS_PER_INCH          # 1 ドットの長さ
PAPER_MM = {"a4": (210, 297), "a4-landscape": (297, 210)}
TOP_MARGIN_MM = 11

FONT_SIZE = 100          # この大きさで字を置き、行列で拡大縮小する
HALF_EM = 0.5
WIDE_GLYPH_EM = 0.75     # これより広い字形は枠いっぱいに縮める
OUTLINE_PT = 0.4
SHADOW_DOTS = 3

FILL, STROKE, FILL_STROKE = "FILL", "STROKE", "FILL_STROKE"


# 縦書きの字形の変換。枠を縦横 1 とした座標(右と下が正)で (a, b, c, d, e, f):
# u' = a*u + c*v + e, v' = b*u + d*v + f。縦横の拡大より先に掛かる。
TURNS = {
    "ccw": (0, -1, 1, 0, 0, 1),
    "flip": (1, 0, 0, -1, 0, 1),
    "punct": (0, -1, 1, 0, -2 / 3, 1 / 3),    # 左下 1/3 を右上へ移して回転
    "small": (0, -1, 1, 0, -1 / 8, 7 / 8),    # 左下 7/8 を右上へ移して回転
}


def _turn_matrix(turn, left, top, width, height):
    """左上が (left, top) の枠に turn を掛ける cm の行列。PDF の座標。"""
    a, b, c, d, e, f = TURNS[turn]
    skew_x, skew_y = -c * width / height, -b * height / width
    return (a, skew_y, skew_x, d,
            left - a * left - skew_x * top + e * width,
            top - skew_y * left - d * top - f * height)


def _rgb(color):
    return f"{color >> 2 & 1} {color >> 1 & 1} {color & 1}"


class _Fonts:
    """字ごとの置き方を決め、置き方の組ごとに埋め込みフォントを作る。

    同じ組の中では、字が決まれば字形内のずれと送り幅が決まる。
    """

    def __init__(self, fonts):
        self.paths = fonts
        self.sources = {}
        self.cells = {}       # (ゴシック, 左空き比, 右空き比, 半角枠) -> {字: (ずれ, 送り)}
        self.places = {}      # Item -> (組, 横の拡大率(ドット/em))
        self.warned = set()

    def source(self, gothic):
        if gothic not in self.sources:
            self.sources[gothic] = truetype.Source(*self.paths[gothic])
        return self.sources[gothic]

    def add(self, item):
        gothic = item.gothic
        natural = self.source(gothic).width(item.char)
        if natural is None:
            # 選んだ書体にない字は、もう一方の書体で出す
            if self.source(not gothic).width(item.char) is not None:
                gothic = not gothic
                natural = self.source(gothic).width(item.char)
            elif item.char not in self.warned:
                self.warned.add(item.char)
                print(f"vprinter: フォントにない字: U+{ord(item.char):04X}", file=sys.stderr)
        natural = natural or HALF_EM
        if unicodedata.east_asian_width(item.char) in "WF":
            nominal = 1
        else:
            nominal = natural if natural > WIDE_GLYPH_EM else HALF_EM
        scale = item.width / nominal
        if natural * scale > item.width:
            scale = item.width / natural
        # 横 2 倍は同じ比になるので、比で組を分ける
        key = (gothic, round(item.left / item.width, 4), round(item.right / item.width, 4))
        shift = (item.left + (item.width - natural * scale) / 2) / scale
        advance = (item.left + item.width + item.right) / scale
        self.cells.setdefault(key, {})[item.char] = (shift, advance)
        self.places[item] = (key, scale)

    def embed(self, pdf, directory):
        """組ごとのフォントを pdf に加え、組 -> 名前 を返す。"""
        names = {}
        for number, (key, cells) in enumerate(self.cells.items()):
            names[key] = name = f"f{number}"
            path = Path(directory) / f"{name}.ttf"
            truetype.build(self.source(key[0]), cells, path, name)
            pdf.add_font(name, fname=str(path))
        return names

    def close(self):
        for source in self.sources.values():
            source.close()


class _Page:
    def __init__(self, pdf, paper, fonts, names):
        self.pdf = pdf
        self.fonts = fonts
        self.places = fonts.places
        self.names = names
        width_mm = PAPER_MM[paper][0]
        self.origin_x = (width_mm * POINTS_PER_MM - PAGE_WIDTH * PT) / 2
        self.origin_y = TOP_MARGIN_MM * POINTS_PER_MM

    def x(self, dots):
        return self.origin_x + dots * PT

    def y(self, dots):
        """PDF 座標(下が原点)。"""
        return self.pdf.h - (self.origin_y + dots * PT)

    def rect(self, x, y, width, height):
        self.pdf._out(f"{self.x(x):.3f} {self.y(y + height):.3f} "
                      f"{width * PT:.3f} {height * PT:.3f} re f")

    def item(self, item, color):
        pdf = self.pdf
        rgb = _rgb(color)
        pdf._out(f"q {rgb} rg {rgb} RG")
        if item.underline:
            top = item.y if item.vertical else item.y + item.height - 1
            self.rect(item.x, top, item.left + item.width + item.right, 1)
        x = item.x + item.left
        y = item.y
        if item.turn:
            matrix = _turn_matrix(item.turn, self.x(x), self.y(y),
                                  item.width * PT, item.height * PT)
            pdf._out(" ".join(f"{value:.5f}" for value in matrix) + " cm")
        if item.bitmap:
            self.bitmap(item, x, y)
            if item.strong:
                self.bitmap(item, x + 1, y)
        elif item.char and item.char != " ":
            self.glyph(item, x, y)
        pdf._out("Q")

    def bitmap(self, item, x, y):
        dot_width = item.width / len(item.bitmap)
        dot_height = item.height / item.rows
        for i, column in enumerate(item.bitmap):
            row = 0
            while row < item.rows:
                if not column >> (item.rows - 1 - row) & 1:
                    row += 1
                    continue
                end = row
                while end < item.rows and column >> (item.rows - 1 - end) & 1:
                    end += 1
                self.rect(x + i * dot_width, y + row * dot_height,
                          dot_width, (end - row) * dot_height)
                row = end

    def glyph(self, item, x, y):
        pdf = self.pdf
        key, scale = self.places[item]
        family = self.names[key]
        height = item.height * PT
        left = self.x(x - item.left)      # 左の空きは字形に含めてある
        baseline = self.y(y) - BASELINE * height
        matrix = (scale * PT / FONT_SIZE, height / FONT_SIZE)
        outline = item.style in (1, 3)
        if item.style in (2, 3):
            # 影は抽出する文字列に含めないので、文字でなく図形で描く
            offset = SHADOW_DOTS * PT
            self.shadow(key, scale, item, self.x(x - item.left) + offset, baseline - offset)
        if outline:
            self.text(family, item.char, matrix, left, baseline, STROKE, OUTLINE_PT)
        elif item.strong:
            self.text(family, item.char, matrix, left, baseline, FILL_STROKE, PT)
        else:
            self.text(family, item.char, matrix, left, baseline, FILL, 0)

    def shadow(self, key, scale, item, x, y):
        source = self.fonts.source(key[0])
        shift = self.fonts.cells[key][item.char][0]
        path = source.path(item.char)
        if path:
            a = scale * PT / source.units
            d = item.height * PT / source.units
            self.pdf._out(f"q {a:.6f} 0 0 {d:.6f} {x + shift * scale * PT:.3f} {y:.3f} cm "
                          f"{path} f Q")

    def text(self, family, char, matrix, x, y, mode, line_width):
        pdf = self.pdf
        a, d = matrix
        options = {}
        if mode != FILL:
            options = {"text_mode": mode, "line_width": line_width / ((a + d) / 2)}
        with pdf.local_context(**options):
            pdf.set_font(family, size=FONT_SIZE)
            pdf._out(f"q {a:.5f} 0 0 {d:.5f} {x:.3f} {y:.3f} cm")
            pdf.text(0, pdf.h, char)
            pdf._out("Q")

def render(pages, paper, fonts):
    """pages: Layout.take_pages() の結果。fonts: ((明朝のパス, 番号), (ゴシックのパス, 番号))。"""
    pdf = FPDF(unit="pt", format=tuple(mm * POINTS_PER_MM for mm in PAPER_MM[paper]))
    pdf.set_auto_page_break(False)
    used = _Fonts(fonts)
    try:
        with tempfile.TemporaryDirectory() as directory:
            for items in pages:
                for item, _ in items:
                    if item.char and item.char != " ":
                        used.add(item)
            names = used.embed(pdf, directory)
            for items in pages:
                pdf.add_page()
                page = _Page(pdf, paper, used, names)
                with pdf.local_context(blend_mode="Multiply"):
                    for item, color in items:
                        page.item(item, color)
            return bytes(pdf.output())
    finally:
        used.close()
