@echo off
rem Builds the standalone World renderer test (no UI): worldtest.exe <out-dir> | --bench
rem Run it from an "x64 Native Tools Command Prompt for VS" so that cl.exe is available.
set SRC=%~dp0..\..\src
set JSON=%~dp0..\..\out\build\x64-release\_deps\json-src\single_include
if not exist "%~dp0out" mkdir "%~dp0out"
cd /d "%~dp0out"
cl /nologo /EHsc /std:c++latest /utf-8 /O2 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I "%SRC%" /I "%JSON%" "%~dp0worldtest.cpp" "%SRC%\client\screen\ios\IosReplayWorld.cpp" "%SRC%\client\screen\ios\IosWorldAssets.cpp" /Fe:worldtest.exe /link windowscodecs.lib ole32.lib user32.lib
