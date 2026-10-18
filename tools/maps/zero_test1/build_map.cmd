@echo off
setlocal
cd /d "%~dp0"

set "ERICW=C:\Qtools\tools\ericw-tools\bin"
set "TEXDIR=C:\Qtools\src\textures"
set "PAK0=C:\Quake Zero\id1\PAK0.PAK"
set "TMP_BSP=%TEMP%\zero_id1_e1m1.bsp"
set "TMP_WAD=%TEXDIR%\id1_tex.wad"

if not exist "maps" mkdir "maps"

echo [1/4] Extracting temporary compile-only Quake textures from "%PAK0%"...
powershell -NoProfile -Command ^
  "$fs = [System.IO.File]::OpenRead('%PAK0%'); $br = New-Object System.IO.BinaryReader($fs); " ^
  "$null = $br.ReadBytes(4); $diroff = $br.ReadInt32(); $dirlen = $br.ReadInt32(); " ^
  "$fs.Seek($diroff, [System.IO.SeekOrigin]::Begin) | Out-Null; " ^
  "for ($i = 0; $i -lt ($dirlen / 64); $i++) { " ^
  "  $nb = $br.ReadBytes(56); $pos = $br.ReadInt32(); $len = $br.ReadInt32(); " ^
  "  $nm = [System.Text.Encoding]::ASCII.GetString($nb).Split([char]0)[0]; " ^
  "  if ($nm -eq 'maps/e1m1.bsp') { " ^
  "    $fs.Seek($pos, [System.IO.SeekOrigin]::Begin) | Out-Null; " ^
  "    [System.IO.File]::WriteAllBytes('%TMP_BSP%', $br.ReadBytes($len)); break " ^
  "  } " ^
  "}; $br.Close(); $fs.Close()"

"%ERICW%\bsputil.exe" --extract-textures "%TMP_BSP%" >nul
if exist "%TEMP%\zero_id1_e1m1.wad" move /y "%TEMP%\zero_id1_e1m1.wad" "%TMP_WAD%" >nul

echo [2/4] Running qbsp...
"%ERICW%\qbsp.exe" -nopercent -leaktest -wadpath "%TEXDIR%" "zero_test1.map" "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

del /q "%TMP_BSP%" "%TMP_WAD%" 2>nul

echo [3/4] Running vis...
"%ERICW%\vis.exe" "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

echo [4/4] Running light (-extra4 -bounce -lit)...
"%ERICW%\light.exe" -extra4 -bounce -lit "maps\zero_test1.bsp"
if errorlevel 1 goto :fail

echo === BUILD SUCCESS: maps\zero_test1.bsp (+ maps\zero_test1.lit) ===
exit /b 0

:fail
del /q "%TMP_BSP%" "%TMP_WAD%" 2>nul
echo === BUILD FAILED ===
exit /b 1
