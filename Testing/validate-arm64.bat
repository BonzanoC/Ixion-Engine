@echo off
setlocal

for %%I in ("%~dp0..") do set "REPO_ROOT=%%~fI"
set "IMAGE_NAME=ixion/arm64-toolchain:0.1"

echo ========================================
echo [IXION ARM64 LEVEL-1 GATE] Starting...
echo Repo: %REPO_ROOT%
echo ========================================

docker info >nul 2>&1
if errorlevel 1 (
    echo ERROR: Docker Desktop no esta respondiendo. Enciendelo e intenta de nuevo.
    goto :fail
)

docker image inspect %IMAGE_NAME% >nul 2>&1
if errorlevel 1 (
    echo [1/5] Imagen %IMAGE_NAME% no encontrada. Construyendo...
    docker build -t %IMAGE_NAME% "%REPO_ROOT%\docker\arm64"
    if errorlevel 1 goto :fail
) else (
    echo [1/5] Imagen %IMAGE_NAME% encontrada.
)

echo [2/5] Cross-compiling Ixion Engine (Release, Headless, NullRHI, aarch64)...
docker run --rm -v "%REPO_ROOT%:/work" -w /work %IMAGE_NAME% sh -ec "cmake -G Ninja -B build-arm64 -DCMAKE_BUILD_TYPE=Release -DIXION_HEADLESS_ONLY=ON -DIXION_ENABLE_VULKAN=OFF -DIXION_ENABLE_SHADER_COMPILER=OFF -DIXION_BUILD_TESTS=ON -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-linux-gnu.cmake && cmake --build build-arm64"
if errorlevel 1 goto :fail

echo [3/5] Verificando arquitectura ELF aarch64 y tamano de IxionRuntime...
docker run --rm -v "%REPO_ROOT%:/work" -w /work/build-arm64 %IMAGE_NAME% sh -ec "file Runtime/IxionRuntime && ls -lh Runtime/IxionRuntime" > "%TEMP%\ixion_arm64_file.log" 2>&1
type "%TEMP%\ixion_arm64_file.log"
findstr /i "ARM aarch64" "%TEMP%\ixion_arm64_file.log" >nul
if errorlevel 1 (
    echo ERROR: Runtime/IxionRuntime no corresponde a ARM aarch64.
    del /q "%TEMP%\ixion_arm64_file.log" >nul 2>&1
    goto :fail
)
del /q "%TEMP%\ixion_arm64_file.log" >nul 2>&1

echo [4/5] Ejecutando las 20 suites unitarias bajo emulacion linux/arm64...
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work/build-arm64 debian:bookworm-slim sh -ec "for t in IxionMemoryTests IxionMathTests IxionPlatformTests IxionCapabilitiesTests IxionConcurrencyTests IxionSceneTests IxionModuleHostTests IxionRhiNullTests IxionAssetLoaderTests IxionCameraTests IxionMaterialTests IxionRenderGraphTests IxionLightTests IxionBindlessMaterialTests IxionShadowPostTests IxionForwardPlusRendererTests IxionSceneSerializerTests IxionPakTests IxionMeshletTests IxionGpuCullTests; do echo '=== ARM64 UNIT:' $t '==='; ./Testing/$t; done"
if errorlevel 1 goto :fail

echo [5/5] Ejecutando IxionRuntime (aarch64) en Tiers 0, 1 y 2...
for %%T in (0 1 2) do (
    call :verify_tier %%T
    if errorlevel 1 goto :fail
)

echo ========================================
echo [IXION ARM64 LEVEL-1 GATE] RESULT: PASS
echo ========================================
exit /b 0

:verify_tier
set "TIER=%~1"
set "LOGFILE=%TEMP%\ixion_arm64_tier%TIER%.log"
echo --- Verificando Tier %TIER% en aarch64 ---
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work/build-arm64 debian:bookworm-slim ./Runtime/IxionRuntime --headless --tier=%TIER% --max-frames=5 > "%LOGFILE%" 2>&1
if errorlevel 1 (
    type "%LOGFILE%"
    echo ERROR: IxionRuntime devolvio codigo de error en Tier %TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)
type "%LOGFILE%"

findstr /c:"NullRhiDevice initialized" "%LOGFILE%" >nul
if errorlevel 1 (
    echo ERROR: No se inicializo NullRhiDevice en Tier %TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)

findstr /c:"arch=aarch64" "%LOGFILE%" >nul
if errorlevel 1 (
    echo ERROR: No se detecto arch=aarch64 en Tier %TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)

findstr /c:"Policy: Tier%TIER%" "%LOGFILE%" >nul
if errorlevel 1 (
    echo ERROR: No se aplico Policy: Tier%TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)

findstr /c:"Module 'IxionSampleModule' loaded" "%LOGFILE%" >nul
if errorlevel 1 (
    echo ERROR: IxionSampleModule no cargo en Tier %TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)

findstr /c:"Shutting down after 5 frames | entities=2 | telemetrySamples=5" "%LOGFILE%" >nul
if errorlevel 1 (
    echo ERROR: Conteo de frames/entidades/telemetria invalido en Tier %TIER%.
    del /q "%LOGFILE%" >nul 2>&1
    exit /b 1
)

del /q "%LOGFILE%" >nul 2>&1
exit /b 0

:fail
echo ========================================
echo [IXION ARM64 LEVEL-1 GATE] RESULT: FAIL
echo ========================================
exit /b 1