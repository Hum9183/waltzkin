$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force $build | Out-Null
Push-Location $build
try {
    $cmake='C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    $hash = 'AFA5487EFDD285661AFA842C85187CD8C541EDAD92E8D4AA85BE4FCA7476ECCC'
    if (!(Test-Path assimp.tar.gz)) {
        curl.exe -fLsS https://codeload.github.com/assimp/assimp/tar.gz/refs/tags/v6.0.4 -o assimp.tar.gz
    }
    if ((Get-FileHash assimp.tar.gz).Hash -ne $hash) { throw 'Unexpected Assimp archive checksum' }
    tar.exe -xf assimp.tar.gz
    if ($LASTEXITCODE) { throw 'Extraction failed' }
    & $cmake -S assimp-6.0.4 -B importer -G "Visual Studio 17 2022" -A x64 -DASSIMP_BUILD_TESTS=OFF -DASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT=OFF -DASSIMP_BUILD_FBX_IMPORTER=ON -DASSIMP_BUILD_GLTF_IMPORTER=ON -DASSIMP_BUILD_PLY_IMPORTER=ON -DASSIMP_BUILD_OBJ_IMPORTER=ON -DASSIMP_NO_EXPORT=ON -DASSIMP_BUILD_ZLIB=ON -DBUILD_SHARED_LIBS=OFF -DUSE_STATIC_CRT=ON
    if ($LASTEXITCODE) { throw 'CMake configuration failed' }
    & $cmake --build importer --config Release --parallel 6
    if ($LASTEXITCODE) { throw 'Assimp build failed' }
} finally {
    Pop-Location
}
