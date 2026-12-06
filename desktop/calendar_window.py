from datetime import date

from PySide6.QtCore import QDate
from PySide6.QtGui import QBrush, QColor, QTextCharFormat
from PySide6.QtWidgets import QCalendarWidget, QLabel, QVBoxLayout, QWidget

from core.dday import next_christmas


class CalendarWindow(QWidget):
    def __init__(self, parent=None):
        super().__init__(parent)
        self.setWindowTitle("🎄 크리스마스 캘린더")
        self.resize(420, 400)
        v = QVBoxLayout(self)
        self.cal = QCalendarWidget()
        self.cal.setGridVisible(True)
        v.addWidget(self.cal, 1)
        self.lbl = QLabel()
        self.lbl.setStyleSheet("font-size:14px;padding:6px;")
        v.addWidget(self.lbl)
        self.cal.currentPageChanged.connect(self._mark_christmas)
        self.cal.selectionChanged.connect(self._update_label)
        self._mark_christmas(self.cal.yearShown(), self.cal.monthShown())
        today = date.today()
        self.cal.setSelectedDate(QDate(today.year, today.month, today.day))
        self._update_label()

    def _mark_christmas(self, year, month):
        fmt = QTextCharFormat()
        fmt.setForeground(QBrush(QColor("#c0392b")))
        fmt.setBackground(QBrush(QColor("#fdecea")))
        fmt.setFontWeight(75)
        self.cal.setDateTextFormat(QDate(year, 12, 25), fmt)

    def _update_label(self):
        q = self.cal.selectedDate()
        sel = date(q.year(), q.month(), q.day())
        xmas = date(sel.year, 12, 25)
        diff = (xmas - sel).days
        if diff > 0:
            text = f"선택한 날짜 → 크리스마스까지 {diff}일 남음"
        elif diff == 0:
            text = "🎄 메리 크리스마스! 오늘이 크리스마스입니다."
        else:
            text = f"올해 크리스마스가 {-diff}일 지났습니다."
        today_diff = (next_christmas() - date.today()).days
        self.lbl.setText(f"{text}\n오늘 기준 다음 크리스마스까지: D-{today_diff}" if today_diff else text)
