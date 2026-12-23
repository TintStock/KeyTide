@echo off
windres app.rc -O coff -o app.res
g++ -std=c++17 -O2 -flto -s -ffunction-sections -fdata-sections -Wl,--gc-sections -municode -mwindows -static src/KeyTide.cpp app.res -o KeyTide.exe -lcomctl32 -lwinmm -lgdiplus -ladvapi32 -lshell32 -lcomdlg32
if errorlevel 1 (echo Build failed.) else (echo Done: KeyTide.exe)
pause
