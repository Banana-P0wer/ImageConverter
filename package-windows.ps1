[CmdletBinding()]
param(
    [switch]$SkipBuild
)

$ErrorActionPreference = 'Stop'

$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $projectDir 'windows-toolchain.ps1')
. (Join-Path $projectDir 'packaging\PackageStage.ps1')
$pluginRoot = Join-Path $qtRoot 'share\qt5\plugins'
$buildScript = Join-Path $projectDir 'build-windows.ps1'
$dependencyReader = Join-Path $toolBin 'objdump.exe'
$builtExe = Join-Path $projectDir 'build\bin\ImageConverter.exe'
$distRoot = Join-Path $projectDir 'dist'
$portableDir = Join-Path $distRoot 'ImageConverter'
$portableReadme = Join-Path $projectDir 'packaging\README-portable.txt'
$versionMatch = Select-String -LiteralPath (Join-Path $projectDir 'CMakeLists.txt') `
    -Pattern 'project\(ImageConverter VERSION ([0-9.]+)'
if (-not $versionMatch) {
    throw 'Project version not found in CMakeLists.txt'
}
$appVersion = $versionMatch.Matches[0].Groups[1].Value
$archivePath = Join-Path $distRoot "ImageConverter-$appVersion-Windows10-1607-x64.zip"
$installerScript = Join-Path $projectDir 'packaging\windows-installer.iss'
$installerPath = Join-Path $distRoot "ImageConverter-$appVersion-Setup-Windows10-1607-x64.exe"
$checksumPath = Join-Path $distRoot "ImageConverter-$appVersion-SHA256.txt"

if (-not $SkipBuild) {
    & $buildScript
    if ($LASTEXITCODE -ne 0) {
        throw 'Build before packaging failed.'
    }
}

$runtimeFiles = @(
    (Join-Path $toolBin 'Qt5Core.dll'),
    (Join-Path $toolBin 'Qt5Gui.dll'),
    (Join-Path $toolBin 'Qt5Widgets.dll')
)
$pluginFiles = @{
    'platforms\qwindows.dll' = Join-Path $pluginRoot 'platforms\qwindows.dll'
    'imageformats\qjpeg.dll' = Join-Path $pluginRoot 'imageformats\qjpeg.dll'
    'imageformats\qwebp.dll' = Join-Path $pluginRoot 'imageformats\qwebp.dll'
    'styles\qwindowsvistastyle.dll' = Join-Path $pluginRoot 'styles\qwindowsvistastyle.dll'
}

foreach ($requiredFile in @(
        $dependencyReader,
        $builtExe,
        $installerScript,
        $portableReadme
    ) + $runtimeFiles + $pluginFiles.Values) {
    if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
        throw "Packaging input not found: $requiredFile"
    }
}

Invoke-PackageBuild -Destination $distRoot -Build {
    param($packageRoot)
    $portableDir = Join-Path $packageRoot (Split-Path -Leaf $portableDir)
    $portableExe = Join-Path $portableDir 'ImageConverter.exe'
    $archivePath = Join-Path $packageRoot (Split-Path -Leaf $archivePath)
    $installerPath = Join-Path $packageRoot (Split-Path -Leaf $installerPath)
    $checksumPath = Join-Path $packageRoot (Split-Path -Leaf $checksumPath)
    New-Item -ItemType Directory -Path $portableDir | Out-Null

    Copy-Item -LiteralPath $builtExe -Destination $portableExe
    Copy-Item -LiteralPath $portableReadme -Destination (Join-Path $portableDir 'README.txt')
    foreach ($runtimeFile in $runtimeFiles) {
        Copy-Item -LiteralPath $runtimeFile -Destination $portableDir
    }
    foreach ($relativePath in $pluginFiles.Keys) {
        $destination = Join-Path $portableDir $relativePath
        $destinationDirectory = Split-Path -Parent $destination
        if (-not (Test-Path -LiteralPath $destinationDirectory -PathType Container)) {
            New-Item -ItemType Directory -Path $destinationDirectory | Out-Null
        }
        Copy-Item -LiteralPath $pluginFiles[$relativePath] -Destination $destination
    }

    $deployedNames = @{}
    $dependencyQueue = [System.Collections.Generic.Queue[System.IO.FileInfo]]::new()
    Get-ChildItem -LiteralPath $portableDir -Recurse -File |
        Where-Object { $_.Extension -in @('.exe', '.dll') } |
        ForEach-Object {
            $deployedNames[$_.Name.ToLowerInvariant()] = $true
            $dependencyQueue.Enqueue($_)
        }

    while ($dependencyQueue.Count -gt 0) {
        $binary = $dependencyQueue.Dequeue()
        $dependencyLines = & $dependencyReader -p $binary.FullName |
            Select-String -Pattern '^\s*DLL Name:\s*(.+)$'
        if ($LASTEXITCODE -ne 0) {
            throw "Could not inspect dependencies of $($binary.FullName)"
        }

        foreach ($line in $dependencyLines) {
            $dependencyName = $line.Matches[0].Groups[1].Value.Trim()
            $dependencyKey = $dependencyName.ToLowerInvariant()
            if ($deployedNames.ContainsKey($dependencyKey)) {
                continue
            }

            $toolDependency = Join-Path $toolBin $dependencyName
            if (Test-Path -LiteralPath $toolDependency -PathType Leaf) {
                $copiedDependency = Copy-Item -LiteralPath $toolDependency `
                    -Destination (Join-Path $portableDir $dependencyName) -PassThru
                $deployedNames[$dependencyKey] = $true
                $dependencyQueue.Enqueue($copiedDependency)
                continue
            }

            $systemDependency = Join-Path $env:SystemRoot "System32\$dependencyName"
            $isApiSet = $dependencyName -match '^(api|ext)-ms-win-'
            if ($isApiSet -or (Test-Path -LiteralPath $systemDependency -PathType Leaf)) {
                $deployedNames[$dependencyKey] = $true
                continue
            }

            throw "Unresolved runtime dependency: $dependencyName (used by $($binary.Name))"
        }
    }

    foreach ($binary in Get-ChildItem -LiteralPath $portableDir -Recurse -File |
            Where-Object { $_.Extension -in @('.exe', '.dll') }) {
        if (& $dependencyReader -p $binary.FullName |
            Select-String -SimpleMatch 'SetThreadDescription') {
            throw "Windows 10 1607-incompatible import in $($binary.Name)"
        }
    }

    # Optional Authenticode signing so SmartScreen sees a known publisher. Set IMAGE_CONVERTER_SIGN_PFX
    # to a code-signing certificate (.pfx) and IMAGE_CONVERTER_SIGN_PASSWORD to its password.
    $signingCertificate = if ($env:IMAGE_CONVERTER_SIGN_PFX) {
        New-Object System.Security.Cryptography.X509Certificates.X509Certificate2(
            $env:IMAGE_CONVERTER_SIGN_PFX, $env:IMAGE_CONVERTER_SIGN_PASSWORD)
    }
    function Add-Signature([string]$path) {
        if (-not $signingCertificate) {
            return
        }
        $signature = Set-AuthenticodeSignature -LiteralPath $path -Certificate $signingCertificate `
            -HashAlgorithm SHA256 -TimestampServer 'http://timestamp.digicert.com'
        if (-not $signature.SignerCertificate) {
            throw "Signing failed for ${path}: $($signature.StatusMessage)"
        }
    }
    Add-Signature $portableExe

    Compress-Archive -LiteralPath $portableDir -DestinationPath $archivePath -CompressionLevel Optimal

    if ($innoCompiler) {
        & $innoCompiler /Qp "/O$packageRoot" "/DMySourceDir=$portableDir" "/DMyAppVersion=$appVersion" $installerScript
        if ($LASTEXITCODE -ne 0) {
            throw 'Installer compilation failed.'
        }
        if (-not (Test-Path -LiteralPath $installerPath -PathType Leaf)) {
            throw "Installer output not found: $installerPath"
        }
        if (& $dependencyReader -p $installerPath |
            Select-String -SimpleMatch 'SetThreadDescription') {
            throw 'Windows 10 1607-incompatible import in installer.'
        }
        Add-Signature $installerPath
    }
    else {
        Write-Warning 'Inno Setup 6 not found; installer was skipped. Set IMAGE_CONVERTER_ISCC to ISCC.exe.'
    }

    # sha256sum format, so a download can be checked with Get-FileHash or sha256sum -c.
    $checksumLines = foreach ($file in @($archivePath, $installerPath) | Where-Object { Test-Path -LiteralPath $_ }) {
        '{0}  {1}' -f (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant(), (Split-Path -Leaf $file)
    }
    [System.IO.File]::WriteAllLines($checksumPath, [string[]]$checksumLines)
}

Write-Host ''
Write-Host "Portable folder: $portableDir"
Write-Host "Transfer archive: $archivePath"
if (-not $env:IMAGE_CONVERTER_SIGN_PFX) {
    Write-Host 'Not signed: IMAGE_CONVERTER_SIGN_PFX is not set.'
}
if ($innoCompiler) {
    Write-Host "Single-file installer: $installerPath"
}
Write-Host "Checksums: $checksumPath"
