@echo off
rem Full-EE keeper (release route A): the EE does gate, grid and backdrops; this keeper only hot-swaps new
rem module builds into the running game (fpcam, pturn, bdrop...). Use it to update savestates to the latest build:
rem   1. close this window if open   2. load the savestate in PCSX2 and let it run
rem   3. double-click this file, wait for "old build swapped" (or a line saying it is up to date)
rem   4. save the state again in PCSX2   5. close this window before loading the next state
rem Never run two keepers, and never run a keeper while the release pnach is installed in cheats\.
cd /d "%~dp0"
title P3 keeper (full EE)
python -I -u tools\fpcam.py keep auto 800 0 0 --ee-gate --ee-grid --ee-bdrop
pause
