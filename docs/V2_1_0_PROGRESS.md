# v2.1.0 진행 기록 — 눈 물리 엔진 C++ 전환

## 범위
- 전환: 데스크톱 눈 `SnowSim`(physics/matter/melt/bodies) 전체, 스노우볼 `GlobePhysics`.
- 유지(Python): 눈사람 월드 공 물리(`snowman/world.py`, 0.4ms/공 12개, 마우스·UI 결합), UI, 렌더링, 날씨, 설정, 사운드.
- 분석 결과: 사용자 로그의 평균 프레임 간격 88ms 중 눈 계산은 평균 1.4ms. 지연 원인은 창 합성(`UpdateLayeredWindow`/DWM) 대기라 데스크톱 눈 전환만으로 FPS 가 오른다고 단정할 수 없다. 가장 큰 계산 부하는 스노우볼(12개×600개에서 평균 20ms, 최대 90ms).

## 변경 파일
신규: `native/{pyrandom.hpp,snow_core.hpp,globe_core.hpp,cwnative.cpp}`, `setup_native.py`, `core/native.py`, `snow/native_sim.py`, `snowglobe/native_physics.py`, `tools/bench_native.py`, `tools/check_native.py`, `tests/test_native.py`, 이 문서.
수정: `snow/engine.py`(sim 생성, C++ 오류 시 Python 엔진 전환), `snow/overlay.py`(C++ 엔진일 때 배치 읽기 분기 추가, 기존 Python 경로는 그대로), `snowglobe/manager.py`(생성 한 줄), `core/version.py`, `build.bat`, `ChristmasWonderland.spec`, `.gitignore`, README 3종, `tests/test_v200.py`, `tests/test_v200_snow_layers.py`(버전 기대값).
수정하지 않음: `snow/{physics,matter,melt,bodies,surfaces,diag}.py`, `snowglobe/physics.py`, `snowman/`, `settings/`, `weather/`, `audio/`, `decor/`, `clockface/`, `widget/`, `advent/`, `desktop/`(원본에 남아 있는 미사용 폴더).

## 확인한 것 (샌드박스: Linux, g++ 13, Python 3.12)
- 난수 열·`float //`/`%`·`hash((round, round)) % 628` 이 Python 과 일치.
- C++ 상수가 원본 Python 상수와 일치(데스크톱 눈 전부, 스노우볼 전부).
- 같은 시드 비교: 정지 창/움직이는 창/격렬한 창 이동+창 사라짐/바람·돌풍·눈보라/녹음/2모니터+바닥/눈사람 API/reset/clear 에서 눈송이·눈더미·덩어리·보관함·질량 장부 일치, 스노우볼 흔들기·설정 변경·장식 변경 일치(전부 비트 동일 또는 1e-9 이내, 커서만 1e-13).
- 신규 `tests/test_native.py` 31개(퍼저 제외)가 어서션 빌드와 ASAN+UBSan 빌드에서 통과. 기존 테스트 결과는 원본과 동일(원본에도 있던 실패: `test_stage6_ui` 3건은 PySide6 부재, `test_v197`·`test_v200` 각 일부는 문서·`desktop/` 폴더 불일치).
- 무작위 연산 퍼징(비정상 값 포함) 시드 1~6: ASAN+UBSan 오류 없음.
- 성능(`tools/bench_native.py`, 릴리스 빌드): 위 README_KR 변경 이력 참고.

## 확인하지 못했거나 실행하지 않은 것 (구분)
- **Windows MSVC 빌드, PyInstaller EXE 생성·실행, 실제 FPS·프레임 안정성, Windows CPU/메모리**: 샌드박스에 없어서 실행하지 못했다. `build.bat`/`setup_native.py` 의 MSVC 경로(`/MT /O2 /fp:precise`)는 코드만 작성했고 테스트하지 않았다.
- PySide6 가 필요한 테스트와 `overlay.py`/`engine.py` 의 새 분기(Qt 의존)는 실행하지 못했다(문법 검사만).
- 안전장치(포화 변환·유한성 검사·눈더미 크기 상한)를 넣은 **뒤에는** 어서션/ASAN 로 `tests/test_native.py` 전체를 다시 돌리지 않았고, 퍼저 테스트(`TestFuzz`)는 정식 테스트로 편입한 뒤 실행하지 않았다(퍼저 스크립트 자체는 시드 1~6 통과). 성능 수치도 이 수정 이전 빌드에서 측정했다. 사용자 PC 에서 `python -m unittest tests.test_native -v` 와 `python tools/bench_native.py` 를 한 번 실행해 확인해야 한다.
- 장시간 메모리 누수 측정은 하지 않았다(소유권은 RAII 컨테이너/shared_ptr, 인스턴스 생성·해제는 테스트에서 반복).

## Windows 에서 확인할 순서
1. `build.bat` (빌드 PC 에 Visual Studio Build Tools 필요). 경고 없이 `C++ 엔진 사용 가능` 이 나오는지.
2. `python -m unittest tests.test_native -v`, `python tools/bench_native.py`.
3. EXE 실행 후 `data\app.log` 에 `C++ 눈 물리 엔진을 사용합니다` 가 있는지, 눈 쌓임·창 이동·눈사람·스노우볼이 이전과 같은지, `[프레임 요약]` 의 FPS 를 `CW_SNOW_BACKEND=python` 실행과 비교.
4. 배포 폴더에 `_cwnative*.pyd` 가 포함됐는지(`build.bat` 마지막에 `dir` 로 표시).

## 추가 수정: PyInstaller EXE 에서 실시간 로그 창이 비어 있는 문제 (v2.1.0 이전부터 있던 문제)
- 증상: 빌드한 EXE 에서 설정 > 일반 > '실시간 로그 보기'가 빈 창만 띄움 (소스 실행에서는 정상).
- 원인(추정, Windows 에서 미확인): `open_log_console()` 이 `Popen(..., stdin=DEVNULL)` 로 표준 핸들을 지정해서 파이썬이 `STARTF_USESTDHANDLES` 를 켠다. 콘솔 없는 창 모드 EXE 는 부모의 stdout/stderr 가 유효하지 않아 새 콘솔의 PowerShell 이 출력 핸들을 잃는다.
- 수정: `core/logviewer.py` 에서 `stdin=` 지정을 제거(표준 핸들을 하나도 넘기지 않음), `tests/test_logviewer.py` 에 `stdin` 미지정 확인 추가. 문법만 검사했고 Windows EXE 에서는 실행해 보지 못했다.
