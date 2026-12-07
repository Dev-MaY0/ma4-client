@echo off
rem Builds the offscreen UI harness for the iOS style toolkit (src/client/screen/ios).
rem Run it from an "x64 Native Tools Command Prompt for VS" so that cl.exe is available.
rem   build.bat            -> builds out\harness.exe
rem   out\harness.exe <output-dir> [path\to\logo.png]   -> renders PNG screenshots of every screen
set SRC=%~dp0..\..\src
set JSON=%~dp0..\..\out\build\x64-release\_deps\json-src\single_include
if not exist "%~dp0out" mkdir "%~dp0out"
cd /d "%~dp0out"
cl /nologo /EHsc /std:c++latest /utf-8 /O2 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I "%SRC%" /I "%JSON%" "%~dp0harness.cpp" "%SRC%\client\screen\ios\IosUi.cpp" "%SRC%\client\screen\ios\IosGlass.cpp" "%SRC%\client\screen\ios\IosCards.cpp" "%SRC%\client\screen\ios\IosReplay3D.cpp" "%SRC%\client\screen\ios\IosReplayWorld.cpp" "%SRC%\client\screen\ios\IosWorldAssets.cpp" "%SRC%\client\screen\ios\IosShellReplayWorld.cpp" "%SRC%\client\screen\ios\IosShellReplay3D.cpp" "%SRC%\client\screen\ios\IosShell.cpp" "%SRC%\client\screen\ios\IosShellReplay.cpp" /Fe:harness.exe /link d3d11.lib d2d1.lib dwrite.lib dxgi.lib windowscodecs.lib ole32.lib user32.lib dxguid.lib
