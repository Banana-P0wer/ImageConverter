$ErrorActionPreference = 'Stop'
. (Join-Path (Split-Path -Parent $PSScriptRoot) 'packaging\PackageStage.ps1')

$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\')
$testRoot = Join-Path $tempRoot ('package-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $testRoot | Out-Null
try {
    $portable = Join-Path $testRoot 'Portable'
    New-Item -ItemType Directory -Path $portable | Out-Null
    $photo = Join-Path $portable 'private.png'
    $settings = Join-Path $portable 'settings.ini'
    $app = Join-Path $portable 'app.exe'
    foreach ($path in @($photo, $settings, $app)) {
        [IO.File]::WriteAllText($path, 'old')
    }
    $failed = $false
    try {
        Invoke-PackageBuild -Destination $testRoot -Build {
            param($directory)
            [IO.File]::WriteAllText((Join-Path $directory 'partial.zip'), 'partial')
            throw 'Test interruption'
        }
    } catch {
        if ($_.Exception.Message -ne 'Test interruption') { throw }
        $failed = $true
    }
    if (-not $failed -or (Test-Path -LiteralPath (Join-Path $testRoot 'partial.zip')) -or
        [IO.File]::ReadAllText($app) -ne 'old') {
        throw 'A failed build affected the output'
    }

    Invoke-PackageBuild -Destination $testRoot -Build {
        param($directory)
        $folder = Join-Path $directory 'Portable'
        if (Test-Path -LiteralPath $folder) { throw 'Private files are visible to the packager' }
        New-Item -ItemType Directory -Path $folder | Out-Null
        [IO.File]::WriteAllText((Join-Path $folder 'app.exe'), 'new')
        [IO.File]::WriteAllText((Join-Path $directory 'ready.zip'), 'complete')
    }
    if ([IO.File]::ReadAllText($app) -ne 'new' -or
        [IO.File]::ReadAllText((Join-Path $testRoot 'ready.zip')) -ne 'complete' -or
        [IO.File]::ReadAllText($photo) -ne 'old' -or [IO.File]::ReadAllText($settings) -ne 'old' -or
        (Get-ChildItem -LiteralPath $testRoot -Force -Directory -Filter '.package-*')) {
        throw 'Unexpected output or temporary files'
    }
    Write-Host 'Package staging tests passed.'
}
finally {
    $directory = Get-Item -LiteralPath $testRoot -Force
    if ($directory.FullName -eq $testRoot -and $directory.Parent.FullName -eq $tempRoot -and
        $directory.Name -match '^package-test-[0-9a-f]{32}$' -and
        -not ($directory.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        Remove-Item -LiteralPath $directory.FullName -Recurse -Force
    }
}
