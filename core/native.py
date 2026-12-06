"""C++ 눈 물리 확장 모듈(_cwnative) 로더.

- 모듈이 없거나 버전이 맞지 않거나 불러오는 중 오류가 나면 None 을 돌려주고, 호출한 쪽(snow.native_sim / snowglobe.native_physics)은
  기존 Python 엔진으로 실행한다. 사용자에게는 아무 변화가 없고 로그에만 이유가 남는다.
- 환경변수 CW_SNOW_BACKEND=python 이면 C++ 모듈이 있어도 쓰지 않는다 (비교 측정·문제 진단용).
"""
from __future__ import annotations

import os

from .logger import get_logger

log = get_logger("native")

EXPECTED_VERSION = "2.1.0"          # _cwnative.__version__ 과 같아야 한다 (낡은 .pyd 가 섞이는 것을 막는다)

_state = {"mod": None, "tried": False, "reason": ""}


def forced_python() -> bool:
    return os.environ.get("CW_SNOW_BACKEND", "").strip().lower() == "python"


def load():
    """_cwnative 모듈 또는 None."""
    if forced_python():
        _state["reason"] = "CW_SNOW_BACKEND=python"
        return None
    if not _state["tried"]:
        _state["tried"] = True
        try:
            import _cwnative
            ver = getattr(_cwnative, "__version__", None)
            if ver != EXPECTED_VERSION:
                raise ImportError("모듈 버전 %s (필요 %s)" % (ver, EXPECTED_VERSION))
            _state["mod"] = _cwnative
            log.info("C++ 눈 물리 엔진을 사용합니다 (_cwnative %s)", ver)
        except Exception as e:                      # ImportError 뿐 아니라 DLL 로드 실패 등 모두
            _state["reason"] = "%s: %s" % (type(e).__name__, e)
            log.warning("C++ 눈 물리 모듈을 불러오지 못해 Python 엔진으로 실행합니다 (%s)", _state["reason"])
    return _state["mod"]


def available() -> bool:
    return load() is not None


def backend_name() -> str:
    return "native" if load() is not None else "python"


def reason() -> str:
    return _state["reason"]
