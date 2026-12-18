@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0.."
if not exist build mkdir build
cd /d build
if errorlevel 1 exit /b 1
if not exist smith_angles_obj mkdir smith_angles_obj
cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 ..\tests\smith_angles.cpp ..\src\brdf.cpp /Fo:smith_angles_obj\ /Fe:smith_angles.exe
if errorlevel 1 exit /b 1
smith_angles.exe
