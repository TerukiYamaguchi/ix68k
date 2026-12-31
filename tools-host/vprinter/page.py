"""ページモデル: 印字位置、余白、改ページ、重ね打ち。単位はドット(1/360 インチ)。"""

from dataclasses import dataclass

DOTS_PER_INCH = 360
PAGE_WIDTH = 8 * DOTS_PER_INCH
# 印字範囲の高さ。A4 の長辺・短辺から上下 11mm を除く。
PAGE_HEIGHTS = {"a4": 3898, "a4-landscape": 2342}

LINE_1_6 = 60
LINE_1_8 = 45
DEFAULT_TAB_STEP = 288
MAX_HTABS = 16
MAX_VTABS = 128
FORM_UNIT = DOTS_PER_INCH // 2   # ESC F の単位
MAX_MOVE = 1440
PAGE_LENGTH_UNIT = DOTS_PER_INCH  # 給紙時のページ長はこの単位に切り上げる

COLOR_BLACK = 0   # 3 ビットの色。重ね打ちは AND で合成する


@dataclass(frozen=True)
class Item:
    """紙に打った 1 個の字または画像。color 以外が同じ重ね打ちは 1 個にまとめる。"""
    x: float
    y: float
    left: float            # セル左端から字までの空き
    width: float           # 字(画像)の幅
    right: float           # 字の右の空き
    height: float
    char: str = ""
    bitmap: tuple = ()     # 画像の場合、列ごとの整数(上が最上位ビット)
    rows: int = 0          # 画像の 1 列のビット数
    gothic: bool = False
    strong: bool = False
    underline: bool = False
    style: int = 0         # 0=標準 1=袋 2=影 3=袋影
    vertical: bool = False
    turn: str = ""         # "" / "ccw"(左 90 度) / "punct"(句読点を右上へ)


class Layout:
    def __init__(self, paper="a4"):
        self.height = PAGE_HEIGHTS[paper]
        self.initial_length = -(-self.height // PAGE_LENGTH_UNIT) * PAGE_LENGTH_UNIT
        self.sheets = [{}]
        self.reset_settings()

    # ---- 状態 ----

    def reset_settings(self):
        self.left = 0
        self.right = PAGE_WIDTH
        self.page_length = self.initial_length
        self.bottom_margin = 0
        self.line_height = LINE_1_6
        self.default_line_height = LINE_1_6
        self.htabs = [DEFAULT_TAB_STEP * (k + 1) for k in range(MAX_HTABS)]
        self.vtabs = [0] * MAX_VTABS
        self._home()

    def _home(self):
        self.page_start = 0
        self.x = self.left
        self.y = 0
        self.line = 0

    @property
    def sheet(self):
        return self.sheets[-1]

    @property
    def bottom(self):
        return min(self.page_start + self.page_length - self.bottom_margin, self.height)

    def _new_sheet(self):
        """次の用紙を給紙する。ページ長は初期値に戻り、下余白は残る。"""
        self.sheets.append({})
        self.page_length = self.initial_length

    def eject(self):
        self._new_sheet()
        self._home()

    def erase(self):
        self.sheet.clear()
        self.page_length = self.initial_length
        self._home()

    def take_pages(self):
        """印字のある用紙を取り出し、次の用紙の左上に移る。"""
        pages = [list(s.items()) for s in self.sheets if s]
        self.sheets = []
        self._new_sheet()
        self._home()
        return pages

    # ---- 紙送り ----

    def form_feed(self):
        self.page_start += self.page_length
        if self.page_start >= self.height:
            self._new_sheet()
            self.page_start = 0
        self.x = self.left
        self.y = self.page_start
        self.line = 0

    def feed_lines(self, count, double=False):
        if double:
            count *= 2
        self.y += self.line_height * count
        self.line += count
        if self.y >= self.bottom:
            self.form_feed()

    def carriage_return(self):
        self.x = self.left

    # ---- 印字 ----

    def fit(self, advance, height):
        """advance と height の字が入る位置へ移る。"""
        if self.left < self.x and self.x + advance > self.right:
            self.x = self.left
            self.y += self.line_height
            self.line += 1
        if self.page_start < self.y and self.y + height > self.bottom:
            self.form_feed()

    def add(self, item, color):
        self.sheet[item] = self.sheet.get(item, 7) & color

    # ---- 位置 ----

    def backspace(self, width):
        self.x = max(self.left, self.x - width)

    def htab(self):
        for stop in self.htabs:
            if stop > self.x:
                self.x = min(stop, self.right - 1)
                return

    def move_to(self, x):
        if x < self.right:
            self.x = x

    def move_by(self, dots):
        if -MAX_MOVE <= dots <= MAX_MOVE and self.left <= self.x + 2 * dots < self.right:
            self.x += 2 * dots

    # ---- 余白・タブ・ページ長 ----

    def set_left_margin(self, x):
        if x < self.right:
            self.left = x
            self.x = max(self.x, x)
            self.htabs = []

    def set_right_margin(self, x):
        if x > self.left:
            self.right = x
            self.htabs = []

    def set_htabs(self, columns, width):
        stops = []
        for column in columns[:MAX_HTABS]:
            x = self.left + width * column
            if x <= (stops[-1] if stops else self.left):
                break
            stops.append(x)
        self.htabs = stops

    def clear_htabs(self, columns=None, width=0):
        if columns is None:
            self.htabs = []
            return
        removed = {self.left + width * c for c in columns}
        self.htabs = [s for s in self.htabs if s not in removed]

    def set_vtabs(self, rows):
        """rows: 1 行 1 バイトの並び。"""
        self.start_page_here()
        self.vtabs = [0] * MAX_VTABS
        previous = 0
        for line, code in enumerate(rows[:MAX_VTABS]):
            if code == ord("0"):
                continue
            if not ord("1") <= code <= ord("<") or code <= previous:
                break
            self.vtabs[line] = code - ord("0")
            previous = code

    def vtab(self, channel):
        for line in range(max(self.line, 0), MAX_VTABS):
            if self.vtabs[line] == channel:
                distance = line - self.line
                self.x = self.left
                self.y += self.line_height * distance
                self.line = line
                if self.y >= self.bottom:
                    self.form_feed()
                return

    def start_page_here(self):
        self.page_start = self.y
        self.x = self.left
        self.line = 0

    def set_page_length(self, units):
        self.start_page_here()
        if 1 <= units <= 99:
            self.page_length = FORM_UNIT * units
            self.bottom_margin = 0

    def set_bottom_margin(self, lines):
        margin = self.line_height * lines
        if 0 <= lines <= 99 and margin < self.page_length:
            self.bottom_margin = margin
            self.vtabs = [0] * MAX_VTABS
            if self.y >= self.bottom:
                self.form_feed()
