from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import QUrl, Qt, Signal
from PySide6.QtGui import QDesktopServices
from PySide6.QtWidgets import (QCheckBox, QComboBox, QDialog, QFileDialog, QFormLayout, QHBoxLayout,
                               QLabel, QMessageBox, QPushButton, QSlider, QSpinBox, QTabWidget,
                               QVBoxLayout, QWidget)

from .music_panel import MusicPanel


class LabeledSlider(QWidget):
    valueChanged = Signal(float)

    def __init__(self, lo, hi, step, suffix="", parent=None):
        super().__init__(parent)
        self.step, self.suffix = step, suffix
        h = QHBoxLayout(self)
        h.setContentsMargins(0, 0, 0, 0)
        self.slider = QSlider(Qt.Horizontal)
        self.slider.setRange(int(round(lo / step)), int(round(hi / step)))
        self.label = QLabel()
        self.label.setMinimumWidth(52)
        h.addWidget(self.slider, 1)
        h.addWidget(self.label)
        self.slider.valueChanged.connect(self._changed)

    def _changed(self, i):
        v = i * self.step
        self.label.setText(f"{v:g}{self.suffix}")
        self.valueChanged.emit(v)

    def set_value(self, v):
        self.slider.blockSignals(True)
        self.slider.setValue(int(round(v / self.step)))
        self.label.setText(f"{self.slider.value() * self.step:g}{self.suffix}")
        self.slider.blockSignals(False)


class SettingsDialog(QDialog):
    center_requested = Signal()

    def __init__(self, settings, audio, parent=None):
        super().__init__(parent)
        self.s = settings
        self.setWindowTitle("Christmas Wonderland 설정")
        self.resize(520, 540)
        root = QVBoxLayout(self)
        tabs = QTabWidget()
        root.addWidget(tabs)
        tabs.addTab(self._widget_tab(), "위젯")
        tabs.addTab(self._snow_tab(), "눈 효과")
        tabs.addTab(MusicPanel(audio, settings), "음악")
        tabs.addTab(self._save_tab(), "저장")
        settings.changed.connect(lambda _k: self.refresh())
        settings.saved.connect(lambda _t: self.refresh())
        self.refresh()

    # ---------------- 탭 구성
    def _widget_tab(self):
        w = QWidget()
        f = QFormLayout(w)
        self.cmb_mode = QComboBox()
        self.cmb_mode.addItem("일반 창", "normal")
        self.cmb_mode.addItem("항상 아래 창 (바탕화면 위, 다른 창 뒤)", "bottom")
        self.cmb_mode.currentIndexChanged.connect(
            lambda _i: self.s.set("widget.mode", self.cmb_mode.currentData(), save=True))
        f.addRow("창 표시 모드", self.cmb_mode)

        self.chk_lock = QCheckBox("위젯 잠금 (이동·크기 조절 방지)")
        self.chk_lock.toggled.connect(lambda v: self.s.set("widget.locked", v, save=True))
        f.addRow("", self.chk_lock)

        self.sl_opacity = LabeledSlider(20, 100, 5, "%")
        self.sl_opacity.valueChanged.connect(lambda v: self.s.set("widget.opacity", v / 100.0))
        f.addRow("요소 투명도", self.sl_opacity)

        self.chk_clock = QCheckBox("시계 표시")
        self.chk_clock.toggled.connect(lambda v: self.s.set("widget.show_clock", v))
        self.chk_sec = QCheckBox("초 표시")
        self.chk_sec.toggled.connect(lambda v: self.s.set("widget.show_seconds", v))
        self.chk_date = QCheckBox("날짜 표시")
        self.chk_date.toggled.connect(lambda v: self.s.set("widget.show_date", v))
        self.chk_dday = QCheckBox("크리스마스 D-Day 표시")
        self.chk_dday.toggled.connect(lambda v: self.s.set("widget.show_dday", v))
        for c in (self.chk_clock, self.chk_sec, self.chk_date, self.chk_dday):
            f.addRow("", c)

        self.sp_w = QSpinBox(); self.sp_w.setRange(260, 4000); self.sp_w.setSuffix(" px")
        self.sp_h = QSpinBox(); self.sp_h.setRange(300, 4000); self.sp_h.setSuffix(" px")
        self.sp_w.valueChanged.connect(lambda v: self.s.set("widget.width", v))
        self.sp_h.valueChanged.connect(lambda v: self.s.set("widget.height", v))
        f.addRow("위젯 너비", self.sp_w)
        f.addRow("위젯 높이", self.sp_h)
        btn = QPushButton("위젯을 화면 중앙으로 이동")
        btn.clicked.connect(self.center_requested.emit)
        f.addRow("", btn)
        return w

    def _snow_tab(self):
        w = QWidget()
        f = QFormLayout(w)
        self.chk_snow = QCheckBox("눈 효과 사용")
        self.chk_snow.toggled.connect(lambda v: self.s.set("snow.enabled", v))
        f.addRow("", self.chk_snow)
        self.sl_amount = LabeledSlider(0, 400, 5, " 개")
        self.sl_amount.valueChanged.connect(lambda v: self.s.set("snow.amount", int(v)))
        self.sl_speed = LabeledSlider(20, 300, 5, "%")
        self.sl_speed.valueChanged.connect(lambda v: self.s.set("snow.speed", v / 100.0))
        self.sl_size = LabeledSlider(50, 300, 5, "%")
        self.sl_size.valueChanged.connect(lambda v: self.s.set("snow.size", v / 100.0))
        f.addRow("눈의 양 (기본 크기 기준)", self.sl_amount)
        f.addRow("눈의 속도", self.sl_speed)
        f.addRow("눈의 크기", self.sl_size)
        return w

    def _save_tab(self):
        w = QWidget()
        v = QVBoxLayout(w)
        f = QFormLayout()
        self.chk_auto = QCheckBox("자동 저장 사용")
        self.chk_auto.toggled.connect(lambda x: self.s.set("app.autosave", x))
        self.sp_int = QSpinBox(); self.sp_int.setRange(5, 600); self.sp_int.setSuffix(" 초")
        self.sp_int.valueChanged.connect(lambda x: self.s.set("app.autosave_interval", x))
        f.addRow("", self.chk_auto)
        f.addRow("자동 저장 간격", self.sp_int)
        v.addLayout(f)
        self.lbl_path = QLabel()
        self.lbl_path.setWordWrap(True)
        self.lbl_path.setTextInteractionFlags(Qt.TextSelectableByMouse)
        self.lbl_saved = QLabel()
        v.addWidget(self.lbl_path)
        v.addWidget(self.lbl_saved)
        row = QHBoxLayout()
        b_save = QPushButton("지금 저장")
        b_save.clicked.connect(self._manual_save)
        b_open = QPushButton("데이터 폴더 열기")
        b_open.clicked.connect(self._open_folder)
        row.addWidget(b_save); row.addWidget(b_open)
        v.addLayout(row)
        row2 = QHBoxLayout()
        b_restore = QPushButton("백업에서 복원…")
        b_restore.clicked.connect(self._restore)
        b_reset = QPushButton("기본값으로 초기화")
        b_reset.clicked.connect(self._reset)
        row2.addWidget(b_restore); row2.addWidget(b_reset)
        v.addLayout(row2)
        v.addStretch(1)
        return w

    # ---------------- 동기화
    def refresh(self):
        s = self.s
        def quiet(widget, fn):
            widget.blockSignals(True); fn(); widget.blockSignals(False)
        quiet(self.cmb_mode, lambda: self.cmb_mode.setCurrentIndex(
            max(0, self.cmb_mode.findData(s.get("widget.mode")))))
        quiet(self.chk_lock, lambda: self.chk_lock.setChecked(bool(s.get("widget.locked"))))
        self.sl_opacity.set_value(round(float(s.get("widget.opacity")) * 100))
        quiet(self.chk_clock, lambda: self.chk_clock.setChecked(bool(s.get("widget.show_clock"))))
        quiet(self.chk_sec, lambda: self.chk_sec.setChecked(bool(s.get("widget.show_seconds"))))
        quiet(self.chk_date, lambda: self.chk_date.setChecked(bool(s.get("widget.show_date"))))
        quiet(self.chk_dday, lambda: self.chk_dday.setChecked(bool(s.get("widget.show_dday"))))
        quiet(self.sp_w, lambda: self.sp_w.setValue(int(s.get("widget.width"))))
        quiet(self.sp_h, lambda: self.sp_h.setValue(int(s.get("widget.height"))))
        quiet(self.chk_snow, lambda: self.chk_snow.setChecked(bool(s.get("snow.enabled"))))
        self.sl_amount.set_value(int(s.get("snow.amount")))
        self.sl_speed.set_value(round(float(s.get("snow.speed")) * 100))
        self.sl_size.set_value(round(float(s.get("snow.size")) * 100))
        quiet(self.chk_auto, lambda: self.chk_auto.setChecked(bool(s.get("app.autosave"))))
        quiet(self.sp_int, lambda: self.sp_int.setValue(int(s.get("app.autosave_interval"))))
        self.lbl_path.setText(f"설정 파일: {s.path}")
        last = s.get("app.last_saved")
        self.lbl_saved.setText(f"마지막 저장: {last.replace('T', ' ') if last else '아직 저장 안 됨'}")

    # ---------------- 동작
    def _manual_save(self):
        if not self.s.save_now(manual=True):
            QMessageBox.warning(self, "저장 실패", "설정을 저장하지 못했습니다. 로그(data/app.log)를 확인하세요.")

    def _open_folder(self):
        QDesktopServices.openUrl(QUrl.fromLocalFile(str(self.s.path.parent)))

    def _restore(self):
        start = str(self.s.backup_dir if self.s.backup_dir.exists() else self.s.path.parent)
        path, _ = QFileDialog.getOpenFileName(self, "복원할 백업 선택", start, "설정 백업 (*.json *.bak)")
        if path and not self.s.import_backup(Path(path)):
            QMessageBox.warning(self, "복원 실패", "올바른 설정 파일이 아닙니다.")

    def _reset(self):
        if QMessageBox.question(self, "초기화", "모든 설정을 기본값으로 되돌릴까요?") == QMessageBox.StandardButton.Yes:
            self.s.reset_defaults()
            self.s.save_now()
