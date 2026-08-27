@echo off
where cl >nul 2>&1
if not errorlevel 1 exit /b 0

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
  echo MSVC was not found. Install Visual Studio Build Tools with the Desktop development with C++ workload.
  exit /b 2
)

for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (
  echo MSVC C++ build tools were not found. Install the Desktop development with C++ workload.
  exit /b 2
)

call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
exit /b %errorlevel%
