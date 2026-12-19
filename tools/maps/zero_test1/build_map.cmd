@echo off
setlocal
rem Builds zero_test1.map with zero_test1.wad (our own textures, see gen_textures.py) into
rem sdk\example_lua\maps. Needs ericw-tools; set ERICW if it is not in the default place.
rem Compiled here and moved: vis 0.18.1 cuts file names at the first dot of "..\".
cd /d "%~dp0"
if not defined ERICW set "ERICW=C:\Qtools\tools\ericw-tools\bin"
set "OUT=..\..\..\sdk\example_lua\maps"

echo [1/3] qbsp
"%ERICW%\qbsp.exe" -nopercent -leaktest -wadpath "." "zero_test1.map" "zero_test1.bsp"
if errorlevel 1 goto :fail
echo [2/3] vis
"%ERICW%\vis.exe" "zero_test1.bsp"
if errorlevel 1 goto :fail
echo [3/3] light
"%ERICW%\light.exe" -extra4 -bounce -lit "zero_test1.bsp"
if errorlevel 1 goto :fail

if not exist "%OUT%" mkdir "%OUT%"
move /y "zero_test1.bsp" "%OUT%\" >nul
if errorlevel 1 goto :fail
move /y "zero_test1.lit" "%OUT%\" >nul
if errorlevel 1 goto :fail
del /q zero_test1.prt zero_test1.pts zero_test1.texinfo zero_test1.log vis.log light.log 2>nul
echo === BUILD SUCCESS ===
exit /b 0

:fail
echo === BUILD FAILED ===
exit /b 1
