@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0..\build"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 ..\tests\mesh.cpp /Fo:mesh_test.obj mesh.obj ^
    importer\lib\Release\assimp-vc143-mt.lib importer\contrib\zlib\Release\zlibstatic.lib /Fe:mesh_test.exe
if errorlevel 1 exit /b 1
mesh_test.exe
