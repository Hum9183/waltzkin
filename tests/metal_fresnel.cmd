@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0.."
if not exist build mkdir build
cd /d build
if errorlevel 1 exit /b 1
if not exist metal_fresnel_obj mkdir metal_fresnel_obj
cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 ..\tests\metal_fresnel.cpp ..\src\brdf.cpp /Fo:metal_fresnel_obj\ /Fe:metal_fresnel.exe
if errorlevel 1 exit /b 1
metal_fresnel.exe
