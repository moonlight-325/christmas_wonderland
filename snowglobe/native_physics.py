"""스노우볼 눈 물리의 C++ 백엔드 호환 계층.

`NativeGlobePhysics` 는 `snowglobe.physics.GlobePhysics` 와 같은 공개 인터페이스이고, 눈송이 상태와 step()/충돌 계산은
C++ (`_cwnative.GlobeCore`) 가 한다. 장식 윤곽(Obstacle)과 개수 배분(model.split_counts)은 기존 Python 코드를 그대로 쓴다.
기존 GlobePhysics 는 삭제하지 않고 기준 구현/대체 경로로 남긴다 (`make_physics()` 가 고른다).
"""
from __future__ import annotations

import os

from core import native
from core.logger import get_logger

from . import catalog as C
from . import model as M
from . import physics as _ph
from .physics import GlobePhysics, Obstacle

log = get_logger("snowglobe.native")

_const_ok: dict = {}


def constants_ok() -> bool:
    """C++ 가 가진 물리 상수가 원본 snowglobe/physics.py 와 같은지 확인한다."""
    if "v" not in _const_ok:
        ok = False
        try:
            got = list(native.load().globe_constants())
            want = []
            for k in range(3):
                want += list(_ph.PARAMS[k])
            want += [_ph.ACC_MAX, _ph.RELEASE_ACC, _ph.ENERGY_TAU, _ph.ENERGY_REF, _ph.AIR_TAU, _ph.AIR_COUPLE, _ph.AIR_MAX,
                     _ph.PILE_K, _ph.PILE_MAX, _ph.AUTO_DUR, _ph.AUTO_ACC, _ph.AUTO_COOLDOWN, _ph.FLAKE_COLLIDE_ENERGY,
                     _ph.PILE_BINS]
            ok = got == [float(x) for x in want] and tuple(_ph._NEIGHBORS) == ((0, 0), (1, 0), (0, 1), (1, 1), (1, -1))
        except Exception:
            log.exception("스노우볼 상수 대조 실패")
        if not ok:
            log.warning("C++ 스노우볼 엔진의 상수가 Python 원본과 달라 Python 엔진을 사용합니다")
        _const_ok["v"] = ok
    return _const_ok["v"]


class NativeGlobePhysics:
    is_native = True

    def __init__(self, snow: dict | None = None, decor: list | None = None, seed=None):
        mod = native.load()
        if mod is None:
            raise RuntimeError("C++ 눈 물리 모듈을 사용할 수 없습니다")
        if seed is None:
            seed = int.from_bytes(os.urandom(8), "little")
        self._c = mod.GlobeCore(abs(int(seed)) & 0xFFFFFFFFFFFFFFFF, C.GW, C.GX, C.GY, C.GRX, C.GRY, C.SCX, C.SCY, C.WALL_R)
        self.obstacles: list[Obstacle] = []
        self.size = 1.0
        self.speed = 1.0
        self.snow = dict(M.DEFAULT_SNOW)
        self.jolt = (0.0, 0.0)           # 원본과 같다: 유리 구체가 흔들리는 시각적 변위는 없음
        self._shake_strength = 1.0
        self.configure(snow or M.DEFAULT_SNOW, initial=True)
        self.set_decor(decor or [], wake=False)

    # ------------------------------------------------------------ 설정
    @property
    def shake_strength(self) -> float:
        return self._shake_strength

    @shake_strength.setter
    def shake_strength(self, v):
        self._shake_strength = v
        self._c.set_shake_strength(float(v))

    def configure(self, snow: dict, initial: bool = False):
        snow = M.clean_snow(snow)
        self.snow = snow
        self.size = snow["size"]
        self.speed = snow["speed"]
        target = M.split_counts(snow["amount"], snow)
        self._c.configure(float(self.size), float(self.speed), int(target["normal"]), int(target["big"]), int(target["sparkle"]),
                          bool(initial))

    def set_decor(self, items: list, wake: bool = True):
        self.obstacles = [Obstacle(it) for it in M.draw_order(items)]
        batch = []
        for ob in self.obstacles:
            prof = None
            if ob.profile is not None:
                prof = [v for pt in ob.profile for v in pt]
            batch.append((float(ob.x0), float(ob.x1), float(ob.cx), float(ob.ay), float(ob.depth), float(ob.top), float(ob.hh),
                          float(ob.hw), prof))
        self._c.set_obstacles(batch)

    # ------------------------------------------------------------ 흔들기
    def auto_shake(self) -> bool:
        return self._c.auto_shake()

    @property
    def shaking(self) -> bool:
        return self._c.state()[4] > 0

    @property
    def idle(self) -> bool:
        return self._c.idle()

    # ------------------------------------------------------------ 상태
    @property
    def air_x(self) -> float:
        return self._c.state()[0]

    @property
    def air_y(self) -> float:
        return self._c.state()[1]

    @property
    def energy(self) -> float:
        return self._c.state()[2]

    @property
    def rest_count(self) -> int:
        return self._c.state()[3]

    # ------------------------------------------------------------ 한 걸음 / 스냅샷
    def step(self, dt: float, ax: float = 0.0, ay: float = 0.0):
        self._c.step(dt, ax, ay)

    def snapshot(self) -> list:
        """[(x, y, 종류(0/1/2), 위상, 쌓임 여부, 깊이)] - 원본과 같은 형식 (C++ 에서 한 번에 받아 만든다)."""
        raw, kind, rest, n = self._c.snapshot()
        d = memoryview(raw).cast("d")
        return list(zip(d[0:n].tolist(), d[n:2 * n].tolist(), kind, d[2 * n:3 * n].tolist(), map(bool, rest), d[3 * n:4 * n].tolist()))

    def counts(self) -> dict:
        a, b, c, rest, total = self._c.counts()
        return {"normal": a, "big": b, "sparkle": c, "rest": rest, "total": total}


def make_physics(snow: dict | None = None, decor: list | None = None):
    """C++ 엔진을 쓸 수 있으면 NativeGlobePhysics, 아니면 (또는 생성 중 오류가 나면) 기존 GlobePhysics."""
    if native.load() is not None and constants_ok():
        try:
            return NativeGlobePhysics(snow, decor)
        except Exception:
            log.exception("C++ 스노우볼 엔진 생성 실패 - Python 엔진으로 실행합니다")
    return GlobePhysics(snow, decor)
