from PySide6.QtWidgets import QMenu, QSystemTrayIcon

from core.icons import make_app_icon


class Tray:
    """작업표시줄에 나타나지 않는 '항상 아래 창' 모드에서도 위젯을 제어하기 위한 트레이 아이콘."""

    def __init__(self, controller):
        self.c = controller
        self.icon = QSystemTrayIcon(make_app_icon())
        self.icon.setToolTip("Christmas Wonderland")
        menu = QMenu()
        menu.addAction("위젯 표시", controller.widget.show_from_tray)
        menu.addAction("일반 창 모드", lambda: controller.settings.set("widget.mode", "normal", save=True))
        menu.addAction("항상 아래 창 모드", lambda: controller.settings.set("widget.mode", "bottom", save=True))
        menu.addSeparator()
        menu.addAction("음악 재생/일시정지", controller.audio.toggle)
        menu.addAction("설정…", controller.show_settings)
        menu.addSeparator()
        menu.addAction("종료", controller.quit)
        self.menu = menu
        self.icon.setContextMenu(menu)
        self.icon.activated.connect(self._activated)
        self.icon.show()

    def _activated(self, reason):
        if reason in (QSystemTrayIcon.ActivationReason.Trigger, QSystemTrayIcon.ActivationReason.DoubleClick):
            self.c.widget.show_from_tray()

    def hide(self):
        self.icon.hide()
