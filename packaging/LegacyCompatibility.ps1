# Windows 10 1607 (build 14393), x64, Qt 5. This screens static imports
# only. Runtime loading and driver support still need a test on the target OS.
function Assert-LegacyBinary {
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string]$DependencyReader,
        [switch]$Installer
    )

    # The thread description APIs require dynamic lookup in KernelBase on
    # 1607. The process DPI context and hosting APIs arrived in later releases.
    $unsupported = '\b([GS]etThreadDescription|SetProcessDpiAwarenessContext|GetSystemDpiForProcess|[GS]etThreadDpiHostingBehavior|GetWindowDpiHostingBehavior)\b'
    $qt6 = '^\s*DLL Name:\s*Qt6\S*\.dll\s*$'
    $format = '\bfile format\s+pei-\S+\s*$'
    $lines = @(& $DependencyReader -p $Path |
        Select-String -Pattern $format, $unsupported, $qt6, '^\s*DLL Name:')
    if ($LASTEXITCODE -ne 0 -or !($lines -match $format) -or !($lines -match '^\s*DLL Name:')) {
        throw "Cannot inspect Windows imports: $Path"
    }
    # Inno Setup may use a 32-bit bootstrapper for an x64 application.
    if (!$Installer -and !($lines -match '\bfile format\s+pei-x86-64\s*$')) {
        throw "Expected an x64 application or library: $Path"
    }
    foreach ($line in $lines) {
        if ($line.Line -match $unsupported -or $line.Line -match $qt6) {
            throw "Incompatible with Windows 10 1607: $Path ($($line.Line.Trim()))"
        }
    }
}
