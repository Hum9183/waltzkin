@echo off
setlocal
call "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0.."
if not exist build\anisotropic_obj mkdir build\anisotropic_obj
cd /d build
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 ..\tests\anisotropic_ggx.cpp ..\src\brdf.cpp /Fo:anisotropic_obj\ /Fe:anisotropic_ggx.exe
if errorlevel 1 exit /b 1
anisotropic_ggx.exe %*
