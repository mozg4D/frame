@echo off
setlocal
cd /d "%~dp0.." || exit /b 1
call native\build-wasm.cmd speed --deploy || exit /b 1
call native\.toolchain\msvc\env.cmd || exit /b 1
set "BDIR=native\build\ReleaseStandalone"
set "CMAKE=native\.toolchain\cmake\bin\cmake.exe"
"%CMAKE%" -S native -B "%BDIR%" -G Ninja ^
  -DCMAKE_MAKE_PROGRAM="%CD%\native\.toolchain\ninja\ninja.exe" ^
  -DCMAKE_BUILD_TYPE=Release -DFRAME_STATIC_CRT=ON ^
  "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /MAP" ^
  -DCMAKE_C_COMPILER=cl.exe -DCMAKE_CXX_COMPILER=cl.exe || exit /b 1
"%CMAKE%" --build "%BDIR%" --target frame_native --parallel 10 || exit /b 1
node tests\runtime-pair.mjs --binary="%BDIR%\frame_native.exe" || exit /b 1
node tests\command-contract.mjs --binary="%BDIR%\frame_native.exe" || exit /b 1
node tools\standalone-editor.mjs || exit /b 1
node tests\standalone-editor.mjs --binary="%BDIR%\frame_native.exe" || exit /b 1
copy /Y "%BDIR%\frame_native.exe" Frame.exe >nul || exit /b 1
echo [OK] Frame.exe and the embedded index.html core verified together
