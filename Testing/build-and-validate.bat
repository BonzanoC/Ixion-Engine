@echo off
setlocal

set "SCRIPT_DIR=%~dp0"

echo ########################################
echo # IXION ENGINE - FULL LEVEL-1 HARNESS  #
echo ########################################

call "%SCRIPT_DIR%validate-windows.bat"
if errorlevel 1 goto :fail

echo.
call "%SCRIPT_DIR%validate-arm64.bat"
if errorlevel 1 goto :fail

echo.
echo ########################################
echo # FULL LEVEL-1 HARNESS RESULT: PASS    #
echo ########################################
exit /b 0

:fail
echo.
echo ########################################
echo # FULL LEVEL-1 HARNESS RESULT: FAIL    #
echo ########################################
exit /b 1