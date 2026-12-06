from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import Qt
from PySide6.QtWidgets import (QCheckBox, QFileDialog, QHBoxLayout, QLabel, QListWidget,
                               QListWidgetItem, QPushButton, QSlider, QVBoxLayout, QWidget)

REPEAT_LABEL = {"all": "🔁 전체 반복", "one": "🔂 한 곡 반복", "off": "➡ 반복 안 함"}


def fmt_ms(ms: int) -> str:
    s = max(0, int(ms // 1000))
    return f"{s // 60}:{s % 60:02d}"


class MusicPanel(QWidget):
    def __init__(self, audio, settings, parent=None):
        super().__init__(parent)
        self.audio = audio
        self.settings = settings
        self._build()
        self._connect()
        self.refresh_all()

    def _build(self):
        v = QVBoxLayout(self)
        self.lbl_title = QLabel("재생 중인 곡 없음")
        self.lbl_title.setStyleSheet("font-size:15px;font-weight:600;")
        self.lbl_title.setWordWrap(True)
        v.addWidget(self.lbl_title)

        row = QHBoxLayout()
        self.lbl_pos = QLabel("0:00")
        self.seek = QSlider(Qt.Horizontal)
        self.seek.setRange(0, 0)
        self.lbl_dur = QLabel("0:00")
        row.addWidget(self.lbl_pos)
        row.addWidget(self.seek, 1)
        row.addWidget(self.lbl_dur)
        v.addLayout(row)

        ctl = QHBoxLayout()
        self.btn_prev = QPushButton("⏮")
        self.btn_play = QPushButton("▶")
        self.btn_next = QPushButton("⏭")
        for b in (self.btn_prev, self.btn_play, self.btn_next):
            b.setFixedWidth(52)
            ctl.addWidget(b)
        self.btn_repeat = QPushButton()
        ctl.addWidget(self.btn_repeat)
        ctl.addStretch(1)
        ctl.addWidget(QLabel("🔊"))
        self.vol = QSlider(Qt.Horizontal)
        self.vol.setRange(0, 100)
        self.vol.setFixedWidth(120)
        self.lbl_vol = QLabel("50%")
        ctl.addWidget(self.vol)
        ctl.addWidget(self.lbl_vol)
        v.addLayout(ctl)

        self.list = QListWidget()
        v.addWidget(self.list, 1)

        row2 = QHBoxLayout()
        self.btn_add = QPushButton("파일 추가…")
        self.btn_folder = QPushButton("음악 폴더 선택…")
        self.btn_remove = QPushButton("선택 곡 제거")
        row2.addWidget(self.btn_add)
        row2.addWidget(self.btn_folder)
        row2.addWidget(self.btn_remove)
        v.addLayout(row2)

        self.lbl_folder = QLabel()
        self.lbl_folder.setStyleSheet("color:gray;")
        self.lbl_folder.setWordWrap(True)
        v.addWidget(self.lbl_folder)
        self.chk_default = QCheckBox("기본 크리스마스 음악 포함")
        self.chk_auto = QCheckBox("프로그램 시작 시 자동 재생")
        v.addWidget(self.chk_default)
        v.addWidget(self.chk_auto)
        self.lbl_msg = QLabel("")
        self.lbl_msg.setStyleSheet("color:#c0392b;")
        v.addWidget(self.lbl_msg)

    def _connect(self):
        a = self.audio
        self.btn_play.clicked.connect(a.toggle)
        self.btn_prev.clicked.connect(a.prev)
        self.btn_next.clicked.connect(a.next)
        self.btn_repeat.clicked.connect(self._cycle_repeat)
        self.vol.valueChanged.connect(self._vol_changed)
        self.seek.sliderMoved.connect(a.seek)
        self.seek.sliderReleased.connect(lambda: a.seek(self.seek.value()))
        self.list.itemDoubleClicked.connect(lambda it: a.play_index(self.list.row(it)))
        self.btn_add.clicked.connect(self._add_files)
        self.btn_folder.clicked.connect(self._pick_folder)
        self.btn_remove.clicked.connect(self._remove_selected)
        self.chk_default.toggled.connect(a.set_use_default)
        self.chk_auto.toggled.connect(lambda on: self.settings.set("music.autoplay", on))
        a.playlistChanged.connect(self._fill_list)
        a.trackChanged.connect(self._on_track)
        a.playingChanged.connect(self._on_playing)
        a.positionChanged.connect(self._on_pos)
        a.durationChanged.connect(self._on_dur)
        a.message.connect(self.lbl_msg.setText)
        self.settings.changed.connect(self._on_setting)

    # ---- 동기화
    def refresh_all(self):
        self._fill_list()
        self._on_playing(self.audio.is_playing)
        self._on_setting("*")
        self._on_track(self.audio.index, self.audio.current_title())

    def _on_setting(self, key):
        if key in ("*", "music.volume"):
            self.vol.blockSignals(True)
            v = round(float(self.settings.get("music.volume")) * 100)
            self.vol.setValue(v)
            self.lbl_vol.setText(f"{v}%")
            self.vol.blockSignals(False)
        if key in ("*", "music.repeat"):
            self.btn_repeat.setText(REPEAT_LABEL.get(self.settings.get("music.repeat"), "🔁"))
        if key in ("*", "music.folder"):
            f = self.settings.get("music.folder")
            self.lbl_folder.setText(f"음악 폴더: {f}" if f else "음악 폴더: (선택 안 함)")
        if key in ("*", "music.use_default"):
            self.chk_default.blockSignals(True)
            self.chk_default.setChecked(bool(self.settings.get("music.use_default")))
            self.chk_default.blockSignals(False)
        if key in ("*", "music.autoplay"):
            self.chk_auto.blockSignals(True)
            self.chk_auto.setChecked(bool(self.settings.get("music.autoplay")))
            self.chk_auto.blockSignals(False)

    def _fill_list(self):
        self.list.clear()
        tag = {"default": "기본", "folder": "폴더", "user": "추가"}
        for i, t in enumerate(self.audio.tracks):
            item = QListWidgetItem(f"{t.title}   [{tag.get(t.source, '')}]")
            item.setData(Qt.UserRole, t.path)
            self.list.addItem(item)
        if 0 <= self.audio.index < self.list.count():
            self.list.setCurrentRow(self.audio.index)

    def _on_track(self, index, title):
        self.lbl_title.setText(f"♪ {title}" if title else "재생 중인 곡 없음")
        if 0 <= index < self.list.count():
            self.list.setCurrentRow(index)
        self.lbl_msg.setText("")

    def _on_playing(self, playing):
        self.btn_play.setText("⏸" if playing else "▶")

    def _on_pos(self, ms):
        self.lbl_pos.setText(fmt_ms(ms))
        if not self.seek.isSliderDown():
            self.seek.setValue(ms)

    def _on_dur(self, ms):
        self.seek.setRange(0, max(0, ms))
        self.lbl_dur.setText(fmt_ms(ms))

    # ---- 동작
    def _cycle_repeat(self):
        self.audio.cycle_repeat()

    def _vol_changed(self, value):
        self.audio.set_volume(value / 100.0)

    def _add_files(self):
        files, _ = QFileDialog.getOpenFileNames(
            self, "음악 파일 추가", self.settings.get("music.folder") or str(Path.home()),
            "오디오 파일 (*.mp3 *.wav *.ogg *.flac *.m4a *.aac *.wma *.opus);;모든 파일 (*.*)")
        if files:
            self.audio.add_files(files)
            self.settings.save_now()

    def _pick_folder(self):
        folder = QFileDialog.getExistingDirectory(
            self, "음악 폴더 선택", self.settings.get("music.folder") or str(Path.home()))
        if folder:
            self.audio.set_folder(folder)

    def _remove_selected(self):
        item = self.list.currentItem()
        if not item:
            return
        path = item.data(Qt.UserRole)
        if path in self.settings.get("music.user_files"):
            self.audio.remove_user_file(path)
        else:
            self.lbl_msg.setText("추가한 파일만 제거할 수 있습니다. (기본 음악은 옵션, 폴더는 폴더 선택으로 변경)")
