@echo off
rem Builds plugin_host.exe against the Release rdpiano_SharedCode.lib produced
rem by build\build-win.sh (run that first). Usage: build_plugin_host.bat
setlocal
set ROOT=%~dp0..
set VSDIR=C:\Program Files\Microsoft Visual Studio\2022\Community
if not exist "%VSDIR%" for /f "usebackq tokens=*" %%i in (`"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VSDIR=%%i
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /O2 /MD /EHsc /std:c++20 /bigobj /W0 @defines.rsp ^
  /I"%ROOT%\JuceLibraryCode" /I"%ROOT%\JUCE\modules" /I"%ROOT%\..\librdpiano\include" ^
  plugin_host.cpp /Fe:plugin_host.exe ^
  /link "%ROOT%\Builds\VisualStudio2022\x64\Release\Shared Code\rdpiano_juce.lib" user32.lib gdi32.lib ole32.lib oleaut32.lib shell32.lib comdlg32.lib uuid.lib advapi32.lib winmm.lib ws2_32.lib version.lib shlwapi.lib imm32.lib dxgi.lib d2d1.lib dwrite.lib d3d11.lib
