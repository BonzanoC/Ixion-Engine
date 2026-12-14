@echo off
setlocal enabledelayedexpansion

for %%I in ("%~dp0..") do set "REPO_ROOT=%%~fI"
set "IMAGE_NAME=ixion/arm64-toolchain:0.1"

echo ========================================
echo [IXION LEVEL-1 HARNESS] Starting...
echo Repo: %REPO_ROOT%
echo ========================================

docker info >nul 2>&1
if errorlevel 1 (
    echo ERROR: Docker Desktop no esta respondiendo. Enciendelo e intenta de nuevo.
    goto :fail
)

docker image inspect %IMAGE_NAME% >nul 2>&1
if errorlevel 1 (
    echo [1/4] Imagen %IMAGE_NAME% no encontrada. Construyendo...
    docker build -t %IMAGE_NAME% "%REPO_ROOT%\docker\arm64"
    if errorlevel 1 goto :fail
) else (
    echo [1/4] Imagen %IMAGE_NAME% encontrada.
)

echo [2/4] Cross-compiling experiments/03-cross-compile-hello...
docker run --rm -v "%REPO_ROOT%:/work" -w /work/experiments/03-cross-compile-hello %IMAGE_NAME% sh -c "cmake -G Ninja -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-linux-gnu.cmake && cmake --build build-arm64"
if errorlevel 1 goto :fail

echo [3/4] Verificando arquitectura ELF aarch64...
docker run --rm -v "%REPO_ROOT%:/work" -w /work/experiments/03-cross-compile-hello %IMAGE_NAME% file build-arm64/HelloArm | findstr /i "ARM aarch64"
if errorlevel 1 (
    echo ERROR: El binario generado no corresponde a ARM aarch64.
    goto :fail
)

echo [4/4] Ejecutando binario aarch64 bajo emulacion...
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" debian:bookworm-slim /work/experiments/03-cross-compile-hello/build-arm64/HelloArm
if errorlevel 1 goto :fail

echo.
echo ========================================
echo [IXION LEVEL-1 HARNESS] RESULT: PASS
echo ========================================
exit /b 0

:fail
echo.
echo ========================================
echo [IXION LEVEL-1 HARNESS] RESULT: FAIL
echo ========================================
exit /b 1