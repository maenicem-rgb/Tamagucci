@echo off
rem Compile Tamagucci pour Windows avec gcc (MinGW-w64), sans make.
rem   build.bat        compile tamagucci.exe
rem   build.bat run    compile puis lance le jeu et ouvre le navigateur
setlocal
cd /d "%~dp0"

where gcc >nul 2>nul
if errorlevel 1 (
    echo [ERREUR] gcc introuvable dans le PATH.
    echo Installez MSYS2 ^(paquet mingw-w64-ucrt-x86_64-gcc^) ou w64devkit, voir README section 6.
    exit /b 1
)

echo Compilation de tamagucci.exe...
gcc -std=c11 -Wall -Wextra -Werror -O2 -static -o tamagucci.exe ^
    src\main.c src\tamagucci.c src\save.c src\renderer3d.c src\ascii_world.c src\server.c ^
    -lm -lws2_32
if errorlevel 1 (
    echo [ERREUR] La compilation a echoue.
    exit /b 1
)
echo OK : tamagucci.exe

if /i "%~1"=="run" (
    start "" http://localhost:8080
    tamagucci.exe --port 8080
)
endlocal
