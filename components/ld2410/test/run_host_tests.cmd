@echo off
setlocal
call "%~dp0\..\..\..\tools\setup_msvc.cmd"
if errorlevel 1 exit /b %errorlevel%
cd /d "%~dp0\..\..\.."
if not exist components\ld2410\test\build mkdir components\ld2410\test\build
cl /nologo /std:c11 /W4 /WX /Icomponents\ld2410\include components\ld2410\test\test_ld2410_parser.c components\ld2410\ld2410_parser.c /Fe:components\ld2410\test\build\test_ld2410_parser.exe
if errorlevel 1 exit /b %errorlevel%
components\ld2410\test\build\test_ld2410_parser.exe
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c11 /W4 /WX /Icomponents\ld2410\include components\ld2410\test\test_ld2410_driver_core.c components\ld2410\ld2410_driver_core.c /Fe:components\ld2410\test\build\test_ld2410_driver_core.exe
if errorlevel 1 exit /b %errorlevel%
components\ld2410\test\build\test_ld2410_driver_core.exe
if errorlevel 1 exit /b %errorlevel%
cl /nologo /std:c11 /W4 /WX /Icomponents\ld2410\include components\ld2410\test\test_ld2412.c components\ld2410\ld2410_parser.c components\ld2410\ld2410_driver_core.c components\ld2410\ld2412_core.c /Fe:components\ld2410\test\build\test_ld2412.exe
if errorlevel 1 exit /b %errorlevel%
components\ld2410\test\build\test_ld2412.exe
exit /b %errorlevel%
