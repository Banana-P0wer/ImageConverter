[CmdletBinding()]
param(
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'

$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $projectDir 'windows-toolchain.ps1')
$buildDir = Join-Path $projectDir 'build'
$cmake = Join-Path $toolBin 'cmake.exe'
$ctest = Join-Path $toolBin 'ctest.exe'
$ninja = Join-Path $toolBin 'ninja.exe'
$compiler = Join-Path $toolBin 'g++.exe'

foreach ($requiredFile in @($cmake, $ctest, $ninja, $compiler)) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Build tool not found: $requiredFile"
    }
}

$previousPath = $env:Path
try {
    $env:Path = "$toolBin;$previousPath"
    & $cmake -S $projectDir -B $buildDir -G Ninja `
        '-DCMAKE_BUILD_TYPE=Release' `
        "-DCMAKE_PREFIX_PATH=$qtRoot" `
        "-DCMAKE_CXX_COMPILER=$compiler"
    if ($LASTEXITCODE -ne 0) {
        throw 'CMake configuration failed.'
    }

    # Each Qt translation unit can need hundreds of MB of compiler memory.
    $jobs = if ($env:CMAKE_BUILD_PARALLEL_LEVEL) {
        $env:CMAKE_BUILD_PARALLEL_LEVEL
    } else {
        [Math]::Min(4, [Environment]::ProcessorCount)
    }
    & $cmake --build $buildDir --parallel $jobs
    if ($LASTEXITCODE -ne 0) {
        throw 'Build failed.'
    }

    if (-not $SkipTests) {
        & $ctest --test-dir $buildDir --output-on-failure --timeout 120
        if ($LASTEXITCODE -ne 0) {
            throw 'Automated tests failed.'
        }
    }
}
finally {
    $env:Path = $previousPath
}

Write-Host ''
Write-Host "Ready: $buildDir\bin\ImageConverter.exe"
