@echo off
setlocal

if /I "%~1"=="clean" (
    del /Q main.o wav.o player.o app_res.o wavplayer.exe 2>nul
    echo Cleaned build artifacts.
    exit /b 0
)

set CC=gcc
set WINDRES=windres
set CFLAGS=-std=c11 -O2 -Wall -Wextra -DUNICODE -D_UNICODE
set LDFLAGS=-municode -mwindows -lwinmm -lcomctl32 -lcomdlg32 -lshell32 -lgdi32 -luser32

echo Compiling C sources...
%CC% %CFLAGS% -c main.c -o main.o || goto :fail
%CC% %CFLAGS% -c wav.c -o wav.o || goto :fail
%CC% %CFLAGS% -c player.c -o player.o || goto :fail

echo Compiling Windows resources...
%WINDRES% app.rc -o app_res.o || goto :fail

echo Linking wavplayer.exe...
%CC% main.o wav.o player.o app_res.o -o wavplayer.exe %LDFLAGS% || goto :fail

echo Build succeeded: wavplayer.exe
exit /b 0

:fail
echo Build failed!
exit /b 1
