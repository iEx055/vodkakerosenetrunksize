@echo off
setlocal
cd /d "%~dp0"
if not defined VCToolsInstallDir (
    for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "trunk_vs=%%I"
    if not defined trunk_vs exit /b 1
)
if defined trunk_vs call "%trunk_vs%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /MT /W4 /WX /utf-8 /LD TrunkCapacity.cpp /Fe:TrunkCapacity.asi /link /NOLOGO /DEBUG:NONE /INCREMENTAL:NO /NOCOFFGRPINFO
