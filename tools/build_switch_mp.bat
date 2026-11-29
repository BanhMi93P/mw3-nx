@echo off
rem Builds the Switch MP NRO (default_mp.xex + Bot Warfare): app\out\switch-mp\renut.nro
rem Usage: tools\build_switch_mp.bat [extra cmake --build args]
set "BUILD_DIR=%~dp0..\app\out\switch-mp"
set "CMAKE_EXTRA=-DMW3_BUILD_MP=ON %CMAKE_EXTRA%"
call "%~dp0build_switch.bat" %*
