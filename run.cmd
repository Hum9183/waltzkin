@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

cd /d "%~dp0"
if not exist "build" mkdir "build"
if errorlevel 1 exit /b 1
cd /d "build"
if errorlevel 1 exit /b 1

if not exist "importer\lib\Release\assimp-vc143-mt.lib" (
    echo Run setup-mesh.ps1 first.
    exit /b 1
)
set "WALTZKIN_IMGUI=..\third_party\imgui"
cl /nologo /I"assimp-6.0.4\include" /I"importer\include" /I"%WALTZKIN_IMGUI%" /I"%WALTZKIN_IMGUI%\backends" /I"%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt" /I"oidn\include" /std:c++17 /O2 /EHsc /W4 /utf-8 ^
    ..\src\main.cpp ..\src\mesh.cpp ..\src\brdf.cpp ..\src\environment.cpp ..\src\viewport.cpp ..\src\gpu.cpp ..\src\gpu_profiler.cpp ..\src\denoise.cpp ^
    "%WALTZKIN_IMGUI%\imgui.cpp" "%WALTZKIN_IMGUI%\imgui_draw.cpp" ^
    "%WALTZKIN_IMGUI%\imgui_tables.cpp" "%WALTZKIN_IMGUI%\imgui_widgets.cpp" ^
    "%WALTZKIN_IMGUI%\backends\imgui_impl_win32.cpp" "%WALTZKIN_IMGUI%\backends\imgui_impl_dx12.cpp" ^
    /Fe:waltzkin.exe importer\lib\Release\assimp-vc143-mt.lib importer\contrib\zlib\Release\zlibstatic.lib user32.lib gdi32.lib advapi32.lib d3d12.lib dxgi.lib d3dcompiler.lib windowsapp.lib ole32.lib shell32.lib windowscodecs.lib /link /SUBSYSTEM:WINDOWS
if errorlevel 1 exit /b 1
copy /y "..\src\viewport.hlsl" "viewport.hlsl" >nul
if errorlevel 1 exit /b 1
copy /y "..\src\brdf.hlsli" "brdf.hlsli" >nul
if errorlevel 1 exit /b 1
if /i "%~1"=="--build-only" exit /b 0
start "" "%CD%\waltzkin.exe"
exit /b %errorlevel%
