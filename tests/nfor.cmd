@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0..\build"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /O2 /openmp /EHsc /W4 /utf-8 ..\tests\nfor.cpp /Fe:nfor.exe
if errorlevel 1 exit /b 1
nfor.exe %*
