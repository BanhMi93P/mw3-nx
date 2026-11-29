@echo off
rem Configure + build the Windows (PC) app for mw3-nx SP.
rem Usage: tools\build_pc.bat [extra cmake --build args]
call "%~dp0pc_env.bat" || exit /b 1
set "ROOT=%~dp0.."
if "%BUILD_DIR%"=="" set "BUILD_DIR=%ROOT%\app\out\pc"
if "%REXSDK_DIR%"=="" set "REXSDK_DIR=%ROOT%\sdk"
if "%RENUT%"=="" set "RENUT=ON"
if "%XENOS_DXIL%"=="" set "XENOS_DXIL=OFF"
if "%EARLY_ALPHA%"=="" set "EARLY_ALPHA=OFF"
if not exist "%ROOT%\app\generated\rexglue.cmake" (
  echo build_pc: no app\generated\rexglue.cmake: running codegen and post_codegen first
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0codegen.ps1" || exit /b 1
  python "%~dp0post_codegen.py" || exit /b 1
)
if not exist "%BUILD_DIR%\CMakeCache.txt" (
  cmake -S "%ROOT%\app" -B "%BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release %REX_CMAKE_COMPILERS% -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_USE_D3D12=ON -DREXGLUE_USE_VULKAN=ON "-DREXSDK_DIR=%REXSDK_DIR%" -DBANJO_RENUT_RENDERER=%RENUT% -DRENUT_XENOS_DXIL=%XENOS_DXIL% -DBANJO_RENUT_EARLY_ALPHA=%EARLY_ALPHA% || exit /b 1
)
cmake --build "%BUILD_DIR%" -j 14 %*
