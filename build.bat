@echo off
REM Build with PyInstaller (onedir). Output: dist\ChristmasWonderland\ChristmasWonderland.exe
REM Run this script on Windows. PyInstaller cannot build Windows executables on other operating systems.

py -m pip install -r requirements.txt PyInstaller

REM ---- C++ snow-physics extension (_cwnative) ----
REM Needs Visual Studio Build Tools ("Desktop development with C++") on THIS build PC only. End users need no compiler
REM and no Visual C++ Redistributable (the extension links the C runtime statically).
REM If the extension cannot be built, the app still builds and runs with the pure-Python snow engine.
py -m pip install setuptools
py setup_native.py build_ext --inplace
if errorlevel 1 (
  echo.
  echo [WARNING] C++ extension build failed - the packaged app will use the Python snow engine.
  echo           Install Visual Studio Build Tools ^(Desktop development with C++^) and run this script again.
) else (
  py tools\check_native.py
)

py -m PyInstaller --noconfirm --clean --windowed --name ChristmasWonderland ^
  --icon assets\icon.ico ^
  --add-data "assets;assets" ^
  --hidden-import _cwnative ^
  main.py

REM Check that the C++ extension was packaged (no output here = Python engine only).
dir /s /b dist\ChristmasWonderland\_cwnative*.pyd

REM Copy the gifts folder (external Advent Calendar programs) next to the executable if it exists.
REM If it does not exist, create an empty folder instead.
if exist gifts (xcopy /E /I /Y gifts dist\ChristmasWonderland\gifts >nul) else (mkdir dist\ChristmasWonderland\gifts)

REM The data folder (settings.json and backups) is created next to the executable at runtime.
REM If the installation directory is not writable, the application automatically uses:
REM %APPDATA%\ChristmasWonderland\data

pause