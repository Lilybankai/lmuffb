@echo off
setlocal
rem ---- Build MyFFB with MSVC (Visual Studio Build Tools) ----
set "LMU_SDK=C:\Program Files (x86)\Steam\steamapps\common\Le Mans Ultimate\Support\SharedMemoryInterface"
if not exist "%LMU_SDK%\SharedMemoryInterface.hpp" (
  echo LMU SDK header not found at "%LMU_SDK%". Edit LMU_SDK in build.bat.
  exit /b 1
)

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSDIR="
if not exist build mkdir build
"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > build\vsdir.txt
set /p VSDIR=<build\vsdir.txt
if not defined VSDIR ( echo Visual Studio C++ Build Tools not found. & exit /b 1 )
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1

if not exist build mkdir build
cl /nologo /std:c++17 /O2 /EHsc /W3 /MT /DUNICODE /D_UNICODE /DNOMINMAX ^
   /I"%LMU_SDK%" ^
   src\main.cpp src\engine.cpp src\telemetry.cpp src\wheel.cpp src\vjoy.cpp src\settings.cpp src\realfeel.cpp src\autotune.cpp src\iracing.cpp src\irderive.cpp src\irlead.cpp src\lmuspike.cpp ^
   src\json.cpp src\apex.cpp src\selftest.cpp ^
   /Fo:build\ /Fe:build\MyFFB.exe ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comctl32.lib dinput8.lib dxguid.lib winmm.lib ole32.lib shell32.lib
if errorlevel 1 ( echo BUILD FAILED & exit /b 1 )
echo Built build\MyFFB.exe
