from __future__ import annotations

import math
import random
from dataclasses import dataclass

from PySide6.QtCore import QPointF, Qt
from PySide6.QtGui import QColor

REF_AREA = 420 * 520      # amount(눈송이 수)의 기준 면적
MAX_FLAKES = 1500


@dataclass
class Flake:
    x: float
    y: float
    r: float
    vy: float
    sway: float
    freq: float
    phase: float
    alpha: int


class Snowfield:
    """순수 계산 + QPainter 그리기. 위젯 크기에 비례해 눈송이 수를 조정한다."""

    def __init__(self):
        self.w = 420
        self.h = 520
        self.enabled = True
        self.amount = 120
        self.speed = 1.0
        self.size = 1.0
        self.flakes: list[Flake] = []
        self._t = 0.0

    def configure(self, enabled=None, amount=None, speed=None, size=None):
        if enabled is not None:
            self.enabled = bool(enabled)
        if amount is not None:
            self.amount = amount
        if speed is not None:
            self.speed = speed
        if size is not None:
            self.size = size
        self._fit_count()

    def resize(self, w: int, h: int):
        self.w, self.h = max(1, w), max(1, h)
        self._fit_count()

    def target_count(self) -> int:
        if not self.enabled:
            return 0
        scale = (self.w * self.h) / REF_AREA
        return max(0, min(MAX_FLAKES, int(self.amount * max(0.3, min(scale, 6.0)))))

    def _new_flake(self, anywhere: bool) -> Flake:
        depth = random.uniform(0.4, 1.0)
        return Flake(
            x=random.uniform(0, self.w),
            y=random.uniform(-self.h, self.h) if anywhere else random.uniform(-30, -2),
            r=random.uniform(1.2, 3.4) * depth,
            vy=random.uniform(30, 75) * depth,
            sway=random.uniform(6, 24) * depth,
            freq=random.uniform(0.6, 1.8),
            phase=random.uniform(0, math.tau),
            alpha=int(110 + 140 * depth),
        )

    def _fit_count(self):
        target = self.target_count()
        while len(self.flakes) < target:
            f = self._new_flake(anywhere=True)
            f.y = random.uniform(-self.h * 0.3, self.h)   # 화면 안에서도 시작해 바로 눈이 보이게
            self.flakes.append(f)
        if len(self.flakes) > target:
            del self.flakes[target:]

    def step(self, dt: float):
        if not self.flakes:
            return
        dt = min(dt, 0.1)
        self._t += dt
        for f in self.flakes:
            f.y += f.vy * self.speed * dt
            f.x += math.sin(self._t * f.freq + f.phase) * f.sway * dt * max(self.speed, 0.3)
            if f.y - f.r > self.h:
                f.y = -f.r - random.uniform(0, 20)
                f.x = random.uniform(0, self.w)
            if f.x < -10:
                f.x = self.w + 10
            elif f.x > self.w + 10:
                f.x = -10

    def paint(self, painter):
        if not self.flakes:
            return
        painter.setPen(Qt.NoPen)
        for f in self.flakes:
            r = f.r * self.size
            if r > 2.2:       # 큰 눈송이는 은은한 번짐 추가
                painter.setBrush(QColor(255, 255, 255, 28))
                painter.drawEllipse(QPointF(f.x, f.y), r * 1.9, r * 1.9)
            painter.setBrush(QColor(255, 255, 255, f.alpha))
            painter.drawEllipse(QPointF(f.x, f.y), r, r)
