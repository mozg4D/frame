@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
call "%ROOT%\.toolchain\msvc\env.cmd"

set "CFG=%~1"
if "%CFG%"=="" set "CFG=RelWithDebInfo"
set "BDIR=%ROOT%\build\%CFG%"

cmake -S "%ROOT%" -B "%BDIR%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=%CFG% ^
  -DCMAKE_C_COMPILER=cl.exe ^
  -DCMAKE_CXX_COMPILER=cl.exe || exit /b 1

cmake --build "%BDIR%" --parallel || exit /b 1
echo [OK] Build succeeded: %BDIR%
