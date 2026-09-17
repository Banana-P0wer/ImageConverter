[CmdletBinding()]
param(
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'

$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$documentsDir = Split-Path -Parent $projectDir
$qtRoot = if ($env:IMAGE_CONVERTER_QT_ROOT) {
    $env:IMAGE_CONVERTER_QT_ROOT
} else {
    Join-Path $documentsDir 'Image program\tools\msys64\ucrt64'
}
$toolBin = Join-Path $qtRoot 'bin'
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

    & $cmake --build $buildDir --parallel
    if ($LASTEXITCODE -ne 0) {
        throw 'Build failed.'
    }

    if (-not $SkipTests) {
        & $ctest --test-dir $buildDir --output-on-failure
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
