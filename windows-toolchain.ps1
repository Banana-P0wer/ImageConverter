# Toolchain location shared by build-windows.ps1 and package-windows.ps1.
$toolsRoot = Join-Path (Split-Path -Parent $PSScriptRoot) 'Image program\tools'
$qtRoot = if ($env:IMAGE_CONVERTER_QT_ROOT) {
    $env:IMAGE_CONVERTER_QT_ROOT
} else {
    Join-Path $toolsRoot 'msys64\ucrt64'
}
$toolBin = Join-Path $qtRoot 'bin'
