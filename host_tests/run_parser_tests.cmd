@echo off
setlocal
call "%~dp0\..\tools\setup_msvc.cmd"
if errorlevel 1 exit /b %errorlevel%
cd /d "%~dp0\.."
if not exist host_tests\build mkdir host_tests\build
cl /nologo /std:c11 /W4 /WX /Icomponents\ld2410\include components\ld2410\ld2410_parser.c components\ld2410\test\test_ld2410_parser.c /Fe:host_tests\build\test_ld2410_parser.exe /Fo:host_tests\build\
if errorlevel 1 exit /b %errorlevel%
host_tests\build\test_ld2410_parser.exe
exit /b %errorlevel%
