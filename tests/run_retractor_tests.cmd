@echo off
setlocal
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if not exist .build mkdir .build
cl /nologo /std:c11 /W4 /WX /I..\components\retractor\include retractor_motion_test.c ..\components\retractor\retractor_motion.c /Fe:.build\retractor_motion_test.exe /Fo:.build\ /link /incremental:no
if errorlevel 1 exit /b 1
.build\retractor_motion_test.exe
