"""CZ-8PC4 の制御コードの解釈。動作の基準は XEiJ の PrinterPort.java。"""

import sys

import charset
from page import COLOR_BLACK, LINE_1_6, LINE_1_8, PAGE_WIDTH, Item, Layout

BS, HT, LF, VT, FF, CR, SO, SI = 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F
POS, DC1, DC3, DC4, CAN, SUB, ESC, FS = 0x10, 0x11, 0x13, 0x14, 0x18, 0x1A, 0x1B, 0x1C
CONTROLS = frozenset((BS, HT, LF, VT, FF, CR, SO, SI, POS, DC1, DC3, DC4, CAN, SUB, ESC, FS))

PICA, ELITE, SMALL = 0, 1, 2
ANK_WIDTH = {PICA: 36, ELITE: 30, SMALL: 18}
ANK_ADVANCE = {PICA: 36, ELITE: 30, SMALL: 21}
ANK_HEIGHT = 46
SCRIPT_WIDTH, SCRIPT_HEIGHT, SUBSCRIPT_DROP = 28, 32, 14
FULL_WIDTH, HALF_WIDTH, KANJI_HEIGHT = 48, 24, 48

COLOR_YELLOW, COLOR_MAGENTA, COLOR_CYAN = 6, 5, 3
NEXT_COLOR = {COLOR_YELLOW: COLOR_MAGENTA, COLOR_MAGENTA: COLOR_CYAN, COLOR_CYAN: COLOR_YELLOW}

GETA = "〓"
# 1 バイトごとの終端を持つコマンドの上限。超えたら打ち切る。
MAX_TERMINATED = 1024

# 縦書きでの全角文字(JIS)の扱い。XEiJ の prnPrintCharacter による。ここにない字は左に回転する。
_PUNCTUATION = range(0x2122, 0x2124)       # 右上へ移して回転
_FLIPPED = (0x213C, 0x2141)                # 長音と波ダッシュは上下反転
_SMALL_KANA = frozenset(                   # 小書き仮名は少し右上へ移して回転
    row << 8 | cell
    for row in (0x24, 0x25)
    for cell in (0x21, 0x23, 0x25, 0x27, 0x29, 0x43, 0x63, 0x65, 0x67, 0x6E)) | {0x2575, 0x2576}
_UPRIGHT = tuple((lo, hi) for lo, hi in (
    (0x2126, 0x2128), (0x2131, 0x2132), (0x213D, 0x213E), (0x2142, 0x2145),
    (0x214A, 0x215B), (0x215D, 0x215D), (0x2161, 0x2166), (0x222A, 0x222D), (0x2821, 0x2840)))


def _decimal(data):
    value = 0
    for b in data:
        value = value * 10 + (b & 15)
    return value


def _columns(numbers):
    """ "8,16,24" 形式。用紙の幅を超える列があれば、そこで打ち切る。"""
    result = []
    for part in bytes(numbers).split(b","):
        value = digits = 0
        for b in part:
            if not 0x30 <= b <= 0x39 or value > PAGE_WIDTH:
                break
            value = value * 10 + b - 0x30
            digits += 1
        if not digits or value > PAGE_WIDTH:
            break
        result.append(value)
        if digits != len(part):
            break
    return result


def _bitmap(data, bytes_per_column):
    return tuple(int.from_bytes(bytes(data[i:i + bytes_per_column]), "big")
                 for i in range(0, len(data), bytes_per_column))


def _warn_stderr(message):
    print(f"vprinter: {message}", file=sys.stderr)


class Printer:
    def __init__(self, paper="a4", warn=_warn_stderr):
        self.layout = Layout(paper)
        self._warn = warn
        self._warned = set()
        self._reset_modes()
        self._start_parser()

    # ---- 入力 ----

    def feed(self, data):
        for byte in data:
            self._parser.send(byte)

    def abort_partial(self):
        """途中のコマンドと文字を捨てる。"""
        if self.pending:
            self._warn("途中で終わったコマンドを捨てました")
            self._start_parser()

    def take_pages(self):
        return self.layout.take_pages()

    def _start_parser(self):
        self.pending = False
        self._parser = self._parse()
        next(self._parser)

    def _once(self, message):
        if message not in self._warned:
            self._warned.add(message)
            self._warn(message)

    # ---- 状態 ----

    def _reset_modes(self):
        self.kanji = False
        self.hiragana = False
        self.pitch = PICA
        self.script = 0
        self.strong = False
        self.underline = False
        self.style = 0
        self.vertical = False
        self.full_space = (2, 6)
        self.half_space = (0, 4)
        self.hdouble = False
        self.vdouble = False
        self.kanji_hdouble = False
        self.color_mode = False
        self.color = COLOR_BLACK
        self.ank_font = 0
        self.kanji_font = 0
        self.gaiji = {}

    def _char_width(self):
        """BS、POS、余白、タブの単位。"""
        if self.kanji:
            left, right = self.half_space
            return (left + HALF_WIDTH + right) * (2 if self.hdouble or self.kanji_hdouble else 1)
        return ANK_ADVANCE[self.pitch] * (2 if self.hdouble else 1)

    # ---- 印字 ----

    def _put(self, left, width, right, height, drop=0, **attrs):
        h = 2 if self.hdouble or (self.kanji and self.kanji_hdouble) else 1
        v = 2 if self.vdouble else 1
        left, width, right, height, drop = left * h, width * h, right * h, height * v, drop * v
        layout = self.layout
        advance = left + width + right
        layout.fit(advance, height + drop)
        blank = attrs.get("char") == " " or not (attrs.get("char") or any(attrs.get("bitmap", ())))
        if not blank or self.underline:
            layout.add(Item(layout.x, layout.y + drop, left, width, right, height,
                            strong=self.strong, underline=self.underline, style=self.style,
                            **attrs), self.color)
        layout.x += advance

    def _print_ank(self, code):
        if self.kanji:
            left, right = self.half_space
            self._put(left, HALF_WIDTH, right, KANJI_HEIGHT,
                      char=charset.ank(code), gothic=bool(self.ank_font))
            return
        char = charset.ank(code, self.hiragana)
        if self.script:
            drop = SUBSCRIPT_DROP if self.script == 2 else 0
            self._put(0, SCRIPT_WIDTH, 0, SCRIPT_HEIGHT, drop, char=char,
                      gothic=bool(self.ank_font))
        else:
            width = ANK_WIDTH[self.pitch]
            self._put(0, width, ANK_ADVANCE[self.pitch] - width, ANK_HEIGHT,
                      char=char, gothic=bool(self.ank_font))

    def _print_kanji(self, high, low):
        left, right = self.full_space
        jis = charset.sjis_to_jis(high, low) or (high, low)
        attrs = {"gothic": bool(self.kanji_font), "vertical": self.vertical}
        if charset.is_gaiji(*jis):
            bitmap = self.gaiji.get(jis)
            if bitmap:
                attrs.update(bitmap=bitmap[0], rows=bitmap[1])
            else:
                attrs["char"] = GETA
        else:
            char = charset.jis_to_char(*jis)
            if char is None:
                self._once(f"対応する文字がないコード: {high:02x}{low:02x}")
                char = GETA
            elif char == "\u3000":
                char = " "
            attrs["char"] = char
        if self.vertical:
            code = jis[0] << 8 | jis[1]
            if code in _PUNCTUATION:
                attrs["turn"] = "punct"
            elif code in _FLIPPED:
                attrs["turn"] = "flip"
            elif code in _SMALL_KANA:
                attrs["turn"] = "small"
            elif not any(lo <= code <= hi for lo, hi in _UPRIGHT):
                attrs["turn"] = "ccw"
        self._put(left, FULL_WIDTH, right, KANJI_HEIGHT, **attrs)

    def _character(self, first, second=None):
        if second is None:
            if first:
                self._print_ank(first)
        elif first:
            self._print_kanji(first, second)
        elif second:
            self._print_ank(second)

    # ---- ビットイメージ ----

    def _image(self, columns, rows, scale_x, scale_y):
        layout = self.layout
        if self.hdouble:
            scale_x *= 2
        if self.vdouble:
            scale_y *= 2
        count = min(len(columns), max(0, int((layout.right - layout.x) // scale_x)))
        visible = min(rows, max(0, int((layout.bottom - layout.y) // scale_y)))
        if count and visible:
            clipped = tuple(c >> (rows - visible) for c in columns[:count])
            if any(clipped):
                layout.add(Item(layout.x, layout.y, 0, count * scale_x, 0, visible * scale_y,
                                bitmap=clipped, rows=visible), self.color)
        layout.x += count * scale_x

    def _adjust_line_height(self, rows):
        layout = self.layout
        if rows == 8:
            if layout.line_height in (LINE_1_8, 48):
                layout.line_height = 36
            elif layout.line_height == 3:
                self._once("改行幅 1/120 インチの 8 ドットイメージには対応していません")
        elif layout.line_height == LINE_1_8:
            layout.line_height = 47 if rows == 48 else 48

    def _bit_image(self, data, rows):
        self._adjust_line_height(rows)
        if rows == 8:
            scale_x = 4.5 if self.pitch == PICA else 3
            scale_y = 4.5
        else:
            scale_x = scale_y = {16: 3, 24: 2, 48: 1}[rows]
        self._image(_bitmap(data, rows // 8), rows, scale_x, scale_y)

    def _define_gaiji(self, code, data, rows):
        if charset.is_gaiji(*code):
            self.gaiji[code] = (_bitmap(data, rows // 8), rows)

    # ---- 解釈 ----

    def _read(self, count):
        data = bytearray()
        for _ in range(count):
            data.append((yield))
        return data

    def _read_until(self, end):
        data = bytearray()
        while len(data) < MAX_TERMINATED:
            byte = yield
            if byte == end:
                break
            data.append(byte)
        return data

    def _parse(self):
        while True:
            self.pending = False
            byte = yield
            self.pending = True
            if byte in CONTROLS:
                yield from self._control(byte)
            elif self.kanji:
                second = yield
                self._character(byte, second)
            else:
                self._character(byte)

    def _control(self, code):
        layout = self.layout
        if code == BS:
            layout.backspace(self._char_width())
        elif code == HT:
            layout.htab()
        elif code == LF:
            self._line_feed(1)
        elif code == VT:
            layout.vtab((yield) & 15)
        elif code == FF:
            layout.form_feed()
        elif code == CR:
            layout.carriage_return()
            if self.color_mode:
                self.color = NEXT_COLOR[self.color]
        elif code == SO:
            self.hdouble = True
        elif code == SI:
            self.hdouble = False
        elif code == POS:
            n = _decimal((yield from self._read(3)))
            layout.move_to(layout.left + self._char_width() * n)
        elif code == DC4:
            layout.set_vtabs((yield from self._read_until(ord("?"))))
        elif code == SUB:
            self._sub((yield))
        elif code == ESC:
            yield from self._escape((yield))
        elif code == FS:
            yield from self._file_separator((yield))
        # DC1, DC3, CAN は何もしない

    def _line_feed(self, count):
        self.layout.feed_lines(count, self.vdouble)
        if self.color_mode:
            self.color_mode = False
            self.color = COLOR_BLACK

    def _unknown(self, *prefix):
        self._once("未知のコマンド: " + " ".join(f"{b:02x}" for b in prefix))

    def _sub(self, code):
        if code == FF:
            self.layout.eject()
        elif code == SUB:
            self.layout.erase()
        elif code == ord("V"):
            self.vdouble = True
        elif code == ord("W"):
            self.vdouble = False
        else:
            self._unknown(SUB, code)

    def _escape(self, code):
        layout = self.layout
        command = chr(code)
        if code <= 0x06:
            layout.move_by(code)
        elif code == VT:
            self._line_feed(_decimal((yield from self._read(2))))
        elif code == POS:
            layout.move_to(layout.left + 2 * _decimal((yield from self._read(4))))
        elif code == 0x19:
            self.color_mode = True
            self.color = COLOR_YELLOW
        elif command == "!":
            self.strong = True
        elif command == '"':
            self.strong = False
        elif command == "$":
            self.hiragana = False
        elif command == "&":
            self.hiragana = True
        elif command == "%":
            yield from self._percent((yield))
        elif command == "(":
            columns = _columns((yield from self._read_until(ord("."))))
            layout.set_htabs(columns, self._char_width())
        elif command == ")":
            columns = _columns((yield from self._read_until(ord("."))))
            layout.clear_htabs(columns, self._char_width())
        elif command in "*+":
            high, low = yield from self._read(2)
            rows = 16 if command == "*" else 24
            data = yield from self._read(rows * rows // 8)
            self._define_gaiji((high, low), data, rows)
        elif command == "/":
            n = _decimal((yield from self._read(3)))
            layout.set_right_margin(self._char_width() * n)
        elif command == "2":
            layout.clear_htabs()
        elif command == "5":
            layout.start_page_here()
        elif command in "68":
            height = LINE_1_6 if command == "6" else LINE_1_8
            layout.line_height = layout.default_line_height = height
        elif command == "C":
            layout.set_bottom_margin(_decimal((yield from self._read(2))))
        elif command == "E":
            self.pitch = ELITE
        elif command == "F":
            layout.set_page_length(_decimal((yield from self._read(2))))
        elif command in "HP":
            self.kanji = False
        elif command == "I":
            count = _decimal((yield from self._read(4)))
            self._bit_image((yield from self._read(2 * count)), 16)
        elif command == "J":
            count = int.from_bytes((yield from self._read(2)), "big")
            self._bit_image((yield from self._read(3 * count)), 24)
        elif command == "K":
            self.kanji = True
        elif command == "L":
            n = _decimal((yield from self._read(3)))
            layout.set_left_margin(self._char_width() * n)
        elif command == "M":
            count = int.from_bytes((yield from self._read(2)), "big")
            self._bit_image((yield from self._read(6 * count)), 48)
        elif command == "N":
            data = yield from self._read(4)
            if data[3] >= 0x20:
                for _ in range(_decimal(data[:3])):
                    self._print_ank(data[3])
        elif command == "Q":
            self.pitch = SMALL
        elif command == "R":
            self.pitch = PICA
        elif command == "U":
            self.hdouble = True
        elif command == "V":
            data = yield from self._read(5)
            self._bit_image(data[4:] * _decimal(data[:4]), 8)
        elif command == "W":
            data = yield from self._read(6)
            self._bit_image(data[4:] * _decimal(data[:4]), 16)
        elif command == "X":
            self.underline = True
        elif command == "Y":
            self.underline = False
        elif command == "\\":
            data = yield from self._read(2)
            layout.move_by(int.from_bytes(data, "little", signed=True))
        elif command == "c":
            argument = yield
            if argument == ord("1"):
                layout.eject()
                layout.reset_settings()
                self._reset_modes()
            else:
                self._unknown(ESC, code, argument)
        elif command == "k":
            argument = yield
            if argument <= 1:
                self.ank_font = argument
        elif command == "p":
            argument = yield
            if argument not in b"01":
                self._unknown(ESC, code, argument)
        elif command == "q":
            argument = yield
            if argument <= 3:
                self.style = argument
        elif command == "s":
            argument = yield
            if argument in b"012":
                self.script = argument - ord("0")
            else:
                self._unknown(ESC, code, argument)
        else:
            self._unknown(ESC, code)

    def _percent(self, code):
        if code == ord("2"):
            count = int.from_bytes((yield from self._read(2)), "big")
            self._bit_image((yield from self._read(count)), 8)
        elif code == ord("9"):
            n = yield
            if n == 0:
                self.layout.line_height = self.layout.default_line_height
            elif n <= 127:
                self.layout.line_height = 3 * n
        else:
            self._unknown(ESC, ord("%"), code)

    def _file_separator(self, code):
        command = chr(code)
        if command == "J":
            self.vertical = True
        elif command == "K":
            self.vertical = False
        elif command == "S":
            self.full_space = tuple((yield from self._read(2)))
        elif command == "T":
            self.half_space = tuple((yield from self._read(2)))
        elif command == "k":
            argument = yield
            if argument <= 1:
                self.kanji_font = argument
        elif command == "p":
            self.kanji_hdouble = True
        elif command == "q":
            self.kanji_hdouble = False
        else:
            self._unknown(FS, code)
