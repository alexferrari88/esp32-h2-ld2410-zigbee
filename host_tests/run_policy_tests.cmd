@echo off
setlocal
call "%~dp0\..\tools\setup_msvc.cmd"
if errorlevel 1 exit /b %errorlevel%
cd /d "%~dp0\.."
if not exist host_tests\build mkdir host_tests\build
cl /nologo /std:c11 /W4 /WX /Imain main\radar_policy.c host_tests\test_radar_policy.c /Fe:host_tests\build\test_radar_policy.exe /Fo:host_tests\build\
if errorlevel 1 exit /b %errorlevel%
host_tests\build\test_radar_policy.exe
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c11 /W4 /WX /Imain main\rich_reporting_policy.c host_tests\test_rich_reporting_policy.c /Fe:host_tests\build\test_rich_reporting_policy.exe /Fo:host_tests\build\
if errorlevel 1 exit /b %errorlevel%
host_tests\build\test_rich_reporting_policy.exe
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c11 /W4 /WX /Imain main\radar_config_transaction.c host_tests\test_radar_config_transaction.c /Fe:host_tests\build\test_radar_config_transaction.exe /Fo:host_tests\build\
if errorlevel 1 exit /b %errorlevel%
host_tests\build\test_radar_config_transaction.exe
exit /b %errorlevel%
