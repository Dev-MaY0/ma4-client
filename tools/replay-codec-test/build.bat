@echo off
rem Builds the offline test of the replay packet codec (src/client/misc/ReplayCodec.*): run it from an x64 Native Tools prompt.
rem   build.bat                    -> out\codectest.exe
rem   out\codectest.exe [dir]      -> runs over every .ma4pkt in dir (default %LOCALAPPDATA%\ma4\Replays) and probe.cap
set SRC=%~dp0..\..\src
if not exist "%~dp0out" mkdir "%~dp0out"
cd /d "%~dp0out"
cl /nologo /EHsc /std:c++latest /utf-8 /O2 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I "%SRC%" "%~dp0test.cpp" "%SRC%\client\misc\ReplayCodec.cpp" /Fe:codectest.exe /link Cabinet.lib
