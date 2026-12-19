@echo off
setlocal
rem NOTE (K0, 2026-12-19): the step that extracted id1 textures from PAK0.PAK is gone;
rem id Software files must not be needed to build our maps. zero_test1.map still names
rem id textures (tech01_1, door02_1, plat_top1, plat_side1, *water0, *slime0), so qbsp
rem fails until M1a retextures the map with original textures (see NOTLAR.md).
cd /d "%~dp0"

set "ERICW=C:\Qtools\tools\ericw-tools\bin"
set "TEXDIR=C:\Qtools\src\textures"

if not exist "maps" mkdir "maps"

echo [1/3] Running qbsp...
"%ERICW%\qbsp.exe" -nopercent -leaktest -wadpath "%TEXDIR%" "zero_test1.map" "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

echo [2/3] Running vis...
"%ERICW%\vis.exe" "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

echo [3/3] Running light (-extra4 -bounce -lit)...
"%ERICW%\light.exe" -extra4 -bounce -lit "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

echo === BUILD SUCCESS: maps\zero_test1.bsp (+ maps\zero_test1.lit) ===
exit /b 0

:fail
echo === BUILD FAILED ===
exit /b 1
