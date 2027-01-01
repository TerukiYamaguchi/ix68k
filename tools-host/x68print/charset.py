"""文字コードと Unicode の対応。ANK の配置は CZ-8PC4(XEiJ の FontPage.Prn)による。"""

_BLOCKS = "▁▂▃▄▅▆▇█▏▎▍▌▋▊▉╱"
_LINES = "─│┴┬┤├┼┐┘└┌╮╰╯╭╲"
_KATAKANA = ("\u3000｡｢｣､･ｦｧｨｩｪｫｬｭｮｯｰｱｲｳｴｵｶｷｸｹｺｻｼｽｾｿ"
             "ﾀﾁﾂﾃﾄﾅﾆﾇﾈﾉﾊﾋﾌﾍﾎﾏﾐﾑﾒﾓﾔﾕﾖﾗﾘﾙﾚﾛﾜﾝﾞﾟ")
_HIRAGANA = ("\u3000。「」、・をぁぃぅぇぉゃゅょっーあいうえおかきくけこさしすせそ"
             "たちつてとなにぬねのはひふへほまみむめもやゆよらりるれろわん゛゜")
_SYMBOLS = "●○♠♥♦♣◢◣╳▘▖▝▗▞▚□"
_KANJI_ANK = "▓土金木水火月日時分秒年円人生〒"

_ASCII = {code: chr(code) for code in range(0x20, 0x7F)}
_ASCII.update({0x5C: "¥", 0x7E: "¯", 0x7F: "π"})


def _table(kana):
    table = dict(_ASCII)
    for base, chars in ((0x80, _BLOCKS), (0x90, _LINES), (0xA0, kana),
                        (0xE0, _SYMBOLS), (0xF0, _KANJI_ANK)):
        table.update({base + i: c for i, c in enumerate(chars) if c != "\u3000"})
    return table


ANK_KATAKANA = _table(_KATAKANA)
ANK_HIRAGANA = _table(_HIRAGANA)


def ank(code, hiragana=False):
    """1 バイト文字。字のないコードは空白。"""
    return (ANK_HIRAGANA if hiragana else ANK_KATAKANA).get(code, " ")


def sjis_to_jis(high, low):
    """Shift_JIS なら JIS の 2 バイトを返す。違えば None。"""
    if not ((0x81 <= high <= 0x9F or 0xE0 <= high <= 0xEF)
            and (0x40 <= low <= 0x7E or 0x80 <= low <= 0xFC)):
        return None
    row = (high - (0x81 if high <= 0x9F else 0xC1)) * 2 + 0x21
    if low >= 0x9F:
        return row + 1, low - 0x9F + 0x21
    return row, low - (0x40 if low <= 0x7E else 0x41) + 0x21


def jis_to_char(high, low):
    """CZ-8PC4 が持つ区の JIS を Unicode にする。対応がなければ None。"""
    if not (0x21 <= low <= 0x7E and (0x21 <= high <= 0x28 or 0x30 <= high <= 0x74)):
        return None
    try:
        return bytes((high | 0x80, low | 0x80)).decode("euc_jp")
    except UnicodeDecodeError:
        return None


def is_gaiji(high, low):
    return (high == 0x76 and 0x21 <= low <= 0x7E) or (high == 0x77 and 0x21 <= low <= 0x26)
