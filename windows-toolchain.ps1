# Toolchain lookup shared by build-windows.ps1 and package-windows.ps1.
# An environment variable wins; otherwise the portable tools folder next to the
# project is tried first, then the standard install locations.
function Find-FirstPath([string[]]$candidates) {
    $candidates | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -First 1
}

$portableTools = Join-Path (Split-Path -Parent $PSScriptRoot) 'Image program\tools'

$qtRoot = if ($env:IMAGE_CONVERTER_QT_ROOT) {
    $env:IMAGE_CONVERTER_QT_ROOT
} else {
    Find-FirstPath @(
        (Join-Path $portableTools 'msys64\ucrt64'),
        'C:\msys64\ucrt64'
    )
}
if (-not $qtRoot) {
    throw 'MSYS2 UCRT64 not found. Install it as described in README.md or set IMAGE_CONVERTER_QT_ROOT.'
}
$toolBin = Join-Path $qtRoot 'bin'

$innoCompiler = if ($env:IMAGE_CONVERTER_ISCC) {
    $env:IMAGE_CONVERTER_ISCC
} else {
    Find-FirstPath @(
        (Join-Path $portableTools 'inno\ISCC.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe')
    )
}
