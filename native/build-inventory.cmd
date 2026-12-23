@echo off
setlocal
cd /d "%~dp0" || exit /b 1
rem Reproduce build-pair's Release profiles in private build trees. Never deploy.
set "CMAKE=%CD%\.toolchain\cmake\bin\cmake.exe"
set "NINJA=%CD%\.toolchain\ninja\ninja.exe"
set "OUT=build\inventory"
setlocal
call .toolchain\emsdk\emsdk_env.bat >nul 2>&1 || exit /b 1
"%CMAKE%" -S wasm -B "%OUT%\wasm" -G Ninja ^
  -DCMAKE_TOOLCHAIN_FILE="%CD%\.toolchain\emsdk\upstream\emscripten\cmake\Modules\Platform\Emscripten.cmake" ^
  -DCMAKE_MAKE_PROGRAM="%NINJA%" -DCMAKE_BUILD_TYPE=Release -DFRAME_WASM_OPT_LEVEL=O3 ^
  -DCMAKE_EXE_LINKER_FLAGS_RELEASE=--emit-symbol-map || exit /b 1
"%CMAKE%" --build "%OUT%\wasm" --target frame_core_io_wasm --parallel 10 || exit /b 1
endlocal
call .toolchain\msvc\env.cmd || exit /b 1
"%CMAKE%" -S . -B "%OUT%\desktop" -G Ninja ^
  -DCMAKE_MAKE_PROGRAM="%NINJA%" -DCMAKE_BUILD_TYPE=Release -DFRAME_STATIC_CRT=ON ^
  -DCMAKE_C_COMPILER=cl.exe -DCMAKE_CXX_COMPILER=cl.exe ^
  "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /MAP" || exit /b 1
"%CMAKE%" --build "%OUT%\desktop" --target frame_native frame_hub --parallel 10 || exit /b 1
