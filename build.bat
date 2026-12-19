@echo off
set "PATH=C:\RE\tools\mingw64\bin;C:\Program Files\CMake\bin;%PATH%"
cd /d "%~dp0"
if exist build rmdir /s /q build
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="C:/RE/tools/mingw64/bin/gcc.exe" -DCMAKE_CXX_COMPILER="C:/RE/tools/mingw64/bin/g++.exe" -DCMAKE_MAKE_PROGRAM="C:/Users/dolbo/AppData/Local/Microsoft/WinGet/Packages/Ninja-build.Ninja_Microsoft.Winget.Source_8wekyb3d8bbwe/ninja.exe"
if errorlevel 1 exit /b 1
cmake --build build
exit /b %errorlevel%
