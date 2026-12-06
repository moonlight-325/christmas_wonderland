"""C++ 눈 물리 엔진(_cwnative) 테스트 (PySide6 불필요).

- Python 기준 구현(SnowSim / GlobePhysics)과 C++ 엔진을 같은 시드·같은 입력으로 돌려 결과를 비교한다.
- 호환 계층(NativeSnowSim / NativeGlobePhysics)의 인터페이스, 대체 경로(Python 엔진으로 자동 전환), 잘못된 입력에 대한 안전성을 확인한다.
- 모듈(_cwnative)이 빌드되어 있지 않으면 전체를 건너뛴다 (python setup_native.py build_ext --inplace).
"""
import math
import os
import random
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from core import native

NM = native.load()
SKIP = NM is None
DT = 1 / 30
TOL = 1e-9


def _imports():
    from snow import native_sim as NS
    from snow.physics import Rect, SnowSim, SurfaceInfo
    return NS, Rect, SnowSim, SurfaceInfo


@unittest.skipIf(SKIP, "_cwnative 모듈 없음")
class TestPrimitives(unittest.TestCase):
    """Python 의 난수/부동소수/해시 의미를 C++ 이 그대로 따르는지."""

    def test_rng_streams_match_python_random(self):
        for seed in (0, 1, 7, 12345, 2 ** 32 - 1, 2 ** 32, 2 ** 40 + 5, 2 ** 63 + 99):
            r = random.Random(seed)
            cases = (("random", lambda: r.random(), 1500), ("uniform", lambda: r.uniform(-3.5, 7.25), 1500),
                     ("randint", lambda: r.randint(1, 6), 1500), ("randrange", lambda: r.randrange(7), 1500),
                     ("randrange1", lambda: r.randrange(1), 40), ("expo", lambda: r.expovariate(0.3), 1500))
            for kind, fn, n in cases:
                r.seed(seed)
                self.assertEqual([fn() for _ in range(n)], NM.rng_sample(seed, kind, n), (seed, kind))

    def test_pile_phase_matches_python_hash(self):
        rr = random.Random(3)
        for _ in range(5000):
            left = rr.choice([rr.uniform(-4000, 4000), float(rr.randint(-3000, 3000)), rr.randint(-3000, 3000) + 0.5])
            top = rr.choice([rr.uniform(0, 2000), float(rr.randint(0, 2000)), rr.randint(0, 2000) + 0.5])
            self.assertEqual((hash((round(left), round(top))) % 628) / 100.0, NM.pile_phase(left, top))

    def test_float_floordiv_and_mod(self):
        rr = random.Random(4)
        for _ in range(5000):
            a = rr.uniform(-5000, 5000)
            b = rr.choice([3.0, 64.0, 24.0, 5.0, 2.0, 6.283185307179586, 0.7])
            if rr.random() < 0.2:
                a = float(rr.randint(-100, 100)) * b
            self.assertEqual((a // b, a % b), NM.fdiv(a, b))

    def test_constants_match_python_originals(self):
        from snow import native_sim as NS
        from snowglobe import native_physics as NP
        self.assertTrue(NS.constants_ok())
        self.assertTrue(NP.constants_ok())


@unittest.skipIf(SKIP, "_cwnative 모듈 없음")
class TestDesktopParity(unittest.TestCase):
    """같은 시드 -> 같은 눈송이/눈더미/덩어리/장부."""

    BASE = dict(amount=400, accumulate=60, wind_strength=20, max_particles=1500, melt=25)

    def pair(self, cfg, monitors=None, seed=1):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        out = []
        for cls in (SnowSim, NS.NativeSnowSim):
            s = cls(seed=seed)
            s.cell = 3
            s.configure(**cfg)
            s.set_bounds(Rect(0, 0, 1920, 1080))
            if monitors:
                s.set_monitors(*monitors)
            out.append(s)
        return out

    @staticmethod
    def surfaces(i, moving=True, violent=False, drop_third=False):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        t = i * DT
        dx = 40 * math.sin(t * 0.9) if moving else 0.0
        if violent and (i // 90) % 2:
            dx = 600 * math.sin(t * 2.2)
        out = []
        for k, (l, top, w) in enumerate([(200, 400, 500), (900, 300, 420), (1300, 700, 300)]):
            L = l + (dx if k == 0 else 0)
            T = top + (120 * math.sin(t * 3) if (violent and k == 1 and (i // 90) % 2) else 0)
            segs = [(L, L + w)] if k != 1 else [(L, L + 150), (L + 250, L + w)]
            out.append(SurfaceInfo(("w", k), L, T, L + w, segs, [(L, L + w)], []))
        return out[:2] if drop_third else out

    def compare(self, py, nv, tol=TOL):
        xs, ys, _an, tiers, _al = nv.render_flakes()
        self.assertEqual(len(py.flakes), len(xs))
        for f, x, y, t in zip(py.flakes, xs, ys, tiers):
            self.assertAlmostEqual(f.x, x, delta=tol)
            self.assertAlmostEqual(f.y, y, delta=tol)
            self.assertEqual(f.tier, t)
        self.assertEqual(set(py.piles), set(nv.piles))
        for k in py.piles:
            a, b = py.piles[k].cells, nv.piles[k].cells
            self.assertEqual(len(a), len(b), k)
            for u, v in zip(a, b):
                self.assertAlmostEqual(u, v, delta=tol)
        self.assertEqual(len(py.parcels), len(nv.parcels))
        self.assertEqual(len(py._reservoir), len(nv._reservoir))
        for n in ("mass_added", "mass_melted", "mass_lost", "mass_ext"):
            self.assertAlmostEqual(getattr(py, n), getattr(nv, n), delta=tol * 100)

    def run_pair(self, cfg, frames=600, tol=TOL, cursor=False, win=True, monitors=None, **surf):
        py, nv = self.pair(cfg, monitors)
        for i in range(frames):
            if win and i % 3 == 0:
                inf = self.surfaces(i, **surf)
                py.set_surfaces(inf)
                nv.set_surfaces(inf)
            if cursor:
                pos = (700 + 300 * math.cos(i * 0.15), 420 + 80 * math.sin(i * 0.2))
                py.set_cursor(pos, DT)
                nv.set_cursor(pos, DT)
            py.step(DT)
            nv.step(DT)
            if i % 100 == 99:
                self.compare(py, nv, tol)
        self.compare(py, nv, tol)
        return py, nv

    def test_calm_static_windows(self):
        py, nv = self.run_pair(self.BASE, moving=False)
        self.assertGreater(max(max(p.cells) for p in nv.piles.values()), 1.0)        # 실제로 눈이 쌓였다

    def test_moving_windows(self):
        self.run_pair(dict(self.BASE, amount=900, accumulate_rate=100), frames=900)

    def test_violent_window_moves_and_disappearing_window(self):
        py, nv = self.pair(dict(amount=900, accumulate=80, accumulate_rate=100, wind_strength=20, max_particles=1500))
        saw_parcels = False
        for i in range(900):
            if i % 3 == 0:
                inf = self.surfaces(i, violent=True, drop_third=(i // 150) % 3 == 2)
                py.set_surfaces(inf)
                nv.set_surfaces(inf)
            py.step(DT)
            nv.step(DT)
            saw_parcels = saw_parcels or len(py.parcels) > 0
            if i % 150 == 149:
                self.compare(py, nv)
        self.assertTrue(saw_parcels)                                               # 덩어리 경로를 실제로 지났다
        self.assertAlmostEqual(py.mass_balance(), nv.mass_balance(), delta=1e-6)

    def test_wind_gust_blizzard(self):
        cfg = dict(self.BASE, amount=900, accumulate_rate=100, wind_strength=90, gust_on=True, gust_interval=5.0, blizzard=0.8)
        py, nv = self.run_pair(cfg, frames=900)
        self.assertGreater(nv.mass_lost, 0.0)                                      # 바람이 눈을 날렸다

    def test_melting(self):
        py, nv = self.run_pair(dict(self.BASE, amount=900, accumulate_rate=100, temperature=3.0), frames=900)
        self.assertGreater(nv.mass_melted, 0.0)

    def test_two_monitors_with_floors(self):
        mon = ([(0, 0, 1920, 1080), (1920, 0, 3840, 1080)], [1040.0, 1080.0])
        py, nv = self.run_pair(dict(self.BASE, amount=900), frames=600, win=False, monitors=mon)
        self.assertEqual([k for k in nv.piles], [("ground", 0), ("ground", 1)])
        self.assertEqual(nv.floor_at(100), py.floor_at(100))
        self.assertEqual(nv.floor_at(2500), py.floor_at(2500))
        self.assertEqual(py.set_floors([1000.0, 1080.0]), nv.set_floors([1000.0, 1080.0]))
        self.assertFalse(nv.set_floors([1000.0, 1080.0]))
        self.assertEqual(nv.floors, [1000.0, 1080.0])
        py.step(DT)
        nv.step(DT)
        self.compare(py, nv)

    def test_cursor_pushes_snow(self):
        # 커서 계산은 hypot/atan2 의 마지막 자릿수 차이가 생길 수 있어 조금 느슨하게 비교한다
        cfg = dict(self.BASE, amount=900, accumulate_rate=100, cursor_on=True, cursor_strength=1.0, cursor_radius=160.0)
        py, nv = self.run_pair(cfg, frames=900, tol=1e-6, cursor=True)
        self.assertGreater(nv.mass_lost, 0.0)

    def test_snowman_body_api(self):
        py, nv = self.pair(dict(self.BASE, amount=600, accumulate_rate=100, temperature=-10.0))
        for i in range(450):
            if i % 3 == 0:
                inf = self.surfaces(i, moving=False)
                py.set_surfaces(inf)
                nv.set_surfaces(inf)
            py.step(DT)
            nv.step(DT)
        pp, pn = py.piles[("w", 0)], nv.piles[("w", 0)]
        self.assertEqual(pp.right, pn.right)
        for a, b in zip(pp.cells, pn.cells):
            self.assertAlmostEqual(a, b, delta=TOL)
        self.assertAlmostEqual(py.take_snow(pp, 20, 60, 0.5), nv.take_snow(pn, 20, 60, 0.5), delta=TOL)
        py.push_snow(pp, 90, 1.0)
        nv.push_snow(pn, 90, 1.0)
        py.spawn_external(2.5)
        nv.spawn_external(2.5)
        py.melt_external(0.5)
        nv.melt_external(0.5)
        py.mass_ext += 0.25                      # 눈사람 월드가 하는 직접 가감
        nv.mass_ext += 0.25
        py.mass_added += 0.25
        nv.mass_added += 0.25
        py.discard_external(0.1)
        nv.discard_external(0.1)
        self.compare(py, nv)
        for _ in range(60):
            py.step(DT)
            nv.step(DT)
        self.compare(py, nv)
        self.assertAlmostEqual(nv.mass_balance(), 0.0, delta=1e-6)

    def test_reset_and_clear_piles(self):
        py, nv = self.run_pair(dict(self.BASE, amount=700), frames=300)
        py.clear_piles()
        nv.clear_piles()
        self.compare(py, nv)
        for _ in range(60):
            py.step(DT)
            nv.step(DT)
        py.reset()
        nv.reset()
        self.compare(py, nv)
        for _ in range(60):
            py.step(DT)
            nv.step(DT)
        self.compare(py, nv)

    def test_gust_listener_and_trigger(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        got_py, got_nv = [], []
        py, nv = self.pair(dict(self.BASE, gust_on=True, gust_interval=5.0))
        py.gust_listeners.append(lambda a, d: got_py.append((a, d)))
        nv.gust_listeners.append(lambda a, d: got_nv.append((a, d)))
        for _ in range(900):
            py.step(DT)
            nv.step(DT)
        self.assertGreater(len(got_nv), 0)
        self.assertEqual(got_py, got_nv)
        self.assertEqual(py.trigger_gust(0.5, 45.0), nv.trigger_gust(0.5, 45.0))
        self.assertEqual(py.trigger_gust(), nv.trigger_gust())
        self.assertEqual(got_py, got_nv)


@unittest.skipIf(SKIP, "_cwnative 모듈 없음")
class TestNativeFacade(unittest.TestCase):
    def sim(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        s = NS.NativeSnowSim(seed=3)
        s.cell = 3
        s.set_bounds(Rect(0, 0, 1920, 1080))
        s.configure(amount=300, accumulate=60, temperature=-10)
        return s

    def test_attribute_mirror_keeps_python_types(self):
        s = self.sim()
        self.assertIsInstance(s.cell, int)
        self.assertEqual(s.amount, 300)
        s.configure(blizzard=0.5, gust_on=True)
        self.assertIs(s.gust_on, True)
        self.assertEqual(s.blizzard, 0.5)
        with self.assertRaises(AttributeError):
            s.configure(no_such_option=1)

    def test_piles_dict_and_pile_objects(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        s = self.sim()
        self.assertEqual(list(s.piles), [("ground", 0)])
        s.set_surfaces([SurfaceInfo("w", 400, 600, 700, [(400, 700)], [(400, 700)], [(1, 2, 3, 4)])])
        self.assertEqual(list(s.piles), [("ground", 0), "w"])
        p = s.piles["w"]
        self.assertEqual((p.left, p.top, p.cell, p.right), (400.0, 600.0, 3, 700.0))
        self.assertEqual(p.segments, [(400.0, 700.0)])
        self.assertEqual(p.draw_segments, [(400, 700)])
        self.assertEqual(p.occluders, [(1, 2, 3, 4)])
        self.assertEqual(len(p.cells), 100)
        self.assertTrue(p.visible_at(500) and not p.visible_at(300))
        self.assertTrue(s.piles[("ground", 0)].closed and not p.closed)
        self.assertEqual(s.piles[("ground", 0)].draw_segments, [(0.0, 1920.0)])
        p.cells = [1.0] * 100                                    # 직접 대입도 지원
        self.assertEqual(sum(p.cells), 100.0)
        self.assertEqual(p.total(), 100.0)
        self.assertEqual(p.col_at(430), 10)
        s.set_surfaces([])                                       # 연속 2회 빠지면 사라짐 (MISS_GRACE)
        self.assertIn("w", s.piles)
        self.assertEqual(s.piles["w"].miss, 1)
        s.set_surfaces([])
        self.assertNotIn("w", s.piles)
        self.assertIn(("ground", 0), s.surfaces)

    def test_views_and_diagnostics(self):
        s = self.sim()
        for _ in range(30):
            s.step(DT)
        self.assertEqual(len(s.flakes), s.target_count())
        self.assertTrue(s.flakes)
        xs, ys, angs, tiers, alphas = s.render_flakes()
        self.assertEqual(len(xs), len(s.flakes))
        self.assertTrue(all(isinstance(t, int) for t in tiers[:5]) and set(alphas) <= {0, 1, 2})
        self.assertEqual(len(list(iter(s.flakes))), len(xs))
        self.assertEqual(set(s.perf), {"peaks", "flakes", "blow", "parcels", "melt"})
        self.assertEqual(set(s.pstat), {"flush", "loop", "impact", "land", "n", "nres", "nflush", "nimpact", "nland"})
        self.assertEqual(len(s._reservoir), 0)
        self.assertIsInstance(s._eff_wind, float)
        self.assertGreater(s.max_cells, 0)
        self.assertEqual(s.melt_rate(), 0.0)

    def test_render_batch_is_cached_per_state_version(self):
        s = self.sim()
        s.step(DT)
        self.assertIs(s.render_flakes(), s.render_flakes())
        a = s.render_flakes()
        s.step(DT)
        self.assertIsNot(a, s.render_flakes())

    def test_make_sim_selection_and_fallbacks(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        self.assertIsInstance(NS.make_sim(), NS.NativeSnowSim)
        os.environ["CW_SNOW_BACKEND"] = "python"
        try:
            self.assertIs(type(NS.make_sim()), SnowSim)
        finally:
            del os.environ["CW_SNOW_BACKEND"]
        saved = dict(native._state)
        try:                                                      # 모듈 로드 실패를 흉내
            native._state.update(mod=None, tried=True, reason="test")
            self.assertIs(type(NS.make_sim()), SnowSim)
        finally:
            native._state.update(saved)
        self.assertIsInstance(NS.make_sim(), NS.NativeSnowSim)

    def test_fallback_to_python_engine_keeps_settings(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        s = self.sim()
        s.bodies = object()
        s.gust_listeners.append(print)
        s.set_monitors([(0, 0, 1920, 1080)], [1040.0])
        inf = [SurfaceInfo("w", 400, 600, 900, [(400, 900)], [(400, 900)], [])]
        s.set_surfaces(inf)
        s.spawn_external(3.0)
        for _ in range(30):
            s.step(DT)
        py = NS.fallback_sim(s)
        self.assertIs(type(py), SnowSim)
        self.assertEqual((py.amount, py.accumulate, py.temperature, py.cell), (300, 60, -10, 3))
        self.assertEqual(py.floors, [1040.0])
        self.assertIs(py.bodies, s.bodies)
        self.assertEqual(py.gust_listeners, [print])
        self.assertIn("w", py.piles)
        self.assertAlmostEqual(py.mass_ext, 3.0)
        self.assertAlmostEqual(py.mass_balance(), 0.0, delta=1e-9)
        py.step(DT)                                               # 이어서 정상 동작

    def test_bad_input_raises_instead_of_crashing(self):
        s = self.sim()
        c = s._c
        with self.assertRaises(AttributeError):
            c.set_params({"nope": 1.0})
        with self.assertRaises(TypeError):
            c.set_params([1, 2])
        with self.assertRaises((TypeError, ValueError)):
            c.set_surfaces([(1, 2)])
        with self.assertRaises((TypeError, ValueError)):
            c.set_monitors([(1, 2)], None)
        self.assertEqual(c.take_snow(9999, 0, 10, 0.5, 0.3), 0.0)
        c.push_snow(9999, 3, 1.0)
        self.assertIsNone(c.pile_info(9999))
        self.assertEqual(c.pile_cells(9999), [])
        n = len(s.flakes)
        s.step(float("nan"))
        s.step(float("inf"))
        s.step(-1.0)
        s.step(0.0)
        self.assertEqual(len(s.flakes), n)
        for _ in range(5):
            s.step(DT)
        self.assertEqual(s._c.counts()[0], n)

    def test_many_instances_create_and_free(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        for _ in range(30):
            s = NS.NativeSnowSim()
            s.configure(amount=200)
            s.step(DT)
            del s


@unittest.skipIf(SKIP, "_cwnative 모듈 없음")
class TestGlobeParity(unittest.TestCase):
    ITEMS = None

    @classmethod
    def items(cls):
        from snowglobe import catalog as C
        kinds = list(C.DECOR)
        return [{"kind": kinds[0], "x": 30.0, "y": 74.0, "scale": 1.0, "rot": 0},
                {"kind": kinds[1], "x": 60.0, "y": 70.0, "scale": 1.5, "rot": 0},
                {"kind": kinds[2], "x": 48.0, "y": 76.0, "scale": 1.0, "rot": 30},
                {"kind": kinds[min(3, len(kinds) - 1)], "x": 70.0, "y": 78.0, "scale": 1.0, "rot": 0}]

    def cmp(self, a, b):
        sa, sb = a.snapshot(), b.snapshot()
        self.assertEqual(len(sa), len(sb))
        for u, v in zip(sa, sb):
            for i in (0, 1, 3, 5):
                self.assertAlmostEqual(u[i], v[i], delta=TOL)
            self.assertEqual((u[2], u[4]), (v[2], v[4]))
        self.assertEqual(a.counts(), b.counts())
        self.assertEqual(a.rest_count, b.rest_count)
        self.assertAlmostEqual(a.energy, b.energy, delta=TOL)
        self.assertEqual(a.idle, b.idle)

    def scenario(self, amount, decor, frames=800):
        from snowglobe import model as M
        from snowglobe.native_physics import NativeGlobePhysics
        from snowglobe.physics import GlobePhysics
        snow = dict(M.DEFAULT_SNOW, amount=amount)
        random.seed(77)
        py = GlobePhysics(snow, decor)
        nv = NativeGlobePhysics(snow, decor, seed=77)
        py.shake_strength = nv.shake_strength = 1.3
        self.cmp(py, nv)
        shook = False
        for i in range(frames):
            ax = ay = 0.0
            if i == 100:
                self.assertEqual(py.auto_shake(), nv.auto_shake())
                shook = True
            if 400 < i < 430:
                ax, ay = 900 * math.sin(i * 0.7), 500 * math.cos(i * 0.5)
            if i == 600:
                self.assertEqual(py.auto_shake(), nv.auto_shake())
            self.assertEqual(py.shaking, nv.shaking)
            py.step(1 / 60, ax, ay)
            nv.step(1 / 60, ax, ay)
            if i % 100 == 99:
                self.cmp(py, nv)
        self.assertTrue(shook)
        s2 = dict(snow, amount=int(amount * 1.5))
        py.configure(s2)
        nv.configure(s2)
        self.cmp(py, nv)
        s3 = dict(snow, amount=60)
        py.configure(s3)
        nv.configure(s3)
        self.cmp(py, nv)
        py.set_decor(decor[:2])
        nv.set_decor(decor[:2])
        self.cmp(py, nv)
        for _ in range(300):
            py.step(1 / 60)
            nv.step(1 / 60)
        self.cmp(py, nv)
        return py, nv

    def test_no_decor(self):
        self.scenario(200, [])

    def test_with_decor_600(self):
        py, nv = self.scenario(600, self.items())

    def test_flakes_rest_on_decor(self):
        from snowglobe import model as M
        from snowglobe.native_physics import NativeGlobePhysics
        nv = NativeGlobePhysics(dict(M.DEFAULT_SNOW, amount=300), self.items(), seed=5)
        nv.auto_shake()
        for _ in range(600):
            nv.step(1 / 60, 0.0, 0.0)
        raw = nv._c.raw()
        self.assertGreater(sum(1 for r in raw if r[7] and r[8] >= 0), 0)           # 장식 윗면에 쌓인 눈이 있다

    def test_snapshot_format_and_counts(self):
        from snowglobe.native_physics import NativeGlobePhysics
        nv = NativeGlobePhysics(None, [], seed=1)
        snap = nv.snapshot()
        self.assertEqual(len(snap), nv.counts()["total"])
        x, y, kind, ph, rest, depth = snap[0]
        self.assertIn(kind, (0, 1, 2))
        self.assertIsInstance(rest, bool)
        self.assertEqual(set(nv.counts()), {"normal", "big", "sparkle", "rest", "total"})
        self.assertEqual(nv.jolt, (0.0, 0.0))

    def test_make_physics_selection(self):
        from snowglobe import native_physics as NP
        from snowglobe.physics import GlobePhysics
        self.assertIsInstance(NP.make_physics(None, []), NP.NativeGlobePhysics)
        os.environ["CW_SNOW_BACKEND"] = "python"
        try:
            self.assertIs(type(NP.make_physics(None, [])), GlobePhysics)
        finally:
            del os.environ["CW_SNOW_BACKEND"]

    def test_bad_dt_is_ignored(self):
        from snowglobe.native_physics import NativeGlobePhysics
        nv = NativeGlobePhysics(None, [], seed=1)
        before = nv.snapshot()
        for dt in (float("nan"), float("inf"), -1.0, 0.0):
            nv.step(dt, 0.0, 0.0)
        self.assertEqual(nv.snapshot(), before)


class TestLoader(unittest.TestCase):
    def test_force_python_env(self):
        os.environ["CW_SNOW_BACKEND"] = "python"
        try:
            self.assertIsNone(native.load())
            self.assertEqual(native.backend_name(), "python")
        finally:
            del os.environ["CW_SNOW_BACKEND"]

    def test_make_sim_works_without_native(self):
        NS, Rect, SnowSim, SurfaceInfo = _imports()
        saved = dict(native._state)
        try:
            native._state.update(mod=None, tried=True, reason="test")
            s = NS.make_sim()
            self.assertIs(type(s), SnowSim)
            from snowglobe import native_physics as NP
            from snowglobe.physics import GlobePhysics
            self.assertIs(type(NP.make_physics(None, [])), GlobePhysics)
        finally:
            native._state.update(saved)

    def test_version_mismatch_is_rejected(self):
        saved = dict(native._state)
        class Old:
            __version__ = "0.0.1"
        import types
        fake = types.ModuleType("_cwnative")
        fake.__version__ = "0.0.1"
        old_mod = sys.modules.get("_cwnative")
        try:
            sys.modules["_cwnative"] = fake
            native._state.update(mod=None, tried=False, reason="")
            self.assertIsNone(native.load())
            self.assertIn("버전", native.reason())
        finally:
            if old_mod is not None:
                sys.modules["_cwnative"] = old_mod
            else:
                sys.modules.pop("_cwnative", None)
            native._state.update(saved)


def _fuzz_once(seed: int, iters: int) -> int:
    """무작위 연산(비정상 값 포함)을 섞어 호출해도 프로세스가 죽지 않고, 오류는 Python 예외로만 나오는지. 처리한 예외 수를 돌려준다."""
    from snow.physics import Rect, SurfaceInfo
    from snow.native_sim import NativeSnowSim
    from snowglobe import model as M, catalog as C
    from snowglobe.native_physics import NativeGlobePhysics
    errs = {}
    rr=random.Random(seed)
    def tolerate(fn):
        try: fn()
        except (ValueError, RuntimeError, MemoryError, TypeError, OverflowError) as e: errs[type(e).__name__+":"+str(e)[:40]]=errs.get(type(e).__name__+":"+str(e)[:40],0)+1
    def rnd_val():
        return rr.choice([rr.uniform(-3000,5000), 0.0, -0.0, 1e-9, 1e9, 1e300, -1e300, float("nan"), float("inf"), float(rr.randint(-5,5))])
    s=NativeSnowSim(seed=seed); s.set_bounds(Rect(0,0,1920,1080)); s.configure(amount=500, accumulate=70, accumulate_rate=100)
    keys=["a","b","c",("deco",1),5,"x"]
    for it in range(iters):
        op=rr.randrange(14)
        if op<4:
            for _ in range(rr.randrange(1,8)): s.step(rr.choice([1/30,1/60,0.2,0.0,-1,1e-6,float("nan")]))
        elif op==4:
            infos=[]
            for k in rr.sample(keys, rr.randrange(0,5)):
                L=rr.choice([rr.uniform(-500,2500), rnd_val()]); T=rr.choice([rr.uniform(0,1200), rnd_val()]); W=rr.choice([rr.uniform(-50,900), 0.0, 1.0, rnd_val()])
                R=L+W if math.isfinite(L) and math.isfinite(W) else rnd_val()
                segs=rr.choice([[(L,R)],[],[(L,L+10),(L+20,R)],[(rnd_val(),rnd_val())]])
                infos.append(SurfaceInfo(k,L,T,R,segs,segs,[]))
            tolerate(lambda: s.set_surfaces(infos))
        elif op==5:
            tolerate(lambda: setattr(s,"cell",rr.choice([2,3,4,6,8,1,0.5,float("nan")])))
            tolerate(lambda: s.set_bounds(Rect(rr.choice([0,-100,rnd_val()]),0,rr.choice([1920,3840,50,rnd_val()]),rr.choice([1080,200,rnd_val()]))))
        elif op==6:
            n=rr.randrange(0,3); rects=[(i*1920,0,(i+1)*1920+rr.choice([0,-1920,50]),rr.choice([1080,rnd_val()])) for i in range(n)]
            tolerate(lambda: s.set_monitors(rects, rr.choice([None,[rr.uniform(900,1080) for _ in rects],[1000.0]*max(0,len(rects)-1)])))
        elif op==7:
            tolerate(lambda: s.set_floors([rr.choice([1000.0,1080.0,float("nan"),rnd_val()]) for _ in s.monitors]))
        elif op==8:
            tolerate(lambda: s.configure(**{rr.choice(["amount","speed","size","accumulate","wind_dir","wind_strength","blizzard","gust_on","temperature","cursor_on","cursor_radius","max_height","max_particles"]): rr.choice([0,1,50,100,1500,-5,0.5,rnd_val()])}))
        elif op==9:
            tolerate(lambda: s.set_cursor(rr.choice([None,(rr.uniform(0,1920),rr.uniform(0,1080)),(rnd_val(),rnd_val())]), rr.choice([1/30,0.0,rnd_val()])))
        elif op==10:
            for p in list(s.piles.values()):
                tolerate(lambda: s.take_snow(p, rr.randint(-5,500), rr.randint(-5,500), rr.choice([0.3,1.0,-1,2,rnd_val()]), rr.choice([0.0,0.3,rnd_val()])))
                tolerate(lambda: s.push_snow(p, rr.randint(-5,500), rr.choice([1.0,-1.0,0.0,rnd_val()])))
        elif op==11:
            tolerate(s.reset if rr.random()<0.5 else s.clear_piles)
        elif op==12:
            tolerate(lambda: s.trigger_gust(rr.choice([None,0.5,rnd_val()]), rr.choice([None,45.0,rnd_val()])))
        else:
            tolerate(s.render_flakes); tolerate(s.render_parcels)
            for p in list(s.piles.values()): tolerate(lambda: (p.cells, p.left, p.right, p.segments, p.visible_at(rr.uniform(0,2000))))
        if it%50==0: s.step(1/30)
    # 스노우볼
    items=[{"kind":k,"x":rr.uniform(10,80),"y":rr.uniform(60,80),"scale":rr.choice([0.5,1.0,2.0]),"rot":rr.choice([0,30,90])} for k in list(C.DECOR)[:6]]
    g=NativeGlobePhysics(dict(M.DEFAULT_SNOW,amount=600), items, seed=seed)
    for it in range(iters):
        op=rr.randrange(6)
        if op<3:
            for _ in range(rr.randrange(1,6)): tolerate(lambda: g.step(rr.choice([1/60,1/30,0.5,0.0,float("nan"),-1]), rr.choice([0.0,900.0,-900.0,rnd_val()]), rr.choice([0.0,500.0,rnd_val()])))
        elif op==3: tolerate(lambda: g.configure(dict(M.DEFAULT_SNOW, amount=rr.choice([0,10,200,600,900]), size=rr.choice([0.5,1.0,2.0]))))
        elif op==4: tolerate(lambda: g.set_decor(rr.sample(items, rr.randrange(0,len(items)+1))))
        else: tolerate(g.auto_shake); g.snapshot(); g.counts()
    return sum(errs.values())


@unittest.skipIf(SKIP, "_cwnative 모듈 없음")
class TestFuzz(unittest.TestCase):
    def test_random_operations_never_crash(self):
        for seed in (1, 2, 3):
            _fuzz_once(seed, 120)


if __name__ == "__main__":
    unittest.main()
