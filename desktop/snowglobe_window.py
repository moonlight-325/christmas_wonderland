from PySide6.QtCore import QUrl
from PySide6.QtWidgets import QLabel, QVBoxLayout, QWidget

from core.logger import get_logger
from core.paths import resource_path

log = get_logger("snowglobe")

try:
    from PySide6.QtWebEngineWidgets import QWebEngineView
    HAVE_WEB = True
except Exception:  # QtWebEngine 이 없는 환경
    QWebEngineView = None
    HAVE_WEB = False


class SnowGlobeWindow(QWidget):
    """스노우볼: QWebEngineView 로 로컬 HTML 캔버스 그래픽을 표시한다."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setWindowTitle("⛄ 스노우볼")
        self.resize(380, 470)
        v = QVBoxLayout(self)
        v.setContentsMargins(0, 0, 0, 0)
        html = resource_path("assets", "web", "snowglobe.html")
        if HAVE_WEB and html.exists():
            self.view = QWebEngineView(self)
            self.view.setUrl(QUrl.fromLocalFile(str(html)))
            v.addWidget(self.view)
        else:
            log.warning("QtWebEngine 또는 snowglobe.html 을 찾을 수 없음")
            lbl = QLabel("스노우볼을 표시하려면 QtWebEngine 이 필요합니다.")
            lbl.setWordWrap(True)
            v.addWidget(lbl)
