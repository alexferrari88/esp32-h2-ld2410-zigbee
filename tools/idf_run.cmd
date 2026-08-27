@echo off
setlocal
set "MSYSTEM="
if defined IDF_PYTHON_ENV_PATH (
  set "IDF_PYTHON_SCRIPTS=%IDF_PYTHON_ENV_PATH%\Scripts"
) else (
  set "IDF_PYTHON_SCRIPTS=%USERPROFILE%\.espressif\python_env\idf5.5_py3.11_env\Scripts"
)
if exist "%IDF_PYTHON_SCRIPTS%\python.exe" set "PATH=%IDF_PYTHON_SCRIPTS%;%PATH%"
if "%~2"=="" (
  echo Usage: idf_run.cmd PROJECT_DIR IDF_COMMAND [ARGS...]
  exit /b 2
)
set "PROJECT_DIR=%~1"
if defined IDF_PATH (
  set "IDF_EXPORT=%IDF_PATH%\export.bat"
) else (
  set "IDF_EXPORT=%USERPROFILE%\esp\esp-idf-v5.5.4\export.bat"
)
if not exist "%IDF_EXPORT%" (
  echo ESP-IDF v5.5.4 was not found. Set IDF_PATH or install it under %%USERPROFILE%%\esp\esp-idf-v5.5.4.
  exit /b 2
)
call "%IDF_EXPORT%"
if errorlevel 1 exit /b %errorlevel%
cd /d "%PROJECT_DIR%"
idf.py %2 %3 %4 %5 %6 %7 %8 %9
exit /b %errorlevel%
