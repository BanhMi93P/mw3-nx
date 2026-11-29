@echo off
rem Sets up the Windows host toolchain for building mw3-nx (never writes to C: temp).
set "MW3_REPO_ROOT=%~dp0.."
set "MW3_TEMP=%MW3_REPO_ROOT%\..\temp"
if not exist "%MW3_TEMP%" mkdir "%MW3_TEMP%"
set "TEMP=%MW3_TEMP%"
set "TMP=%MW3_TEMP%"

set "VSROOT=D:\Visual Studio"
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=C:\Program Files\Git\cmd;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;C:\Program Files\LLVM\bin;%PATH%"

for /f "delims=" %%P in ('where python 2^>nul') do if not defined MW3_PYTHON set "MW3_PYTHON=%%P"
if not defined MW3_PYTHON (
  echo pc_env: python not found on PATH
  exit /b 1
)
set "MW3_PYTHON=%MW3_PYTHON:\=/%"

set REX_CMAKE_COMPILERS=-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe -DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe -DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc -DCMAKE_LINKER_TYPE=LLD -DCMAKE_RC_COMPILER=C:/Program Files/LLVM/bin/llvm-rc.exe -DCMAKE_AR=C:/Program Files/LLVM/bin/llvm-ar.exe "-DCMAKE_C_FLAGS=-march=x86-64-v2" "-DCMAKE_CXX_FLAGS=-march=x86-64-v2" "-DPYTHON_EXECUTABLE=%MW3_PYTHON%" "-DPython3_EXECUTABLE=%MW3_PYTHON%"
set "REXGLUE_DUMP_IMAGE=%MW3_REPO_ROOT%\out\renut_image.bin"
