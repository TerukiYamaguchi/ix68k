"""埋め込むフォントを作る。

字形の送り幅を印字の送りに合わせた TrueType を、使う字だけで作る。こうすると字の枠が隙間なく
並び、抽出した文字列に余分な空白が入らない。CFF 形式のまま埋め込むと macOS の PDFKit
(プレビュー)で抽出と検索ができないので、形式も TrueType にする。
"""

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.basePen import BasePen
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont

MAX_ERROR = 1.0      # 曲線の近似誤差(フォントの単位)
NOTDEF = ".notdef"

BASELINE = 0.86          # 字の枠の上端からベースラインまで(枠の高さ比)
CELL_EM = 0.5            # 自作する字形の幅

def _lower(eighths):
    return ((0, 1 - eighths / 8, 1, 1),)


def _left(eighths):
    return ((0, 0, eighths / 8, 1),)


GETA = "\u3013"

# 日本語フォントにないことがある ANK の図形と、欠けた字の代わりの 〓。枠に対する (左, 上, 右, 下) の矩形で描く
_UL, _UR = (0, 0, .5, .5), (.5, 0, 1, .5)
_LL, _LR = (0, .5, .5, 1), (.5, .5, 1, 1)
_SHADE_STEPS = 8
BLOCKS = {
    **{chr(0x2580 + n): _lower(n) for n in range(1, 9)},          # ▁〜█
    **{chr(0x2590 - n): _left(n) for n in range(1, 8)},           # ▏〜▉
    GETA: ((.1, .25, .9, .4), (.1, .55, .9, .7)),
    "\u2598": (_UL,), "\u2596": (_LL,), "\u259d": (_UR,), "\u2597": (_LR,),
    "\u259e": (_UR, _LL), "\u259a": (_UL, _LR),
    # 濃い網掛け: 4 マスのうち 3 マスを塗る
    "\u2593": tuple((x / _SHADE_STEPS, y / _SHADE_STEPS,
                     (x + 1) / _SHADE_STEPS, (y + 1) / _SHADE_STEPS)
                    for x in range(_SHADE_STEPS) for y in range(_SHADE_STEPS)
                    if not (x % 2 and y % 2)),
}


class _PdfPath(BasePen):
    """字形を PDF のパス演算子にする。"""

    def __init__(self, glyphs):
        super().__init__(glyphs)
        self.commands = []

    def _add(self, operator, *points):
        self.commands.append(" ".join(f"{x:.1f} {y:.1f}" for x, y in points) + " " + operator)

    def _moveTo(self, point):
        self._add("m", point)

    def _lineTo(self, point):
        self._add("l", point)

    def _curveToOne(self, first, second, end):
        self._add("c", first, second, end)

    def _closePath(self):
        self.commands.append("h")


class Source:
    """ホストのフォント 1 個。"""

    def __init__(self, path, number):
        self.font = TTFont(path, fontNumber=number, lazy=True)
        self.cmap = self.font.getBestCmap()
        self.glyphs = self.font.getGlyphSet()
        self.units = self.font["head"].unitsPerEm
        # TrueType の曲線は向きが合っている。CFF は逆にする
        self.reverse = "glyf" not in self.font

    def width(self, char):
        """字形の送り幅(em)。字がなければ None。"""
        name = self.cmap.get(ord(char))
        if name is None:
            return CELL_EM if char in BLOCKS else None
        return self.font["hmtx"][name][0] / self.units

    def draw(self, char, pen):
        """字形を pen に描く。フォントになければ自作の図形、図形もなければ 〓。"""
        if ord(char) in self.cmap:
            recording = DecomposingRecordingPen(self.glyphs)
            self.glyphs[self.cmap[ord(char)]].draw(recording)
            recording.replay(Cu2QuPen(pen, MAX_ERROR, reverse_direction=self.reverse))
            return
        for left, top, right, bottom in BLOCKS.get(char, BLOCKS[GETA]):
            x0, x1 = (round(v * CELL_EM * self.units) for v in (left, right))
            y0, y1 = (round((BASELINE - v) * self.units) for v in (bottom, top))
            pen.moveTo((x0, y0))
            for point in ((x0, y1), (x1, y1), (x1, y0)):
                pen.lineTo(point)
            pen.closePath()

    def path(self, char):
        """字形のパス(フォントの単位)。"""
        pen = _PdfPath(self.glyphs)
        self.draw(char, pen)
        return " ".join(pen.commands)

    def close(self):
        self.font.close()


def build(source, cells, output, family):
    """cells: {字: (左へのずれ em, 送り em)}。output に TrueType を書く。"""
    names, cmap, glyphs, metrics = [NOTDEF], {}, {NOTDEF: TTGlyphPen(None).glyph()}, {}
    metrics[NOTDEF] = (source.units // 2, 0)
    for char, (shift, advance) in sorted(cells.items()):
        name = f"u{ord(char):05X}"
        pen = TTGlyphPen(None)
        source.draw(char, TransformPen(pen, (1, 0, 0, 1, round(shift * source.units), 0)))
        names.append(name)
        cmap[ord(char)] = name
        glyphs[name] = pen.glyph()
    builder = FontBuilder(source.units, isTTF=True)
    builder.setupGlyphOrder(names)
    builder.setupCharacterMap(cmap)
    builder.setupGlyf(glyphs)
    glyf = builder.font["glyf"]
    for name, (_, advance) in zip(names[1:], (cells[c] for c in sorted(cells))):
        glyphs[name].recalcBounds(glyf)
        metrics[name] = (round(advance * source.units), getattr(glyphs[name], "xMin", 0))
    builder.setupHorizontalMetrics(metrics)
    hhea = source.font["hhea"]
    builder.setupHorizontalHeader(ascent=hhea.ascent, descent=hhea.descent)
    builder.setupNameTable({"familyName": family, "styleName": "Regular"})
    builder.setupOS2(sTypoAscender=hhea.ascent, sTypoDescender=hhea.descent,
                     usWinAscent=hhea.ascent, usWinDescent=abs(hhea.descent))
    builder.setupPost()
    builder.save(output)
