"""ブリッジが使うシリアルポート。macOS / Linux は termios、Windows は Win32 API で開く。

どちらも read(timeout) / write(data) / close() を持つ。外部ライブラリは使わない。
"""

import ctypes
import math
import os
import select
import sys
import time

READ_CHUNK_BYTES = 256
BAUD_RATES = (75, 150, 300, 600, 1200, 2400, 4800, 9600, 19200)
WINDOWS_DEFAULT_BAUD = 9600
XON_CHAR = 0x11
XOFF_CHAR = 0x13
# XOFF を受けたまま XON が来ないと送信が止まるので、期限を設ける
WRITE_TIMEOUT_MS = 10000
BITS_PER_BYTE = 10  # 開始 1 + データ 8 + 停止 1
WRITE_TIMEOUT_MESSAGE = "シリアルポートへ送信できません(期限切れ)"

GENERIC_READ_WRITE = 0x80000000 | 0x40000000
OPEN_EXISTING = 3
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
# DCB のビットフィールド: fBinary, fDtrControl=ENABLE, fOutX(相手の XOFF で送信を止める), fRtsControl=ENABLE
DCB_FLAGS = (1 << 0) | (1 << 4) | (1 << 8) | (1 << 12)
DATA_BITS = 8
NO_PARITY = 0
ONE_STOP_BIT = 0
# ReadIntervalTimeout と Multiplier を最大値にすると、届いた分ですぐ戻り、何も無ければ Constant 後に戻る
MAX_DWORD = 0xFFFFFFFF
WINDOWS_READ_WAIT_MS = 1000


class DCB(ctypes.Structure):
    _fields_ = [
        ("DCBlength", ctypes.c_uint32),
        ("BaudRate", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("wReserved", ctypes.c_uint16),
        ("XonLim", ctypes.c_uint16),
        ("XoffLim", ctypes.c_uint16),
        ("ByteSize", ctypes.c_uint8),
        ("Parity", ctypes.c_uint8),
        ("StopBits", ctypes.c_uint8),
        ("XonChar", ctypes.c_uint8),
        ("XoffChar", ctypes.c_uint8),
        ("ErrorChar", ctypes.c_uint8),
        ("EofChar", ctypes.c_uint8),
        ("EvtChar", ctypes.c_uint8),
        ("wReserved1", ctypes.c_uint16),
    ]


class COMMTIMEOUTS(ctypes.Structure):
    _fields_ = [
        ("ReadIntervalTimeout", ctypes.c_uint32),
        ("ReadTotalTimeoutMultiplier", ctypes.c_uint32),
        ("ReadTotalTimeoutConstant", ctypes.c_uint32),
        ("WriteTotalTimeoutMultiplier", ctypes.c_uint32),
        ("WriteTotalTimeoutConstant", ctypes.c_uint32),
    ]


class PosixPort:
    """PTY スレーブまたはシリアルデバイス。baud が None なら通信速度などを変えない。"""

    def __init__(self, path: str, baud: int | None):
        import termios  # Windows には無い
        import tty

        self.byte_seconds = 0.0 if baud is None else BITS_PER_BYTE / baud
        try:
            self.fd = os.open(path, os.O_RDWR | os.O_NOCTTY)
            tty.setraw(self.fd)
            if baud is not None:
                self._set_line(termios, baud)
        except (OSError, termios.error) as exc:
            raise SystemExit(f"シリアルポートを開けません: {path}: {exc}") from exc

    def _set_line(self, termios, baud: int) -> None:
        attributes = termios.tcgetattr(self.fd)
        attributes[0] |= termios.IXON  # 相手の XOFF で送信を止める
        attributes[2] |= termios.CLOCAL | termios.CREAD
        attributes[2] &= ~(termios.CSTOPB | getattr(termios, "CRTSCTS", 0))
        attributes[4] = attributes[5] = getattr(termios, f"B{baud}")
        termios.tcsetattr(self.fd, termios.TCSANOW, attributes)

    def read(self, timeout: float) -> bytes | None:
        """届いた分を返す。何も無ければ b""、相手が切断していれば None。"""
        readable, _, _ = select.select([self.fd], [], [], timeout)
        if not readable:
            return b""
        try:
            return os.read(self.fd, READ_CHUNK_BYTES) or None
        except OSError:
            return None

    def write(self, data: bytes) -> None:
        deadline = time.monotonic() + WRITE_TIMEOUT_MS / 1000 + len(data) * self.byte_seconds
        os.set_blocking(self.fd, False)  # os.write の中で期限を超えて待たないようにする
        try:
            while data:
                remaining = deadline - time.monotonic()
                if remaining <= 0 or not select.select([], [self.fd], [], remaining)[1]:
                    raise OSError(WRITE_TIMEOUT_MESSAGE)
                try:
                    data = data[os.write(self.fd, data):]
                except BlockingIOError:
                    continue
        finally:
            os.set_blocking(self.fd, True)

    def close(self) -> None:
        os.close(self.fd)


def load_kernel32():
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    handle, dword, pointer = ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p
    kernel32.CreateFileW.restype = handle
    kernel32.CreateFileW.argtypes = [ctypes.c_wchar_p, dword, dword, pointer, dword, dword, handle]
    kernel32.GetCommState.argtypes = [handle, pointer]
    kernel32.SetCommState.argtypes = [handle, pointer]
    kernel32.SetCommTimeouts.argtypes = [handle, pointer]
    kernel32.ReadFile.argtypes = [handle, pointer, dword, pointer, pointer]
    kernel32.WriteFile.argtypes = [handle, ctypes.c_char_p, dword, pointer, pointer]
    kernel32.CloseHandle.argtypes = [handle]
    return kernel32


def windows_error(message: str) -> str:
    """直前の Win32 API のエラー番号を添える。get_last_error は Windows にだけある。"""
    return f"{message}(エラー {getattr(ctypes, 'get_last_error', lambda: 0)()})"


class WindowsPort:
    """Windows の COM ポート。baud が None なら 9600。"""

    def __init__(self, name: str, baud: int | None, kernel32=None):
        self.kernel32 = kernel32 or load_kernel32()
        # COM10 以上は \\.\ を付けないと開けない
        self.handle = self.kernel32.CreateFileW(
            f"\\\\.\\{name}", GENERIC_READ_WRITE, 0, None, OPEN_EXISTING, 0, None
        )
        if self.handle == INVALID_HANDLE_VALUE:
            raise SystemExit(windows_error(f"シリアルポートを開けません: {name}"))
        if not self._configure(baud or WINDOWS_DEFAULT_BAUD):
            message = windows_error(f"シリアルポートを設定できません: {name}")
            self.close()
            raise SystemExit(message)

    def _configure(self, baud: int) -> bool:
        dcb = DCB(DCBlength=ctypes.sizeof(DCB))
        if not self.kernel32.GetCommState(self.handle, ctypes.byref(dcb)):
            return False
        dcb.BaudRate = baud
        dcb.flags = DCB_FLAGS
        dcb.ByteSize, dcb.Parity, dcb.StopBits = DATA_BITS, NO_PARITY, ONE_STOP_BIT
        dcb.XonChar, dcb.XoffChar = XON_CHAR, XOFF_CHAR
        byte_ms = math.ceil(BITS_PER_BYTE * 1000 / baud)
        timeouts = COMMTIMEOUTS(MAX_DWORD, MAX_DWORD, WINDOWS_READ_WAIT_MS, byte_ms, WRITE_TIMEOUT_MS)
        return bool(
            self.kernel32.SetCommState(self.handle, ctypes.byref(dcb))
            and self.kernel32.SetCommTimeouts(self.handle, ctypes.byref(timeouts))
        )

    def read(self, _timeout: float) -> bytes | None:
        """届いた分を返す。待ち時間は開くときに設定した値。失敗したら OSError。"""
        buffer = ctypes.create_string_buffer(READ_CHUNK_BYTES)
        count = ctypes.c_uint32()
        if not self.kernel32.ReadFile(self.handle, buffer, READ_CHUNK_BYTES, ctypes.byref(count), None):
            raise OSError(windows_error("シリアルポートから受信できません"))
        return buffer.raw[: count.value]

    def write(self, data: bytes) -> None:
        count = ctypes.c_uint32()
        while data:
            if not self.kernel32.WriteFile(self.handle, data, len(data), ctypes.byref(count), None):
                raise OSError(windows_error("シリアルポートへ送信できません"))
            if not count.value:  # 期限切れは成功扱いで 0 バイトになる
                raise OSError(WRITE_TIMEOUT_MESSAGE)
            data = data[count.value:]

    def close(self) -> None:
        self.kernel32.CloseHandle(self.handle)


def open_port(path: str, baud: int | None):
    port_class = WindowsPort if sys.platform == "win32" else PosixPort
    return port_class(path, baud)
