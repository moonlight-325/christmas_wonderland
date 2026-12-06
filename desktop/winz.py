"""Windows Z-order 제어 (항상 아래 창).

방식:
 1) SetWindowPos(HWND_BOTTOM, NOACTIVATE) 로 창을 맨 뒤로 보낸다.
 2) WM_WINDOWPOSCHANGING 을 가로채 hwndInsertAfter 를 HWND_BOTTOM 으로 고정한다.
    -> 위젯을 클릭(활성화)해도 일반 창 위로 올라오지 않는다.
 3) 주기적으로 한 번 더 맨 뒤로 보내는 보정 타이머는 MainWidget 쪽에서 실행한다.
항상 위(TOPMOST)는 사용하지 않는다.
"""
import sys

IS_WINDOWS = sys.platform == "win32"

if IS_WINDOWS:
    import ctypes
    from ctypes import wintypes

    HWND_BOTTOM = 1
    SWP_NOSIZE = 0x0001
    SWP_NOMOVE = 0x0002
    SWP_NOZORDER = 0x0004
    SWP_NOACTIVATE = 0x0010
    WM_WINDOWPOSCHANGING = 0x0046

    class WINDOWPOS(ctypes.Structure):
        _fields_ = [
            ("hwnd", wintypes.HWND),
            ("hwndInsertAfter", wintypes.HWND),
            ("x", ctypes.c_int),
            ("y", ctypes.c_int),
            ("cx", ctypes.c_int),
            ("cy", ctypes.c_int),
            ("flags", wintypes.UINT),
        ]

    _user32 = ctypes.windll.user32
    _user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                     ctypes.c_int, ctypes.c_int, wintypes.UINT]
    _user32.SetWindowPos.restype = wintypes.BOOL


def send_to_bottom(widget) -> bool:
    if not IS_WINDOWS:
        return False
    try:
        hwnd = int(widget.winId())
        return bool(_user32.SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE))
    except Exception:
        return False


def force_bottom_on_message(message) -> None:
    """nativeEvent 에서 호출. WM_WINDOWPOSCHANGING 의 Z-order 를 맨 뒤로 고정."""
    if not IS_WINDOWS:
        return
    try:
        msg = wintypes.MSG.from_address(int(message))
        if msg.message == WM_WINDOWPOSCHANGING and msg.lParam:
            wp = WINDOWPOS.from_address(msg.lParam)
            wp.hwndInsertAfter = HWND_BOTTOM
            wp.flags &= ~SWP_NOZORDER
    except Exception:
        pass
