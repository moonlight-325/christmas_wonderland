"""C++ 눈 물리 확장 모듈(_cwnative) 빌드 스크립트.

    python setup_native.py build_ext --inplace

Windows 에서는 MSVC(Visual Studio Build Tools, "C++ 빌드 도구")가 필요하다. 사용자 PC(실행하는 쪽)에는 필요 없다.
정적 CRT(/MT)로 링크해 VC++ 재배포 패키지 없이 동작하게 한다. 특정 CPU 명령(AVX 등)은 쓰지 않는다.
"""
import os
import sys

from setuptools import Extension, setup
from setuptools.command.build_ext import build_ext as _build_ext

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join("native", "cwnative.cpp")

if sys.platform == "win32":
    # /utf-8: 소스(UTF-8, BOM 없음)와 실행 문자셋을 UTF-8 로 고정한다. 없으면 한국어 Windows(CP949)에서 한글 주석의
    # 끝 바이트가 줄바꿈을 삼켜 다음 줄이 주석으로 흡수되고, 엉뚱한 문법 오류가 연쇄로 난다(C4819).
    compile_args = ["/utf-8", "/O2", "/std:c++17", "/fp:precise", "/EHsc", "/MT", "/DNDEBUG", "/W3"]
    link_args = []
else:
    compile_args = ["-O2", "-std=c++17", "-ffp-contract=off", "-fno-fast-math", "-fvisibility=hidden"]
    if os.environ.get("CW_NATIVE_ASSERT"):                 # 테스트용: 범위 검사 켜기
        compile_args += ["-D_GLIBCXX_ASSERTIONS", "-g"]
    link_args = []


class BuildExt(_build_ext):
    """distutils 가 기본으로 붙이는 /MD(동적 CRT)를 /MT(정적 CRT)로 바꿔 D9025(옵션 재정의) 경고를 없앤다."""

    def build_extensions(self):
        if self.compiler.compiler_type == "msvc":
            swap = {"/MD": "/MT", "/MDd": "/MTd"}
            for attr in ("compile_options", "compile_options_debug"):
                opts = getattr(self.compiler, attr, None)
                if opts:
                    setattr(self.compiler, attr, [swap.get(o, o) for o in opts])
        super().build_extensions()


setup(
    cmdclass={"build_ext": BuildExt},
    name="_cwnative",
    version="2.1.0",
    ext_modules=[Extension("_cwnative", sources=[SRC], include_dirs=[os.path.join(HERE, "native")],
                           extra_compile_args=compile_args, extra_link_args=link_args, language="c++")],
)
