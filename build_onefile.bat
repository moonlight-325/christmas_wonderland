@echo off
REM ---- find the Python launcher: "py" first, then "python" ----
set "PY="
where py >nul 2>nul && set "PY=py"
if not defined PY where python >nul 2>nul && set "PY=python"
if not defined PY (
  echo [ERROR] Neither "py" nor "python" was found in PATH.
  echo         Install Python 3.13 from python.org ^(tick "Add python.exe to PATH" and "py launcher"^), open a NEW terminal, and run this script again.
  pause
  exit /b 1
)
echo Using: %PY%
REM Build a SINGLE-FILE exe with PyInstaller (onefile). Output: dist\ChristmasWonderland.exe
REM (build.bat makes the folder version instead: dist\ChristmasWonderland\ChristmasWonderland.exe + _internal)
REM Run this script on Windows. PyInstaller cannot build Windows executables on other operating systems.

%PY% -m pip install -r requirements.txt PyInstaller
if errorlevel 1 (
  echo [ERROR] pip install failed - cannot continue.
  pause
  exit /b 1
)

REM ---- C++ snow-physics extension (_cwnative) ----
REM Needs Visual Studio Build Tools ("Desktop development with C++") on THIS build PC only. End users need no compiler
REM and no Visual C++ Redistributable (the extension links the C runtime statically).
REM If the extension cannot be built, the app still builds and runs with the pure-Python snow engine.
%PY% -m pip install setuptools
%PY% setup_native.py build_ext --inplace
if errorlevel 1 (
  echo.
  echo [WARNING] C++ extension build failed - the packaged app will use the Python snow engine.
  echo           Install Visual Studio Build Tools ^(Desktop development with C++^) and run this script again.
) else (
  %PY% tools\check_native.py
)

%PY% -m PyInstaller --noconfirm --clean --onefile --windowed --name ChristmasWonderland ^
  --icon assets\icon.ico ^
  --add-data "assets;assets" ^
  --hidden-import _cwnative ^
  main.py
if errorlevel 1 (
  echo.
  echo [ERROR] PyInstaller failed - no exe was created. See the messages above.
  pause
  exit /b 1
)

REM In a onefile exe the extension is packed inside the exe, so it cannot be listed here.
REM Start the exe once and open data\app.log to see which snow engine (C++ or Python) was loaded.

REM Copy the gifts folder (external Advent Calendar programs) next to the exe if it exists. It is NOT packed into the exe.
REM If it does not exist, create an empty folder instead.
if exist gifts (xcopy /E /I /Y gifts dist\gifts >nul) else (mkdir dist\gifts)

REM The data folder (settings.json and backups) is created next to the executable at runtime.
REM If the installation directory is not writable, the application automatically uses:
REM %APPDATA%\ChristmasWonderland\data

echo.
echo Done: dist\ChristmasWonderland.exe  (keep the gifts folder next to it; data\ is created next to the exe at runtime)
pause