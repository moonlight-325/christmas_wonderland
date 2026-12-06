"""데스크톱 눈 엔진의 C++ 백엔드 호환 계층.

`NativeSnowSim` 은 `snow.physics.SnowSim` 과 같은 공개 인터페이스를 가진 얇은 Python 객체이고, 눈송이·눈더미·덩어리 상태와
step() 계산은 C++ (`_cwnative.SnowCore`) 가 가진다. 기존 SnowSim 은 삭제하지 않고 기준 구현/대체 경로로 그대로 둔다.

- `make_sim()`  : C++ 모듈을 쓸 수 있으면 NativeSnowSim, 아니면 기존 SnowSim 을 돌려준다.
- `fallback_sim(sim)` : 실행 중 C++ 쪽에서 오류가 나면 같은 설정으로 Python 엔진을 만들어 넘긴다 (눈더미는 새로 쌓인다).
- 그리기 쪽은 `render_flakes()` / `render_parcels()` 로 한 번에(배치) 읽는다. 눈더미 `cells` 는 프레임당 한 번만 복사한다.
"""
from __future__ import annotations

import os

from core import native
from core.logger import get_logger

from . import matter as _matter
from . import melt as _melt
from . import physics as _physics
from .physics import Rect, SnowSim, SurfaceInfo

log = get_logger("snow.native")

PARAMS = ("enabled", "amount", "speed", "size", "accumulate", "melt", "accumulate_rate", "max_height", "wrap", "wind_dir",
          "wind_strength", "max_particles", "blizzard", "gust_on", "gust_strength", "gust_interval", "temperature", "cursor_on",
          "cursor_strength", "cursor_radius", "cursor_gain", "flake_react", "pile_react", "inertia", "friction", "collision",
          "swirl", "chain", "spread", "win_slip", "win_fall", "cell")
_PARAM_SET = frozenset(PARAMS)
_defaults_cache: dict = {}


def _defaults() -> dict:
    """기본값은 기존 SnowSim 에서 그대로 가져온다 (두 엔진의 기본 설정이 어긋나지 않게)."""
    if not _defaults_cache:
        ref = SnowSim()
        _defaults_cache.update({n: getattr(ref, n) for n in PARAMS})
    return _defaults_cache


def ground_key(i: int):
    return ("ground", i)


class NativePile:
    """C++ 눈더미 하나를 가리키는 객체. 속성은 읽기 시점에 최신 값으로 갱신된다 (프레임 안에서는 한 번만 복사)."""
    __slots__ = ("_s", "_id", "key", "_draw", "occluders", "_iv", "_info", "_cv", "_cells")

    def __init__(self, sim, pid: int, key):
        self._s = sim
        self._id = pid
        self.key = key
        self._draw: list = []
        self.occluders: list = []
        self._iv = -1
        self._info = None
        self._cv = -1
        self._cells: list = []

    def _inf(self):
        v = self._s._c.version()
        if v != self._iv:
            info = self._s._c.pile_info(self._id)
            if info is not None:
                self._info = info
            self._iv = v
        return self._info

    @property
    def left(self) -> float:
        return self._inf()[0]

    @property
    def top(self) -> float:
        return self._inf()[1]

    @property
    def cell(self):
        c = self._inf()[2]
        return int(c) if c == int(c) else c

    @property
    def closed(self) -> bool:
        return self._inf()[3]

    @property
    def segments(self) -> list:
        return self._inf()[4]

    @property
    def wvx(self) -> float:
        return self._inf()[6]

    @property
    def wvy(self) -> float:
        return self._inf()[7]

    @property
    def maxh(self) -> float:
        return self._inf()[8]

    @property
    def miss(self) -> int:
        return self._inf()[9]

    @property
    def right(self) -> float:
        i = self._inf()
        return i[0] + i[5] * i[2]

    @property
    def cells(self) -> list:
        s = self._s
        v = s._c.version()
        if v != self._cv:
            self._cells = s._c.pile_cells(self._id)
            self._cv = v
        return self._cells

    @cells.setter
    def cells(self, value):
        s = self._s
        s._flush()
        s._c.pile_set_cells(self._id, list(value))
        self._cv = -1

    @property
    def draw_segments(self) -> list:
        return list(self.segments) if self._id < 0 else self._draw

    @draw_segments.setter
    def draw_segments(self, value):
        self._draw = value

    def visible_at(self, x: float) -> bool:
        for a, b in self.segments:
            if a <= x < b:
                return True
        return False

    def total(self) -> float:
        return sum(self.cells)

    def col_at(self, x: float) -> int:
        return int((x - self.left) // self.cell)


class _CountView:
    """len() 과 (느린) 순회만 되는 읽기 전용 목록 (눈송이/덩어리/보관함)."""

    def __init__(self, sim, which: str):
        self._s, self._w = sim, which

    def __len__(self) -> int:
        c = self._s._c.counts()
        return c[0] if self._w == "flakes" else (c[1] if self._w == "parcels" else c[2])

    def __bool__(self) -> bool:
        return len(self) > 0

    def __iter__(self):
        from types import SimpleNamespace
        if self._w == "flakes":
            xs, ys, angs, tiers, alphas = self._s.render_flakes()
            return iter(SimpleNamespace(x=x, y=y, angle=a, tier=t, alpha=al) for x, y, a, t, al in zip(xs, ys, angs, tiers, alphas))
        if self._w == "parcels":
            xs, ys, carries = self._s.render_parcels()
            return iter(SimpleNamespace(x=x, y=y, carry=c) for x, y, c in zip(xs, ys, carries))
        return iter(())


class NativeSnowSim:
    is_native = True

    def __init__(self, seed=None):
        mod = native.load()
        if mod is None:
            raise RuntimeError("C++ 눈 물리 모듈을 사용할 수 없습니다")
        object.__setattr__(self, "_pending", {})
        if seed is None:
            seed = int.from_bytes(os.urandom(8), "little")
        self._c = mod.SnowCore(abs(int(seed)) & 0xFFFFFFFFFFFFFFFF)
        self.bounds = Rect(0, 0, 1920, 1080)
        for n, v in _defaults().items():
            setattr(self, n, v)
        self._flush()
        self.monitors: list = []
        self.floors: list = []
        self.gust_listeners: list = []
        self.bodies = None
        self._win_infos: dict = {}          # key -> SurfaceInfo (창 표면; 바닥 표면은 C++ 이 가진다)
        self._ids: dict = {}                # 키 -> 정수 id (창 표면은 양수, 바닥은 음수)
        self._rev: dict = {}
        self._next_id = 1
        self._pobjs: dict = {}
        self._piles: dict = {}
        self._sv = -1
        self._rf = (-1, None)
        self._rp = (-1, None)

    # ------------------------------------------------------------------ 설정 값 (SnowSim 속성과 같은 이름)
    def __setattr__(self, name, value):
        object.__setattr__(self, name, value)
        if name in _PARAM_SET:
            self._pending[name] = value

    def _take_pending(self) -> dict:
        p = {k: float(v) for k, v in self._pending.items()}
        self._pending.clear()
        return p

    def _flush(self):
        if self._pending:
            self._c.set_params(self._take_pending())

    def configure(self, **kw):
        for k, v in kw.items():
            if k not in _PARAM_SET:
                raise AttributeError(k)
            setattr(self, k, v)
        self._c.configure(self._take_pending())

    def set_bounds(self, rect: Rect):
        self.bounds = rect
        self._flush()
        self._c.set_bounds(rect.left, rect.top, rect.right, rect.bottom)

    @property
    def max_cells(self) -> float:
        self._flush()
        return self._c.max_cells()

    def target_count(self) -> int:
        self._flush()
        return self._c.target_count()

    def wind_vector(self):
        self._flush()
        return self._c.wind_vector()

    def melt_rate(self) -> float:
        self._flush()
        return self._c.melt_rate()

    # ------------------------------------------------------------------ 한 프레임
    def step(self, dt: float):
        if self._pending:
            self._c.set_params(self._take_pending())
        self._c.step(dt)
        self._dispatch_gusts()

    def _dispatch_gusts(self):
        ev = self._c.pop_gust_events()
        if ev and self.gust_listeners:
            for amp, deg in ev:
                for cb in list(self.gust_listeners):
                    try:
                        cb(amp, deg)
                    except Exception:
                        pass

    def trigger_gust(self, strength=None, direction=None) -> float:
        self._flush()
        amp = self._c.trigger_gust(strength, direction)
        self._dispatch_gusts()
        return amp

    def set_cursor(self, pos, dt: float = 0.0):
        self._flush()
        self._c.set_cursor(None if pos is None else (float(pos[0]), float(pos[1])), dt)

    @property
    def _eff_wind(self) -> float:
        return self._c.eff_wind()

    # ------------------------------------------------------------------ 바닥 / 모니터
    def set_monitors(self, rects: list, floors=None):
        self._flush()
        self.monitors = [tuple(r) for r in rects]
        self.floors = [float(f) for f in floors] if floors else []
        self._c.set_monitors(self.monitors, self.floors if floors else None)

    def set_floors(self, floors: list) -> bool:
        floors = list(floors)
        if floors == list(self.floors) or len(floors) != len(self.monitors):
            return False
        self._flush()
        self._c.set_floors(floors)
        self.floors = floors
        return True

    def floor_at(self, x: float) -> float:
        self._flush()
        return self._c.floor_at(x)

    # ------------------------------------------------------------------ 표면 / 눈더미
    def _id_of(self, key) -> int:
        i = self._ids.get(key)
        if i is None:
            i = self._next_id
            self._next_id += 1
            self._ids[key] = i
            self._rev[i] = key
        return i

    def set_surfaces(self, infos: list):
        self._flush()
        self._win_infos = {}
        batch = []
        for s in infos:
            i = self._id_of(s.key)
            self._win_infos[s.key] = s
            flat = []
            for a, b in s.segments:
                flat.append(a)
                flat.append(b)
            batch.append((i, float(s.left), float(s.top), float(s.right), flat))
        self._c.set_surfaces(batch)
        piles = self.piles                              # C++ 가 만들고/지운 눈더미 목록을 맞춘다
        for s in infos:
            p = piles.get(s.key)
            if p is not None:
                p.draw_segments = s.draw_segments
                p.occluders = s.occluders
        keep = {self._ids[k] for k in self._win_infos}
        for i in [i for i in self._rev if i not in keep and i not in self._pobjs]:     # 오래된 키 정리
            self._ids.pop(self._rev.pop(i), None)

    @property
    def piles(self) -> dict:
        sv = self._c.struct_version()
        if sv != self._sv:
            self._sv = sv
            new = {}
            for pid in self._c.pile_ids():
                obj = self._pobjs.get(pid)
                if obj is None:
                    key = ground_key(-pid - 1) if pid < 0 else self._rev.get(pid, pid)
                    obj = self._pobjs[pid] = NativePile(self, pid, key)
                new[obj.key] = obj
            live = {o._id for o in new.values()}
            for pid in [p for p in self._pobjs if p not in live]:
                del self._pobjs[pid]
            self._piles = new
        return self._piles

    @property
    def surfaces(self) -> dict:
        out = {}
        for key, p in self.piles.items():
            if p._id < 0:
                segs = [tuple(s) for s in p.segments]
                out[key] = SurfaceInfo(key, p.left, p.top, p.right, list(segs), list(segs), [])
            elif key in self._win_infos:
                out[key] = self._win_infos[key]
        return out

    @property
    def flakes(self):
        return _CountView(self, "flakes")

    @property
    def parcels(self):
        return _CountView(self, "parcels")

    @property
    def _reservoir(self):
        return _CountView(self, "reservoir")

    def reset(self):
        self._flush()
        self._c.reset()

    def clear_piles(self):
        self._c.clear_piles()

    # ------------------------------------------------------------------ 눈덩이/눈사람 연결
    def take_snow(self, pile, c0: int, c1: int, frac: float, min_h: float = 0.3) -> float:
        self._flush()
        return self._c.take_snow(pile._id, int(c0), int(c1), float(frac), float(min_h))

    def push_snow(self, pile, c: int, amount: float):
        self._flush()
        self._c.push_snow(pile._id, int(c), float(amount))

    def spawn_external(self, mass: float):
        self._c.spawn_external(mass)

    def discard_external(self, mass: float):
        self._c.discard_external(mass)

    def melt_external(self, dm: float):
        self._c.melt_external(dm)

    # 질량 장부: 눈사람 쪽이 `sim.mass_ext += x` 처럼 직접 고친다
    def _led(self, i: int) -> float:
        return self._c.ledger()[i]

    def _set_led(self, i: int, v: float):
        led = list(self._c.ledger())
        led[i] = v
        self._c.set_ledger(*led)

    mass_added = property(lambda s: s._led(0), lambda s, v: s._set_led(0, v))
    mass_melted = property(lambda s: s._led(1), lambda s, v: s._set_led(1, v))
    mass_lost = property(lambda s: s._led(2), lambda s, v: s._set_led(2, v))
    mass_ext = property(lambda s: s._led(3), lambda s, v: s._set_led(3, v))

    def total_mass(self) -> float:
        return self._c.total_mass()

    def mass_balance(self) -> float:
        return self._c.mass_balance()

    # ------------------------------------------------------------------ 그리기용 일괄 읽기 / 진단
    def render_flakes(self):
        """(xs, ys, angles, tiers, alphas) 리스트. 같은 프레임(같은 상태 버전)에서는 한 번만 만든다."""
        v = self._c.version()
        if self._rf[0] != v:
            raw, tier, alpha, n = self._c.render_flakes()
            d = memoryview(raw).cast("d")
            self._rf = (v, (d[0:n].tolist(), d[n:2 * n].tolist(), d[2 * n:3 * n].tolist(), list(tier), list(alpha)))
        return self._rf[1]

    def render_parcels(self):
        """(xs, ys, carries) 리스트."""
        v = self._c.version()
        if self._rp[0] != v:
            raw, n = self._c.render_parcels()
            d = memoryview(raw).cast("d")
            self._rp = (v, (d[0:n].tolist(), d[n:2 * n].tolist(), d[2 * n:3 * n].tolist()))
        return self._rp[1]

    @property
    def perf(self) -> dict:
        p = self._c.perf()
        return dict(zip(("peaks", "flakes", "blow", "parcels", "melt"), p))

    @property
    def pstat(self) -> dict:
        s = self._c.pstat()
        keys = ("flush", "loop", "impact", "land", "n", "nres", "nflush", "nimpact", "nland")
        return {k: (v if k in ("flush", "loop", "impact", "land") else int(v)) for k, v in zip(keys, s)}


_const_ok: dict = {}


def constants_ok() -> bool:
    """C++ 에 옮겨 적은 상수가 원본 Python 상수와 모두 같은지 확인한다 (한쪽만 바꾸는 사고를 막는 안전장치)."""
    if "v" not in _const_ok:
        ok = False
        try:
            c = native.load().snow_constants()
            P, M, E = _physics, _matter, _melt
            src = {k: getattr(P, k) for k in ("REF_AREA", "SLOPE", "V140_CAP_BASE", "V140_CAP_SPAN", "CAP_SCALE", "WIND_MAX_PX",
                                              "TEMP_GRAVITY", "TEMP_DRAG", "TEMP_MAX", "TEMP_GRACE")}
            src.update({k: getattr(M, k) for k in ("BUCKET", "EDGE_CAP", "GRAVITY", "RESERVOIR_MAX", "RESERVOIR_BIN",
                                                    "FLUSH_BUDGET", "MERGE_MAX", "MAX_PARCELS", "MISS_GRACE")})
            src["MELT_TICK"] = E.MELT_TICK
            flat = []
            for tier in (1, 2, 3, 4):
                (lo, hi), drag, amount, cols = P.TIER_PARAMS[tier]
                flat += [lo, hi, drag, amount, cols]
            ok = (all(c[k] == v for k, v in src.items()) and tuple(c["TIER_WEIGHTS"]) == tuple(P.TIER_WEIGHTS)
                  and list(c["TIER_PARAMS"]) == [float(x) for x in flat])
        except Exception:
            log.exception("상수 대조 실패")
        if not ok:
            log.warning("C++ 눈 엔진의 상수가 Python 원본과 달라 Python 엔진을 사용합니다")
        _const_ok["v"] = ok
    return _const_ok["v"]


def make_sim(seed=None):
    """C++ 엔진을 쓸 수 있으면 NativeSnowSim, 아니면 (또는 생성 중 오류가 나면) 기존 Python SnowSim."""
    if native.load() is not None and constants_ok():
        try:
            return NativeSnowSim(seed)
        except Exception:
            log.exception("C++ 눈 엔진 생성 실패 - Python 엔진으로 실행합니다")
    return SnowSim(seed)


def fallback_sim(old) -> SnowSim:
    """실행 중 C++ 엔진에서 오류가 났을 때: 같은 설정·화면 구성의 Python 엔진을 새로 만든다.
    눈더미/눈송이는 새로 시작하지만 눈사람 안의 눈(mass_ext)은 장부에 그대로 옮긴다."""
    sim = SnowSim()
    for n in PARAMS:
        setattr(sim, n, getattr(old, n))
    sim.gust_listeners = list(old.gust_listeners)
    sim.bodies = old.bodies
    try:
        ext = old.mass_ext
    except Exception:
        ext = 0.0
    sim.mass_ext = ext
    sim.mass_added = ext
    sim.set_bounds(old.bounds)
    if old.monitors:
        sim.set_monitors(list(old.monitors), list(old.floors) if old.floors else None)
    sim._fit_count()
    sim._rebuild_buckets()
    infos = list(old._win_infos.values())
    if infos:
        sim.set_surfaces(infos)
    return sim
