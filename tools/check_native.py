"""C++ 눈 물리 모듈 점검 (PySide6 불필요). 빌드 직후 또는 문제가 있을 때 실행: python tools/check_native.py

모듈을 불러올 수 있는지, 상수가 원본 Python 과 같은지, 두 엔진이 같은 결과를 내는지를 짧게 확인하고 종료 코드로 알려 준다
(0 = C++ 엔진 사용 가능, 1 = Python 엔진으로 실행됨).
"""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from core import native


def main() -> int:
    mod = native.load()
    if mod is None:
        print("C++ 눈 물리 모듈을 사용할 수 없습니다 -> 앱은 Python 엔진으로 실행됩니다.")
        print("  이유:", native.reason() or "(알 수 없음)")
        print("  빌드: python setup_native.py build_ext --inplace  (Windows 는 Visual Studio Build Tools 필요)")
        return 1
    from snow.native_sim import NativeSnowSim, constants_ok as snow_ok
    from snow.physics import Rect, SnowSim
    from snowglobe import model as M
    from snowglobe.native_physics import NativeGlobePhysics, constants_ok as globe_ok
    from snowglobe.physics import GlobePhysics
    import random

    print("모듈:", mod.__file__, "| 버전", mod.__version__, "| Python", sys.version.split()[0])
    ok = True
    for name, flag in (("데스크톱 눈 상수", snow_ok()), ("스노우볼 상수", globe_ok())):
        print(f"  {name} 일치:", "예" if flag else "아니오")
        ok = ok and flag
    py, nv = SnowSim(seed=1), NativeSnowSim(seed=1)
    for s in (py, nv):
        s.configure(amount=300, accumulate=60)
        s.set_bounds(Rect(0, 0, 1920, 1080))
        for _ in range(120):
            s.step(1 / 30)
    xs = nv.render_flakes()[0]
    same = len(py.flakes) == len(xs) and all(abs(f.x - x) < 1e-9 for f, x in zip(py.flakes, xs))
    random.seed(5)
    gp, gn = GlobePhysics(M.DEFAULT_SNOW, []), NativeGlobePhysics(M.DEFAULT_SNOW, [], seed=5)
    gp.auto_shake(); gn.auto_shake()
    for _ in range(120):
        gp.step(1 / 60); gn.step(1 / 60)
    gsame = all(abs(a[0] - b[0]) < 1e-9 and abs(a[1] - b[1]) < 1e-9 for a, b in zip(gp.snapshot(), gn.snapshot()))
    print("  데스크톱 눈: Python 엔진과 결과 일치:", "예" if same else "아니오")
    print("  스노우볼  : Python 엔진과 결과 일치:", "예" if gsame else "아니오")
    ok = ok and same and gsame
    print("C++ 엔진 사용 가능" if ok else "C++ 엔진에 문제가 있어 앱은 Python 엔진을 사용합니다")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
