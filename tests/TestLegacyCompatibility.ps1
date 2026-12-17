$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\packaging\LegacyCompatibility.ps1')

# Simulate the lines produced by the bundled objdump without running a binary.
function Read-SampleHeaders {
    param([string]$p)
    $global:LASTEXITCODE = 0
    if ($p -eq 'unreadable') {
        $global:LASTEXITCODE = 1
        return
    }
    if ($p -eq 'empty') { return }
    if ($p -eq 'x86') { 'sample.exe: file format pei-i386' }
    else { 'sample.dll: file format pei-x86-64' }
    if ($p -eq 'qt6') { '  DLL Name: Qt6Core.dll' }
    else { '  DLL Name: KERNEL32.dll' }
    "  01234567  <none>  0080  $p"
}

Assert-LegacyBinary -Path 'SetFileInformationByHandle' -DependencyReader Read-SampleHeaders
Assert-LegacyBinary -Path 'x86' -DependencyReader Read-SampleHeaders -Installer
foreach ($sample in @('SetThreadDescription', 'GetThreadDescription', 'SetProcessDpiAwarenessContext',
        'GetThreadDpiHostingBehavior', 'GetSystemDpiForProcess', 'qt6', 'x86', 'empty', 'unreadable')) {
    $rejected = $false
    try {
        Assert-LegacyBinary -Path $sample -DependencyReader Read-SampleHeaders
    } catch {
        if ($_.Exception.Message -notmatch [regex]::Escape($sample)) { throw }
        $rejected = $true
    }
    if (!$rejected) { throw "Accepted an incompatible binary: $sample" }
}
$global:LASTEXITCODE = 0
Write-Host 'Legacy import checks passed.'
