@echo off
rem Zero Engine gate: build, behaviour traces, engine-free tests. See tools/kapi.py
py -3 "%~dp0tools\kapi.py" %*
