@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

set "PROFILE=%~1"
if "%PROFILE%"=="" set "PROFILE=balanced"

set "OPT_LEVEL=Os"
if /I "%PROFILE%"=="speed" set "OPT_LEVEL=O3"
if /I "%PROFILE%"=="balanced" set "OPT_LEVEL=Os"
if /I "%PROFILE%"=="size" set "OPT_LEVEL=Oz"

set "CMAKE=%ROOT%\.toolchain\cmake\bin\cmake.exe"
set "NINJA=%ROOT%\.toolchain\ninja\ninja.exe"
set "EMSDK=%ROOT%\.toolchain\emsdk"
set "EM_TOOLCHAIN=%EMSDK%\upstream\emscripten\cmake\Modules\Platform\Emscripten.cmake"
set "BDIR=%ROOT%\out\wasm-%PROFILE%"

if not exist "%EM_TOOLCHAIN%" (
  echo [ERR] Emscripten toolchain missing at %EM_TOOLCHAIN%
  exit /b 1
)

call "%EMSDK%\emsdk_env.bat" >nul 2>&1
if errorlevel 1 exit /b 1
rem emsdk_env clears EM_CACHE. Allow concurrent worktrees to isolate compiler output.
if defined FRAME_EM_CACHE set "EM_CACHE=%FRAME_EM_CACHE%"

rem Keep the final symbol map beside the module for the release inventory.
set "MAP_FLAG="
if /I "%~2"=="--deploy" set "MAP_FLAG=-DCMAKE_EXE_LINKER_FLAGS_RELEASE=--emit-symbol-map"
"%CMAKE%" -S "%ROOT%\wasm" -B "%BDIR%" -G Ninja ^
  -DCMAKE_TOOLCHAIN_FILE="%EM_TOOLCHAIN%" ^
  -DCMAKE_MAKE_PROGRAM="%NINJA%" ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DFRAME_WASM_OPT_LEVEL=%OPT_LEVEL% %MAP_FLAG% || exit /b 1

"%CMAKE%" --build "%BDIR%" --parallel || exit /b 1
echo [OK] WASM build succeeded (%PROFILE% / -%OPT_LEVEL%): %BDIR%

if /I "%~2"=="--deploy" (
  python "%ROOT%\cmake\deploy_wasm.py" "%BDIR%\frame_core_io_wasm.wasm" || exit /b 1
)
