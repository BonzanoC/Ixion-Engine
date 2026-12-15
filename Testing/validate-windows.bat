@echo off
setlocal

for %%I in ("%~dp0..") do set "REPO_ROOT=%%~fI"

echo ========================================
echo [IXION WINDOWS GATE] Starting...
echo Repo: %REPO_ROOT%
echo ========================================

where cmake >nul 2>&1
if errorlevel 1 (
    echo ERROR: cmake no encontrado. Ejecuta este script desde "x64 Native Tools Command Prompt for VS 2022".
    goto :fail
)

echo [1/3] Configurando CMake (Windows x86_64)...
cmake -S "%REPO_ROOT%" -B "%REPO_ROOT%\build"
if errorlevel 1 goto :fail

echo [2/3] Compilando Release (Windows x86_64)...
cmake --build "%REPO_ROOT%\build" --config Release
if errorlevel 1 goto :fail

echo [3/3] Ejecutando CTest (Windows Release)...
ctest --test-dir "%REPO_ROOT%\build" -C Release --output-on-failure
if errorlevel 1 goto :fail

echo [IXION WINDOWS GATE] RESULT: PASS
exit /b 0

:fail
echo [IXION WINDOWS GATE] RESULT: FAIL
exit /b 1