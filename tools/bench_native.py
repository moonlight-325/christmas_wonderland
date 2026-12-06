"""Python 엔진 vs C++ 엔진 성능 비교 (PySide6 불필요).

    python tools/bench_native.py                 # 두 엔진을 각각 별도 프로세스에서 같은 조건으로 재고 비교표를 출력
    python tools/bench_native.py --json out.json # 결과를 JSON 으로도 저장
    python tools/bench_native.py --quick         # 짧게 (확인용)

측정 항목: 물리 계산 시간(step) / 한 프레임 처리 시간(step + 그리기 쪽이 하는 데이터 읽기) / 프레임 시간 안정성(p95·p99·최대·표준편차) /
CPU 사용률(프로세스 CPU 시간 기준, 앱의 눈 갱신 30Hz · 스노우볼 60Hz 가정) / 메모리(RSS 증가).
Qt 그리기(drawPixmap/fillRect) 비용은 두 엔진이 같고 여기서 재지 않는다 -> 실제 FPS 는 앱의 [프레임 요약] 로그로 따로 비교해야 한다.
"""
from __future__ import annotations

import argparse
import json
import math
import os
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))

DT = 1 / 30


def rss_kb() -> int:
    try:
        if sys.platform == "win32":
            import ctypes
            from ctypes import wintypes

            class PMC(ctypes.Structure):
                _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD), ("PeakWorkingSetSize", ctypes.c_size_t),
                            ("WorkingSetSize", ctypes.c_size_t), ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                            ("QuotaPagedPoolUsage", ctypes.c_size_t), ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                            ("QuotaNonPagedPoolUsage", ctypes.c_size_t), ("PagefileUsage", ctypes.c_size_t),
                            ("PeakPagefileUsage", ctypes.c_size_t)]
            pmc = PMC()
            pmc.cb = ctypes.sizeof(pmc)
            h = ctypes.windll.kernel32.GetCurrentProcess()
            ctypes.windll.psapi.GetProcessMemoryInfo(h, ctypes.byref(pmc), pmc.cb)
            return int(pmc.WorkingSetSize // 1024)
        with open("/proc/self/statm") as f:
            return int(f.read().split()[1]) * (os.sysconf("SC_PAGE_SIZE") // 1024)
    except Exception:
        return 0


def stats(ms: list, cpu_ms: float) -> dict:
    s = sorted(ms)
    n = len(s)
    return {"mean": statistics.mean(s), "p50": s[n // 2], "p95": s[int(n * 0.95)], "p99": s[int(n * 0.99)], "max": s[-1],
            "std": statistics.pstdev(s), "cpu_ms": cpu_ms}


# ----------------------------------------------------------------------------- 데스크톱 눈
DESKTOP = [
    # (이름, amount, max_particles, 눈보라/돌풍/커서)
    ("눈 220 (기본)", 220, 1500, False),
    ("눈 500", 500, 1500, False),
    ("눈 1000", 1000, 1500, False),
    ("눈 1500 + 눈보라·돌풍·커서", 1500, 1500, True),
    ("눈 2000 + 눈보라·돌풍·커서", 2000, 2000, True),
    ("눈 4000 (한도 밖 스트레스)", 4000, 4000, True),
]


def surfaces(i, SurfaceInfo):
    t = i * DT
    out = []
    for k, (l, top, w) in enumerate([(100, 300, 500), (700, 260, 420), (1250, 420, 300), (300, 700, 600), (1000, 760, 500)]):
        L = l + (30 * math.sin(t * 0.9) if k == 0 else 0)
        out.append(SurfaceInfo(("w", k), L, top, L + w, [(L, L + w)], [(L, L + w)], []))
    return out


def desktop_worker(backend: str, frames: int, warm: int) -> list:
    from snow.physics import Rect, SnowSim, SurfaceInfo
    results = []
    for name, amount, maxp, heavy in DESKTOP:
        if backend == "native":
            from snow.native_sim import NativeSnowSim as Cls
        else:
            Cls = SnowSim
        r0 = rss_kb()
        sim = Cls(seed=1)
        sim.cell = 3
        sim.set_bounds(Rect(0, 0, 1920, 1080))
        cfg = dict(amount=amount, max_particles=maxp, accumulate=60, accumulate_rate=100, temperature=-5, wind_strength=25)
        if heavy:
            cfg.update(blizzard=1.0, gust_on=True, gust_interval=6.0, wind_strength=70, cursor_on=True, cursor_strength=0.9)
        sim.configure(**cfg)
        piles_seen = {}
        step_ms, frame_ms = [], []
        c0 = time.process_time()
        for i in range(warm + frames):
            if i % 3 == 0:
                sim.set_surfaces(surfaces(i, SurfaceInfo))
            if heavy:
                sim.set_cursor((900 + 500 * math.cos(i * 0.12), 420 + 120 * math.sin(i * 0.2)), DT)
            if i == warm:
                c0 = time.process_time()
            t0 = time.perf_counter()
            sim.step(DT)
            t1 = time.perf_counter()
            # 오버레이가 매 프레임 하는 데이터 읽기를 흉내 (그리는 호출 자체는 제외)
            acc = 0.0
            rf = getattr(sim, "render_flakes", None)
            if rf is not None:
                xs, ys, angs, tiers, alphas = rf()
                for x, y, a, t, al in zip(xs, ys, angs, tiers, alphas):
                    acc += x
                for x, y, c in zip(*sim.render_parcels()):
                    acc += x
            else:
                for f in sim.flakes:
                    x, y, a, t, al = f.x, f.y, f.angle, f.tier, f.alpha
                    acc += x
                for f in sim.parcels:
                    x, y, c = f.x, f.y, f.carry
                    acc += x
            for key, p in sim.piles.items():
                cells = p.cells
                left, top, cell, segs = p.left, p.top, p.cell, p.draw_segments
                old = piles_seen.get(key)
                if old != cells:
                    piles_seen[key] = list(cells)
            t2 = time.perf_counter()
            if i >= warm:
                step_ms.append((t1 - t0) * 1000)
                frame_ms.append((t2 - t0) * 1000)
        cpu = (time.process_time() - c0) * 1000 / frames
        results.append({"name": name, "flakes": len(sim.flakes), "parcels": len(sim.parcels), "step": stats(step_ms, cpu),
                        "frame": stats(frame_ms, cpu), "rss_kb": rss_kb() - r0})
        del sim
    return results


# ----------------------------------------------------------------------------- 스노우볼
GLOBES = [("스노우볼 1개, 눈 600", 1, 600), ("스노우볼 12개, 눈 200", 12, 200), ("스노우볼 12개, 눈 600", 12, 600)]


def globe_worker(backend: str, secs: float) -> list:
    import snowglobe.model as M
    results = []
    for name, n, amount in GLOBES:
        if backend == "native":
            from snowglobe.native_physics import NativeGlobePhysics as Cls
        else:
            from snowglobe.physics import GlobePhysics as Cls
        snow = dict(M.DEFAULT_SNOW, amount=amount)
        r0 = rss_kb()
        globes = [Cls(snow, []) for _ in range(n)]
        dt = 1 / 30
        step_ms, frame_ms = [], []
        c0 = time.process_time()
        shake_s = 1.5
        for i in range(int((shake_s + secs) / dt)):
            ax = (900 * (1 if int(i * dt * 6) % 2 else -1)) if i * dt < shake_s else 0
            t0 = time.perf_counter()
            for g in globes:
                g.step(dt, ax, 0)
            t1 = time.perf_counter()
            for g in globes:                                  # 매니저가 step 뒤에 렌더러로 넘기는 스냅샷
                g.snapshot()
            t2 = time.perf_counter()
            step_ms.append((t1 - t0) * 1000)
            frame_ms.append((t2 - t0) * 1000)
        cpu = (time.process_time() - c0) * 1000 / len(step_ms)
        total = globes[0].counts()["total"] if backend == "native" else len(globes[0].flakes)
        results.append({"name": name, "flakes": total, "step": stats(step_ms, cpu), "frame": stats(frame_ms, cpu), "rss_kb": rss_kb() - r0})
        del globes
    return results


def worker(backend: str, quick: bool):
    out = {"backend": backend,
           "desktop": desktop_worker(backend, 120 if quick else 300, 60 if quick else 120),
           "globe": globe_worker(backend, 2.0 if quick else 6.0)}
    print("@@JSON@@" + json.dumps(out))


# ----------------------------------------------------------------------------- 비교표
def run_worker(backend: str, quick: bool) -> dict:
    env = dict(os.environ)
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    cmd = [sys.executable, str(Path(__file__).resolve()), "--worker", backend] + (["--quick"] if quick else [])
    p = subprocess.run(cmd, capture_output=True, text=True, env=env)
    for line in p.stdout.splitlines():
        if line.startswith("@@JSON@@"):
            return json.loads(line[8:])
    raise RuntimeError("worker 실패 (%s):\n%s\n%s" % (backend, p.stdout[-500:], p.stderr[-1500:]))


def table(py: dict, nv: dict, key: str, title: str, hz: int):
    print(f"\n### {title}")
    print("| 시나리오 | 눈송이 | Python 평균 | C++ 평균 | 배율 | Python p95 | C++ p95 | Python 최대 | C++ 최대 | Python 표준편차 | C++ 표준편차 | Python CPU% | C++ CPU% | Python 메모리+MB | C++ 메모리+MB |")
    print("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
    for a, b in zip(py[key], nv[key]):
        sa, sb = a["step" if title.startswith("물리") else "frame"], b["step" if title.startswith("물리") else "frame"]
        cpa, cpb = a["step"]["cpu_ms"] * hz / 10, b["step"]["cpu_ms"] * hz / 10     # ms/frame * Hz / 1000 * 100 = %
        print(f"| {a['name']} | {a['flakes']} | {sa['mean']:.3f} ms | {sb['mean']:.3f} ms | **{sa['mean'] / max(sb['mean'], 1e-9):.1f}x** | "
              f"{sa['p95']:.3f} | {sb['p95']:.3f} | {sa['max']:.2f} | {sb['max']:.2f} | {sa['std']:.3f} | {sb['std']:.3f} | "
              f"{cpa:.1f}% | {cpb:.1f}% | {a['rss_kb'] / 1024:.1f} | {b['rss_kb'] / 1024:.1f} |")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worker", choices=("python", "native"))
    ap.add_argument("--json")
    ap.add_argument("--quick", action="store_true")
    a = ap.parse_args()
    if a.worker:
        worker(a.worker, a.quick)
        return
    from core import native
    if native.load() is None:
        print("C++ 모듈(_cwnative)을 불러올 수 없어 비교할 수 없습니다:", native.reason() or "빌드 필요: python setup_native.py build_ext --inplace")
        sys.exit(1)
    print("Python 엔진 측정 중 ..."); py = run_worker("python", a.quick)
    print("C++ 엔진 측정 중 ..."); nv = run_worker("native", a.quick)
    print(f"\n환경: Python {sys.version.split()[0]} / {sys.platform} / CPU 코어 {os.cpu_count()}")
    table(py, nv, "desktop", "물리 계산 시간 (SnowSim.step) - 데스크톱 눈 (CPU%: 앱의 눈 갱신 30Hz 기준 한 코어 대비)", 30)
    table(py, nv, "desktop", "한 프레임 처리 시간 (step + 그리기 쪽 데이터 읽기) - 데스크톱 눈", 30)
    table(py, nv, "globe", "물리 계산 시간 (GlobePhysics.step) - 스노우볼 (CPU%: 30Hz 기준)", 30)
    table(py, nv, "globe", "한 프레임 처리 시간 (step + snapshot) - 스노우볼", 30)
    if a.json:
        Path(a.json).write_text(json.dumps({"python": py, "native": nv}, ensure_ascii=False, indent=1), encoding="utf-8")


if __name__ == "__main__":
    main()
