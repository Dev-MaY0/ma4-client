@echo off
rem Builds worldexport.exe: writes a real Minecraft world folder from the harness' synthetic world (tests ReplayWorldExport).
rem Run it from an "x64 Native Tools Command Prompt for VS" so that cl.exe is available.
set SRC=%~dp0..\..\src
if not exist "%~dp0out" mkdir "%~dp0out"
cd /d "%~dp0out"
cl /nologo /EHsc /std:c++latest /utf-8 /O2 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I "%SRC%" "%~dp0worldexport.cpp" "%SRC%\client\misc\ReplayWorldExport.cpp" "%SRC%\client\misc\ReplayFile.cpp" /Fe:worldexport.exe
