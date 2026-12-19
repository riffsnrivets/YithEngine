@echo off
setlocal
rem Writes oda1.map and oda2.map (gen_oda.py) and builds them with zero_test1.wad into
rem sdk\example_lua\maps. Needs ericw-tools; set ERICW if it is not in the default place.
rem Compiled here and moved: vis 0.18.1 cuts file names at the first dot of "..\".
cd /d "%~dp0"
if not defined ERICW set "ERICW=C:\Qtools\tools\ericw-tools\bin"
if not defined OUT set "OUT=..\..\..\sdk\example_lua\maps"

py -3 gen_oda.py
if errorlevel 1 goto :fail
for %%m in (oda1 oda2) do (
  "%ERICW%\qbsp.exe" -nopercent -leaktest -wadpath "..\zero_test1" %%m.map %%m.bsp
  if errorlevel 1 goto :fail
  "%ERICW%\vis.exe" %%m.bsp
  if errorlevel 1 goto :fail
  "%ERICW%\light.exe" -extra4 -bounce -lit %%m.bsp
  if errorlevel 1 goto :fail
  move /y %%m.bsp "%OUT%\" >nul
  if errorlevel 1 goto :fail
  move /y %%m.lit "%OUT%\" >nul
  if errorlevel 1 goto :fail
  del /q %%m.prt %%m.pts %%m.texinfo %%m.log 2>nul
)
del /q vis.log light.log qbsp.log 2>nul
echo === BUILD SUCCESS ===
exit /b 0

:fail
echo === BUILD FAILED ===
exit /b 1
