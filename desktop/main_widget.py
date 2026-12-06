from __future__ import annotations

from datetime import datetime

from PySide6.QtCore import QElapsedTimer, QPoint, QRect, QRectF, Qt, QTimer, Signal
from PySide6.QtGui import QActionGroup, QColor, QFont, QGuiApplication, QPainter
from PySide6.QtWidgets import QMenu, QSizeGrip, QToolButton, QWidget

from core.dday import date_text, days_until_christmas, dday_text, next_christmas
from core.logger import get_logger
from . import winz
from .snow import Snowfield

log = get_logger("widget")

MIN_W, MIN_H = 260, 300
BTN = 26


class MainWidget(QWidget):
    open_settings = Signal()
    open_calendar = Signal()
    open_snowglobe = Signal()
    open_music = Signal()
    request_quit = Signal()

    def __init__(self, settings, audio):
        super().__init__(None)
        self.settings = settings
        self.audio = audio
        self.snow = Snowfield()
        self._drag_offset: QPoint | None = None
        self._hover = False
        self._menu_open = False
        self._applying = False
        self._mode = None

        self.setWindowTitle("Christmas Wonderland")
        self.setAttribute(Qt.WA_TranslucentBackground, True)
        self.setMinimumSize(MIN_W, MIN_H)
        self.setMouseTracking(True)

        self._make_controls()

        # 애니메이션/시계 타이머
        self._clock = QElapsedTimer()
        self._clock.start()
        self._anim = QTimer(self)
        self._anim.timeout.connect(self._tick)
        self._anim.start(33)

        # 항상 아래 보정 타이머
        self._keeper = QTimer(self)
        self._keeper.setInterval(3000)
        self._keeper.timeout.connect(lambda: winz.send_to_bottom(self))

        # 지오메트리 저장(디바운스)
        self._geom_timer = QTimer(self)
        self._geom_timer.setSingleShot(True)
        self._geom_timer.setInterval(400)
        self._geom_timer.timeout.connect(self._store_geometry)

        self._load_geometry()
        self._sync_snow()
        self.settings.changed.connect(self._on_setting)

    # ------------------------------------------------------------------ 초기화
    def _make_controls(self):
        style = ("QToolButton{color:white;background:rgba(0,0,0,90);border:1px solid rgba(255,255,255,70);"
                 "border-radius:13px;font-size:13px;}"
                 "QToolButton:hover{background:rgba(255,255,255,70);}")
        self.btn_menu = self._btn("☰", "빠른 메뉴", style)
        self.btn_min = self._btn("–", "최소화", style)
        self.btn_close = self._btn("✕", "종료", style)
        self.btn_menu.clicked.connect(self._popup_from_button)
        self.btn_min.clicked.connect(self.showMinimized)
        self.btn_close.clicked.connect(self.request_quit.emit)
        self.grip = QSizeGrip(self)
        self.grip.setFixedSize(16, 16)
        self._update_controls()

    def _btn(self, text, tip, style):
        b = QToolButton(self)
        b.setText(text)
        b.setToolTip(tip)
        b.setFixedSize(BTN, BTN)
        b.setCursor(Qt.PointingHandCursor)
        b.setStyleSheet(style)
        b.setFocusPolicy(Qt.NoFocus)
        return b

    def _screens_rect(self) -> list[QRect]:
        return [s.availableGeometry() for s in QGuiApplication.screens()]

    def _load_geometry(self):
        w = int(self.settings.get("widget.width"))
        h = int(self.settings.get("widget.height"))
        x, y = self.settings.get("widget.x"), self.settings.get("widget.y")
        rect = QRect(int(x) if x is not None else 0, int(y) if y is not None else 0, w, h)
        visible = x is not None and y is not None and any(
            (r.intersected(rect).width() >= 100 and r.intersected(rect).height() >= 60)
            for r in self._screens_rect())
        if not visible:
            primary = QGuiApplication.primaryScreen().availableGeometry()
            w, h = min(w, primary.width() - 40), min(h, primary.height() - 40)
            rect = QRect(primary.right() - w - 40, primary.top() + 60, w, h)
        self.setGeometry(rect)
        self.snow.resize(self.width(), self.height())

    def center_on_screen(self):
        primary = QGuiApplication.primaryScreen().availableGeometry()
        self.move(primary.center() - QPoint(self.width() // 2, self.height() // 2))
        self._store_geometry()

    # ------------------------------------------------------------------ 창 모드
    def apply_mode(self, mode: str | None = None):
        mode = mode or self.settings.get("widget.mode")
        geo = self.geometry()
        self._applying = True
        self._mode = mode
        was_visible = self.isVisible()

        flags = Qt.FramelessWindowHint
        if mode == "bottom":
            flags |= Qt.Tool                       # 작업표시줄/Alt+Tab 에 표시하지 않음
            if not winz.IS_WINDOWS:
                flags |= Qt.WindowStaysOnBottomHint
        else:
            flags |= Qt.Window | Qt.WindowMinimizeButtonHint | Qt.WindowCloseButtonHint
        self.setWindowFlags(flags)
        self.setAttribute(Qt.WA_TranslucentBackground, True)
        self.setAttribute(Qt.WA_ShowWithoutActivating, mode == "bottom")
        self.setGeometry(geo)
        self.show()
        if mode == "bottom":
            winz.send_to_bottom(self)
            if winz.IS_WINDOWS:
                self._keeper.start()
        else:
            self._keeper.stop()
            if not was_visible:
                self.activateWindow()
        self._applying = False
        self._update_controls()
        log.info("창 모드: %s", mode)

    def nativeEvent(self, eventType, message):
        if self._mode == "bottom" and winz.IS_WINDOWS:
            try:
                if bytes(eventType) == b"windows_generic_MSG":
                    winz.force_bottom_on_message(message)
            except Exception:
                pass
        return False, 0

    def show_from_tray(self):
        if self.isMinimized():
            self.showNormal()
        self.show()
        if self._mode == "bottom":
            winz.send_to_bottom(self)
        else:
            self.raise_()
            self.activateWindow()

    # ------------------------------------------------------------------ 설정 반응
    def _sync_snow(self):
        s = self.settings
        self.snow.configure(enabled=s.get("snow.enabled"), amount=s.get("snow.amount"),
                            speed=s.get("snow.speed"), size=s.get("snow.size"))
        self._anim.setInterval(33 if self.snow.enabled else 250)

    def _on_setting(self, key: str):
        if key == "*":
            self._sync_snow()
            self._load_geometry()
            self.apply_mode()
            return
        if key.startswith("snow."):
            self._sync_snow()
        elif key == "widget.mode":
            if self.settings.get("widget.mode") != self._mode:
                self.apply_mode()
        elif key in ("widget.width", "widget.height"):
            w, h = int(self.settings.get("widget.width")), int(self.settings.get("widget.height"))
            if (w, h) != (self.width(), self.height()):
                self.resize(w, h)
        elif key == "widget.locked":
            self._update_controls()
        self.update()

    def _update_controls(self):
        locked = bool(self.settings.get("widget.locked"))
        show = self._hover or self._menu_open
        normal = self._mode != "bottom"
        self.btn_menu.setVisible(show)
        self.btn_close.setVisible(show)
        self.btn_min.setVisible(show and normal)
        self.grip.setVisible(show and not locked)
        self.setCursor(Qt.ArrowCursor if locked else Qt.SizeAllCursor)
        self._layout_controls()

    def _layout_controls(self):
        m = 8
        x = self.width() - m - BTN
        self.btn_close.move(x, m)
        x -= BTN + 4
        if self._mode != "bottom":
            self.btn_min.move(x, m)
            x -= BTN + 4
        self.btn_menu.move(x, m)
        self.grip.move(self.width() - self.grip.width() - 2, self.height() - self.grip.height() - 2)

    # ------------------------------------------------------------------ 이벤트
    def _tick(self):
        dt = self._clock.restart() / 1000.0
        if self.isMinimized() or not self.isVisible():
            return
        self.snow.step(dt)
        self.update()

    def enterEvent(self, e):
        self._hover = True
        self._update_controls()
        self.update()

    def leaveEvent(self, e):
        self._hover = False
        self._update_controls()
        self.update()

    def resizeEvent(self, e):
        self.snow.resize(self.width(), self.height())
        self._layout_controls()
        if not self._applying:
            self._geom_timer.start()

    def moveEvent(self, e):
        if not self._applying:
            self._geom_timer.start()

    def _store_geometry(self):
        if self._applying or self.isMinimized() or not self.isVisible():
            return
        g = self.geometry()
        s = self.settings
        s.set("widget.x", g.x())
        s.set("widget.y", g.y())
        s.set("widget.width", g.width())
        s.set("widget.height", g.height())

    def mousePressEvent(self, e):
        if e.button() == Qt.LeftButton and not self.settings.get("widget.locked"):
            self._drag_offset = e.globalPosition().toPoint() - self.frameGeometry().topLeft()
            e.accept()
        else:
            super().mousePressEvent(e)

    def mouseMoveEvent(self, e):
        if self._drag_offset is not None and (e.buttons() & Qt.LeftButton):
            self.move(e.globalPosition().toPoint() - self._drag_offset)
            e.accept()

    def mouseReleaseEvent(self, e):
        if self._drag_offset is not None:
            self._drag_offset = None
            self._geom_timer.stop()
            self._store_geometry()
            self.settings.save_now()
            e.accept()

    def contextMenuEvent(self, e):
        self._popup_menu(e.globalPos())

    def closeEvent(self, e):
        e.accept()
        self.request_quit.emit()

    # ------------------------------------------------------------------ 빠른 메뉴
    def _popup_from_button(self):
        self._popup_menu(self.btn_menu.mapToGlobal(QPoint(0, self.btn_menu.height())))

    def _popup_menu(self, pos):
        menu = self.build_menu()
        self._menu_open = True
        self._update_controls()
        menu.exec(pos)
        self._menu_open = False
        self._update_controls()

    def build_menu(self) -> QMenu:
        s = self.settings
        menu = QMenu(self)

        # 음악
        m_music = menu.addMenu("🎵 음악")
        m_music.addAction("⏸ 일시정지" if self.audio.is_playing else "▶ 재생", self.audio.toggle)
        m_music.addAction("⏮ 이전 곡", self.audio.prev)
        m_music.addAction("⏭ 다음 곡", self.audio.next)
        m_music.addSeparator()
        m_music.addAction("음악 플레이어 열기…", self.open_music.emit)
        title = self.audio.current_title()
        if title:
            t = m_music.addAction(f"현재: {title}")
            t.setEnabled(False)

        # 눈 / 표시 요소
        self._check(menu, "❄ 눈 효과", "snow.enabled")
        self._check(menu, "🕒 시계 표시", "widget.show_clock")
        self._check(menu, "🎄 D-Day 표시", "widget.show_dday")
        self._check(menu, "📆 날짜 표시", "widget.show_date")

        # 투명도
        m_op = menu.addMenu("투명도")
        grp = QActionGroup(m_op)
        cur = round(float(s.get("widget.opacity")) * 100)
        for pct in (100, 80, 60, 40):
            a = m_op.addAction(f"{pct}%")
            a.setCheckable(True)
            a.setChecked(abs(cur - pct) < 5)
            grp.addAction(a)
            a.triggered.connect(lambda _=False, p=pct: s.set("widget.opacity", p / 100.0))

        # 창 모드
        m_mode = menu.addMenu("창 표시 모드")
        grp2 = QActionGroup(m_mode)
        for value, label in (("normal", "일반 창"), ("bottom", "항상 아래 창")):
            a = m_mode.addAction(label)
            a.setCheckable(True)
            a.setChecked(s.get("widget.mode") == value)
            grp2.addAction(a)
            a.triggered.connect(lambda _=False, v=value: s.set("widget.mode", v, save=True))

        self._check(menu, "🔒 위젯 잠금", "widget.locked", save=True)
        menu.addSeparator()
        menu.addAction("📅 캘린더 열기", self.open_calendar.emit)
        menu.addAction("⛄ 스노우볼 열기", self.open_snowglobe.emit)
        menu.addAction("⚙ 설정…", self.open_settings.emit)
        menu.addAction("💾 지금 저장", lambda: s.save_now(manual=True))
        menu.addSeparator()
        if self._mode != "bottom":
            menu.addAction("최소화", self.showMinimized)
        menu.addAction("종료", self.request_quit.emit)
        return menu

    def _check(self, menu, label, key, save=False):
        a = menu.addAction(label)
        a.setCheckable(True)
        a.setChecked(bool(self.settings.get(key)))
        a.triggered.connect(lambda checked, k=key: self.settings.set(k, bool(checked), save=save))

    # ------------------------------------------------------------------ 그리기
    def paintEvent(self, e):
        p = QPainter(self)
        p.setRenderHint(QPainter.Antialiasing)
        p.setRenderHint(QPainter.TextAntialiasing)
        w, h = self.width(), self.height()

        # 거의 투명한 바탕: 완전 투명(alpha 0)이면 Windows 가 마우스 입력을 통과시키므로
        p.fillRect(self.rect(), QColor(0, 0, 0, 3))
        if (self._hover or self._menu_open) and not self.settings.get("widget.locked"):
            p.setPen(QColor(255, 255, 255, 70))
            p.setBrush(Qt.NoBrush)
            p.drawRoundedRect(QRectF(0.5, 0.5, w - 1, h - 1), 14, 14)

        p.setOpacity(float(self.settings.get("widget.opacity")))
        self.snow.paint(p)
        self._paint_texts(p, w, h)
        p.end()

    def _draw_text(self, p, rect, text, px, color, weight=QFont.Weight.Normal, flags=Qt.AlignCenter, family="Segoe UI"):
        font = QFont(family)
        font.setPixelSize(max(8, int(px)))
        font.setWeight(weight)
        p.setFont(font)
        off = max(1.0, px / 28)
        p.setPen(QColor(0, 0, 0, 150))
        p.drawText(rect.translated(off, off), flags, text)
        p.setPen(color)
        p.drawText(rect, flags, text)

    def _paint_texts(self, p, w, h):
        s = self.settings
        sc = max(0.5, min(w / 420.0, h / 520.0, 2.5))
        now = datetime.now()
        blocks = []   # (kind, height)
        if s.get("widget.show_clock"):
            blocks.append(("clock", 84 * sc))
        if s.get("widget.show_date"):
            blocks.append(("date", 34 * sc))
        if s.get("widget.show_dday"):
            blocks.append(("dday", 150 * sc))
        if not blocks:
            return
        gap = 14 * sc
        total = sum(b[1] for b in blocks) + gap * (len(blocks) - 1)
        y = (h - total) / 2.0
        white = QColor(255, 255, 255)
        for kind, bh in blocks:
            r = QRectF(8, y, w - 16, bh)
            if kind == "clock":
                fmt = "%H:%M:%S" if s.get("widget.show_seconds") else "%H:%M"
                self._draw_text(p, r, now.strftime(fmt), 70 * sc, white, QFont.Weight.Light)
            elif kind == "date":
                self._draw_text(p, r, date_text(now.date()), 21 * sc, QColor(235, 240, 255))
            elif kind == "dday":
                n = days_until_christmas(now.date())
                top = QRectF(r.x(), r.y(), r.width(), 34 * sc)
                mid = QRectF(r.x(), r.y() + 34 * sc, r.width(), 84 * sc)
                bot = QRectF(r.x(), r.y() + 118 * sc, r.width(), 30 * sc)
                label = "🎄 메리 크리스마스!" if n == 0 else "🎄 크리스마스까지"
                self._draw_text(p, top, label, 20 * sc, QColor(255, 225, 160))
                self._draw_text(p, mid, dday_text(now.date()), 66 * sc, QColor(255, 110, 100), QFont.Weight.Bold)
                xm = next_christmas(now.date())
                self._draw_text(p, bot, f"{xm.year}년 12월 25일", 15 * sc, QColor(230, 235, 250))
            y += bh + gap
