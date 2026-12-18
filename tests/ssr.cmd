@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

cd /d "%~dp0..\build"
if errorlevel 1 exit /b 1

set "WALTZKIN_IMGUI=..\third_party\imgui"
rem Run after run.cmd --build-only to reuse the app's support objects.
cl /nologo /I"%WALTZKIN_IMGUI%" /I"%WALTZKIN_IMGUI%\backends" ^
    /I"%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt" /I"oidn\include" /std:c++17 /O2 /EHsc /W4 /utf-8 ^
    ..\tests\ssr.cpp mesh.obj brdf.obj environment.obj viewport.obj gpu.obj gpu_profiler.obj denoise.obj imgui.obj imgui_tables.obj imgui_draw.obj imgui_widgets.obj imgui_impl_win32.obj imgui_impl_dx12.obj ^
    /Fe:ssr.exe importer\lib\Release\assimp-vc143-mt.lib importer\contrib\zlib\Release\zlibstatic.lib user32.lib gdi32.lib advapi32.lib d3d12.lib dxgi.lib d3dcompiler.lib ^
    windowsapp.lib ole32.lib shell32.lib windowscodecs.lib /link /SUBSYSTEM:CONSOLE
if errorlevel 1 exit /b 1
ssr.exe %*
if errorlevel 1 exit /b 1
if /i not "%~4"=="low" exit /b 0
cl /nologo /std:c++17 /O2 /EHsc /W4 /utf-8 ..\tests\ssr_filter.cpp /Fe:ssr_filter.exe
if errorlevel 1 exit /b 1
ssr_filter.exe
