@echo off
setlocal

for %%I in ("%~dp0..") do set "REPO_ROOT=%%~fI"
set "TOOLCHAIN_IMAGE=ixion/arm64-vulkan-toolchain:0.1"
set "RUNTIME_IMAGE=ixion/arm64-vulkan-runtime:0.2"
set "BAKER_EXE=%REPO_ROOT%\build\Tools\AssetBaker\Release\IxionAssetBaker.exe"
set "SHADER_DIR=%REPO_ROOT%\build\Engine\Render\Shaders"
set "SHADER_CHECK=%SHADER_DIR%\forward_plus_pbr_bindless.frag.spv"
set "SHADER_CHECK_CULL=%SHADER_DIR%\gpu_cull_meshlets.comp.spv"
set "SHADER_CHECK_HIZ=%SHADER_DIR%\hiz_downsample.comp.spv"
set "SHADER_CHECK_MESH_IND=%SHADER_DIR%\meshlet_indirect.task.spv"
set "OUT_DIR=%REPO_ROOT%\build-arm64-vulkan"
set "PAK_BC7=%OUT_DIR%\validation_arm64_bc7.pak"
set "PAK_ASTC=%OUT_DIR%\validation_arm64_astc.pak"
set "PPM_FILE=%OUT_DIR%\arm64_lavapipe_frame.ppm"
set "PPM_GPUDRIVEN=%OUT_DIR%\arm64_lavapipe_gpudriven_hiz.ppm"
set "FILELOG=%TEMP%\ixion_arm64_vk_file.log"
set "RUNLOG_BC7=%TEMP%\ixion_arm64_vk_run_bc7.log"
set "RUNLOG_GPUDRIVEN=%TEMP%\ixion_arm64_vk_run_gpudriven.log"
set "RUNLOG_MESH_IND=%TEMP%\ixion_arm64_vk_run_mesh_indirect.log"
set "RUNLOG_MESH=%TEMP%\ixion_arm64_vk_run_mesh.log"
set "RUNLOG_ASTC=%TEMP%\ixion_arm64_vk_run_astc.log"

echo ========================================
echo [IXION ARM64 VULKAN LAVAPIPE GATE] Starting...
echo Repo: %REPO_ROOT%
echo ========================================

docker info >nul 2>&1
if errorlevel 1 (
    echo ERROR: Docker Desktop no esta respondiendo. Enciendelo e intenta de nuevo.
    goto :fail
)

if not exist "%BAKER_EXE%" (
    echo ERROR: No se encontro %BAKER_EXE%. Ejecuta Testing\validate-windows.bat primero.
    goto :fail
)

if not exist "%SHADER_CHECK%" (
    echo ERROR: No se encontro %SHADER_CHECK%. Ejecuta Testing\validate-windows.bat primero.
    goto :fail
)

if not exist "%SHADER_CHECK_CULL%" (
    echo ERROR: No se encontro %SHADER_CHECK_CULL%. Ejecuta Testing\validate-windows.bat primero.
    goto :fail
)

if not exist "%SHADER_CHECK_HIZ%" (
    echo ERROR: No se encontro %SHADER_CHECK_HIZ%. Ejecuta Testing\validate-windows.bat primero.
    goto :fail
)

if not exist "%SHADER_CHECK_MESH_IND%" (
    echo ERROR: No se encontro %SHADER_CHECK_MESH_IND%. Ejecuta Testing\validate-windows.bat primero.
    goto :fail
)

docker image inspect %TOOLCHAIN_IMAGE% >nul 2>&1
if errorlevel 1 (
    echo [1/6] Imagen %TOOLCHAIN_IMAGE% no encontrada. Construyendo...
    docker build -f "%REPO_ROOT%\docker\arm64-vulkan\Dockerfile.toolchain" -t %TOOLCHAIN_IMAGE% "%REPO_ROOT%\docker\arm64-vulkan"
    if errorlevel 1 goto :fail
) else (
    echo [1/6] Imagen %TOOLCHAIN_IMAGE% encontrada.
)

docker image inspect %RUNTIME_IMAGE% >nul 2>&1
if errorlevel 1 (
    echo [2/6] Imagen %RUNTIME_IMAGE% [linux/arm64] no encontrada. Construyendo...
    docker build --platform linux/arm64 -f "%REPO_ROOT%\docker\arm64-vulkan\Dockerfile.runtime" -t %RUNTIME_IMAGE% "%REPO_ROOT%\docker\arm64-vulkan"
    if errorlevel 1 goto :fail
) else (
    echo [2/6] Imagen %RUNTIME_IMAGE% encontrada.
)

if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"

echo [3/6] Generando .pak BC7 [desktop-x64] y ASTC 6x6 [embedded-arm64] con .ixmesh v2...
"%BAKER_EXE%" --builtin-sphere --output="%PAK_BC7%" --target=desktop-x64 --quality=fast
if errorlevel 1 goto :fail
"%BAKER_EXE%" --inspect="%PAK_BC7%"
if errorlevel 1 goto :fail

"%BAKER_EXE%" --builtin-sphere --output="%PAK_ASTC%" --target=embedded-arm64 --astc-block=6x6 --quality=fast
if errorlevel 1 goto :fail
"%BAKER_EXE%" --inspect="%PAK_ASTC%"
if errorlevel 1 goto :fail

echo [4/6] Cross-compiling IxionRuntime [Release, Linux aarch64, Vulkan Headless]...
docker run --rm -v "%REPO_ROOT%:/work" -w /work %TOOLCHAIN_IMAGE% sh -ec "cmake -G Ninja -B build-arm64-vulkan -DCMAKE_BUILD_TYPE=Release -DIXION_HEADLESS_ONLY=ON -DIXION_ENABLE_VULKAN=ON -DIXION_ENABLE_VULKAN_HEADLESS=ON -DIXION_ENABLE_SHADER_COMPILER=OFF -DIXION_BUILD_EDITOR=OFF -DIXION_BUILD_ASSET_BAKER=OFF -DIXION_BUILD_TESTS=OFF -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-aarch64-linux-gnu.cmake -DVulkan_INCLUDE_DIR=/usr/include -DVulkan_LIBRARY=/usr/lib/aarch64-linux-gnu/libvulkan.so && cmake --build build-arm64-vulkan --target IxionRuntime"
if errorlevel 1 goto :fail

echo [5/6] Verificando ELF aarch64 y tamano de build-arm64-vulkan/Runtime/IxionRuntime...
if exist "%FILELOG%" del /q "%FILELOG%" >nul 2>&1
docker run --rm -v "%REPO_ROOT%:/work" -w /work/build-arm64-vulkan %TOOLCHAIN_IMAGE% sh -ec "file Runtime/IxionRuntime && ls -lh Runtime/IxionRuntime" > "%FILELOG%" 2>&1
if errorlevel 1 (
    if exist "%FILELOG%" type "%FILELOG%"
    echo ERROR: [5/6] Fallo la inspeccion ELF de Runtime/IxionRuntime.
    goto :fail
)
type "%FILELOG%"
findstr /i "ARM aarch64" "%FILELOG%" >nul
if errorlevel 1 (
    echo ERROR: [5/6] Runtime/IxionRuntime no corresponde a ARM aarch64.
    goto :fail
)

echo [6/6] Ejecutando IxionRuntime --offscreen bajo --platform linux/arm64 [Mesa Lavapipe]...

echo   [6a] Camino PRIMARIO --primary-vertex [BC7_SRGB + .ixmesh v2, 3 frames, 256x144, PPM]...
if exist "%PPM_FILE%" del /q "%PPM_FILE%" >nul 2>&1
if exist "%RUNLOG_BC7%" del /q "%RUNLOG_BC7%" >nul 2>&1
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work %RUNTIME_IMAGE% ./build-arm64-vulkan/Runtime/IxionRuntime --offscreen --primary-vertex --pak=/work/build-arm64-vulkan/validation_arm64_bc7.pak --shaders=/work/build/Engine/Render/Shaders --tier=1 --width=256 --height=144 --max-frames=3 --output-ppm=/work/build-arm64-vulkan/arm64_lavapipe_frame.ppm > "%RUNLOG_BC7%" 2>&1
if errorlevel 1 (
    if exist "%RUNLOG_BC7%" type "%RUNLOG_BC7%"
    echo ERROR: [6a] IxionRuntime --offscreen --primary-vertex fallo bajo Mesa Lavapipe.
    goto :fail
)
type "%RUNLOG_BC7%"

findstr /c:"arch=aarch64" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se detecto arch=aarch64 en la salida.
    goto :fail
)

findstr /c:"VulkanDevice initialized" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se inicializo VulkanDevice.
    goto :fail
)

findstr /c:"bindless=ON" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se detecto bindless=ON en Mesa Lavapipe.
    goto :fail
)

findstr /c:"indirectCount=ON" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se detecto indirectCount=ON en Mesa Lavapipe.
    goto :fail
)

findstr /c:"BC=yes" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se detecto BC=yes en Mesa Lavapipe.
    goto :fail
)

findstr /c:"v2=1" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se cargo .ixmesh v2 [v2=1].
    goto :fail
)

findstr /c:"geoPath=PrimaryVertex |" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] No se verifico geoPath=PrimaryVertex con --primary-vertex.
    goto :fail
)

findstr /c:"readback=OK" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] El readback de pixeles no reporto OK.
    goto :fail
)

findstr /c:"liveLeaks=NO | gpuBytes=0" "%RUNLOG_BC7%" >nul
if errorlevel 1 (
    echo ERROR: [6a] Se detectaron fugas GPU al finalizar.
    goto :fail
)

if not exist "%PPM_FILE%" (
    echo ERROR: [6a] No se genero %PPM_FILE%.
    goto :fail
)
for %%F in ("%PPM_FILE%") do set "PPM_SIZE=%%~zF"
echo Frame PPM generado: %PPM_FILE% [%PPM_SIZE% bytes]
if %PPM_SIZE% LEQ 100000 (
    echo ERROR: [6a] %PPM_FILE% pesa 100000 bytes o menos [%PPM_SIZE% bytes].
    goto :fail
)

echo   [6b] Camino PRIMARIO GPU-DRIVEN + Hi-Z Two-Phase [--gpu-driven --hiz, BC7_SRGB + .ixmesh v2, 3 frames, 256x144, PPM]...
if exist "%PPM_GPUDRIVEN%" del /q "%PPM_GPUDRIVEN%" >nul 2>&1
if exist "%RUNLOG_GPUDRIVEN%" del /q "%RUNLOG_GPUDRIVEN%" >nul 2>&1
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work %RUNTIME_IMAGE% ./build-arm64-vulkan/Runtime/IxionRuntime --offscreen --gpu-driven --hiz --pak=/work/build-arm64-vulkan/validation_arm64_bc7.pak --shaders=/work/build/Engine/Render/Shaders --tier=1 --width=256 --height=144 --max-frames=3 --output-ppm=/work/build-arm64-vulkan/arm64_lavapipe_gpudriven_hiz.ppm > "%RUNLOG_GPUDRIVEN%" 2>&1
if errorlevel 1 (
    if exist "%RUNLOG_GPUDRIVEN%" type "%RUNLOG_GPUDRIVEN%"
    echo ERROR: [6b] IxionRuntime --offscreen --gpu-driven --hiz fallo bajo Mesa Lavapipe.
    goto :fail
)
type "%RUNLOG_GPUDRIVEN%"

findstr /c:"arch=aarch64" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se detecto arch=aarch64 en la salida.
    goto :fail
)

findstr /c:"VulkanDevice initialized" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se inicializo VulkanDevice.
    goto :fail
)

findstr /c:"indirectCount=ON" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se detecto indirectCount=ON en Mesa Lavapipe.
    goto :fail
)

findstr /c:"PrimaryVertexGpuDriven path enabled" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se habilito PrimaryVertexGpuDriven path enabled.
    goto :fail
)

findstr /c:"HiZPyramidPass initialized" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se inicializo HiZPyramidPass.
    goto :fail
)

findstr /c:"v2=1" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se cargo .ixmesh v2 [v2=1].
    goto :fail
)

findstr /c:"geoPath=PrimaryVertexGpuDriven" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se verifico geoPath=PrimaryVertexGpuDriven con --gpu-driven.
    goto :fail
)

findstr /c:"hiz=ON" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] No se verifico hiz=ON con --hiz.
    goto :fail
)

findstr /c:"readback=OK" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] El readback de pixeles no reporto OK.
    goto :fail
)

findstr /c:"liveLeaks=NO | gpuBytes=0" "%RUNLOG_GPUDRIVEN%" >nul
if errorlevel 1 (
    echo ERROR: [6b] Se detectaron fugas GPU al finalizar.
    goto :fail
)

if not exist "%PPM_GPUDRIVEN%" (
    echo ERROR: [6b] No se genero %PPM_GPUDRIVEN%.
    goto :fail
)
for %%F in ("%PPM_GPUDRIVEN%") do set "PPM_GPUDRIVEN_SIZE=%%~zF"
echo Frame PPM GPU-Driven+Hi-Z generado: %PPM_GPUDRIVEN% [%PPM_GPUDRIVEN_SIZE% bytes]
if %PPM_GPUDRIVEN_SIZE% LEQ 100000 (
    echo ERROR: [6b] %PPM_GPUDRIVEN% pesa 100000 bytes o menos [%PPM_GPUDRIVEN_SIZE% bytes].
    goto :fail
)

fc /b "%PPM_FILE%" "%PPM_GPUDRIVEN%" >nul 2>&1
if not errorlevel 1 (
    echo   [6b] Paridad PPM [6a] vs [6b]: BIT-EXACT [fc /b OK]
    goto :after_parity_6b
)
set "STAT_6A="
set "STAT_6B="
for /f "tokens=2 delims=()" %%S in ('findstr /c:"readback=OK (" "%RUNLOG_BC7%"') do set "STAT_6A=%%S"
for /f "tokens=2 delims=()" %%S in ('findstr /c:"readback=OK (" "%RUNLOG_GPUDRIVEN%"') do set "STAT_6B=%%S"
if not defined STAT_6A (
    echo ERROR: [6b] No se pudieron extraer estadisticas readback de [6a] para comparar paridad.
    goto :fail
)
if not defined STAT_6B (
    echo ERROR: [6b] No se pudieron extraer estadisticas readback de [6b] para comparar paridad.
    goto :fail
)
echo   [6b] fc /b detecto diferencia menor; comparando estadisticas: [6a]=[%STAT_6A%] vs [6b]=[%STAT_6B%]
set "NONBG_6A=0"
set "NONBG_6B=0"
set "DIST_6A=0"
set "DIST_6B=0"
for /f "tokens=2,4 delims==," %%N in ("%STAT_6A%") do (
    set "NONBG_6A=%%N"
    set "DIST_6A=%%O"
)
for /f "tokens=2,4 delims==," %%N in ("%STAT_6B%") do (
    set "NONBG_6B=%%N"
    set "DIST_6B=%%O"
)
set /a "DIFF_NONBG=NONBG_6A - NONBG_6B"
if %DIFF_NONBG% LSS 0 set /a "DIFF_NONBG=-DIFF_NONBG"
set /a "MAX_NONBG_TOL=(NONBG_6A / 50) + 16"
if %DIFF_NONBG% GTR %MAX_NONBG_TOL% (
    echo ERROR: [6b] Divergencia excesiva en nonBg respecto a [6a]: diff=%DIFF_NONBG%, tol=%MAX_NONBG_TOL% [6a=%NONBG_6A%, 6b=%NONBG_6B%].
    goto :fail
)
set /a "DIFF_DIST=DIST_6A - DIST_6B"
if %DIFF_DIST% LSS 0 set /a "DIFF_DIST=-DIFF_DIST"
set /a "MAX_DIST_TOL=(DIST_6A / 20) + 16"
if %DIFF_DIST% GTR %MAX_DIST_TOL% (
    echo ERROR: [6b] Divergencia excesiva en distinct respecto a [6a]: diff=%DIFF_DIST%, tol=%MAX_DIST_TOL% [6a=%DIST_6A%, 6b=%DIST_6B%].
    goto :fail
)
echo   [6b] Paridad estadistica [6a] vs [6b] OK [diffNonBg=%DIFF_NONBG% ^<= %MAX_NONBG_TOL%, diffDistinct=%DIFF_DIST% ^<= %MAX_DIST_TOL%]
:after_parity_6b

echo   [6c] Camino OPORTUNISTA --mesh-shader-indirect --hiz [VK_EXT_mesh_shader indirecto + Hi-Z, BC7_SRGB + .ixmesh v2, 2 frames, 256x144]...
if exist "%RUNLOG_MESH_IND%" del /q "%RUNLOG_MESH_IND%" >nul 2>&1
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work %RUNTIME_IMAGE% ./build-arm64-vulkan/Runtime/IxionRuntime --offscreen --mesh-shader-indirect --hiz --pak=/work/build-arm64-vulkan/validation_arm64_bc7.pak --shaders=/work/build/Engine/Render/Shaders --tier=1 --width=256 --height=144 --max-frames=2 > "%RUNLOG_MESH_IND%" 2>&1
if errorlevel 1 (
    if exist "%RUNLOG_MESH_IND%" type "%RUNLOG_MESH_IND%"
    echo ERROR: [6c] IxionRuntime --offscreen --mesh-shader-indirect --hiz fallo bajo Mesa Lavapipe.
    goto :fail
)
type "%RUNLOG_MESH_IND%"

findstr /c:"VulkanDevice initialized" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] No se inicializo VulkanDevice.
    goto :fail
)

findstr /c:"geoPath=MeshShaderIndirect" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] No se verifico MeshShaderIndirect con --mesh-shader-indirect.
    goto :fail
)

findstr /c:"hiz=ON" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] No se verifico hiz=ON con --hiz.
    goto :fail
)

findstr /c:"v2=1" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] No se cargo .ixmesh v2 [v2=1].
    goto :fail
)

findstr /c:"readback=OK" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] El readback de pixeles no reporto OK.
    goto :fail
)

findstr /c:"liveLeaks=NO | gpuBytes=0" "%RUNLOG_MESH_IND%" >nul
if errorlevel 1 (
    echo ERROR: [6c] Se detectaron fugas GPU al finalizar.
    goto :fail
)

echo   [6d] Camino OPORTUNISTA --mesh-shader [VK_EXT_mesh_shader directo, BC7_SRGB + .ixmesh v2, 1 frame, 256x144]...
if exist "%RUNLOG_MESH%" del /q "%RUNLOG_MESH%" >nul 2>&1
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work %RUNTIME_IMAGE% ./build-arm64-vulkan/Runtime/IxionRuntime --offscreen --mesh-shader --pak=/work/build-arm64-vulkan/validation_arm64_bc7.pak --shaders=/work/build/Engine/Render/Shaders --tier=1 --width=256 --height=144 --max-frames=1 > "%RUNLOG_MESH%" 2>&1
if errorlevel 1 (
    if exist "%RUNLOG_MESH%" type "%RUNLOG_MESH%"
    echo ERROR: [6d] IxionRuntime --offscreen --mesh-shader fallo bajo Mesa Lavapipe.
    goto :fail
)
type "%RUNLOG_MESH%"

findstr /c:"VulkanDevice initialized" "%RUNLOG_MESH%" >nul
if errorlevel 1 (
    echo ERROR: [6d] No se inicializo VulkanDevice.
    goto :fail
)

findstr /c:"v2=1" "%RUNLOG_MESH%" >nul
if errorlevel 1 (
    echo ERROR: [6d] No se cargo .ixmesh v2 [v2=1].
    goto :fail
)

findstr /c:"geoPath=MeshShader |" "%RUNLOG_MESH%" >nul
if errorlevel 1 (
    echo ERROR: [6d] No se verifico geoPath=MeshShader con --mesh-shader.
    goto :fail
)

findstr /c:"readback=OK" "%RUNLOG_MESH%" >nul
if errorlevel 1 (
    echo ERROR: [6d] El readback de pixeles no reporto OK.
    goto :fail
)

findstr /c:"liveLeaks=NO | gpuBytes=0" "%RUNLOG_MESH%" >nul
if errorlevel 1 (
    echo ERROR: [6d] Se detectaron fugas GPU al finalizar.
    goto :fail
)

echo   [6e] Paquete embebido ARM64 --gpu-driven --hiz [ASTC_6x6_SRGB + .ixmesh v2, 2 frames, 256x144]...
if exist "%RUNLOG_ASTC%" del /q "%RUNLOG_ASTC%" >nul 2>&1
docker run --rm --platform linux/arm64 -v "%REPO_ROOT%:/work" -w /work %RUNTIME_IMAGE% ./build-arm64-vulkan/Runtime/IxionRuntime --offscreen --gpu-driven --hiz --pak=/work/build-arm64-vulkan/validation_arm64_astc.pak --shaders=/work/build/Engine/Render/Shaders --tier=1 --width=256 --height=144 --max-frames=2 > "%RUNLOG_ASTC%" 2>&1
if errorlevel 1 (
    if exist "%RUNLOG_ASTC%" type "%RUNLOG_ASTC%"
    echo ERROR: [6e] IxionRuntime --offscreen --gpu-driven --hiz ASTC 6x6 fallo bajo Mesa Lavapipe.
    goto :fail
)
type "%RUNLOG_ASTC%"

findstr /c:"arch=aarch64" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] No se detecto arch=aarch64 en la salida.
    goto :fail
)

findstr /c:"VulkanDevice initialized" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] No se inicializo VulkanDevice.
    goto :fail
)

findstr /c:"v2=1" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] No se cargo .ixmesh v2 [v2=1].
    goto :fail
)

findstr /c:"geoPath=PrimaryVertexGpuDriven" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] No se verifico geoPath=PrimaryVertexGpuDriven en corrida ASTC.
    goto :fail
)

findstr /c:"hiz=ON" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] No se verifico hiz=ON en corrida ASTC.
    goto :fail
)

findstr /c:"readback=OK" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] El readback de pixeles no reporto OK.
    goto :fail
)

findstr /c:"liveLeaks=NO | gpuBytes=0" "%RUNLOG_ASTC%" >nul
if errorlevel 1 (
    echo ERROR: [6e] Se detectaron fugas GPU al finalizar.
    goto :fail
)

call :cleanup_temp
echo ========================================
echo [IXION ARM64 VULKAN LAVAPIPE GATE] RESULT: PASS
echo ========================================
exit /b 0

:fail
call :cleanup_temp
echo ========================================
echo [IXION ARM64 VULKAN LAVAPIPE GATE] RESULT: FAIL
echo ========================================
exit /b 1

:cleanup_temp
if exist "%FILELOG%" del /q "%FILELOG%" >nul 2>&1
if exist "%RUNLOG_BC7%" del /q "%RUNLOG_BC7%" >nul 2>&1
if exist "%RUNLOG_GPUDRIVEN%" del /q "%RUNLOG_GPUDRIVEN%" >nul 2>&1
if exist "%RUNLOG_MESH_IND%" del /q "%RUNLOG_MESH_IND%" >nul 2>&1
if exist "%RUNLOG_MESH%" del /q "%RUNLOG_MESH%" >nul 2>&1
if exist "%RUNLOG_ASTC%" del /q "%RUNLOG_ASTC%" >nul 2>&1
exit /b 0
