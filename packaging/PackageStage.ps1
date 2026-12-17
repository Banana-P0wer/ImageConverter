# Assemble archives and installers in a new directory. A portable app in dist\
# may contain settings or photos. Never delete or redistribute those files.
function Invoke-PackageBuild {
    param(
        [Parameter(Mandatory)][string]$Destination,
        [Parameter(Mandatory)][scriptblock]$Build
    )

    $root = [System.IO.Path]::GetFullPath($Destination).TrimEnd('\')
    if (-not (Test-Path -LiteralPath $root -PathType Container)) {
        New-Item -ItemType Directory -Path $root | Out-Null
    }
    if ((Get-Item -LiteralPath $root -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Refusing to publish through a linked directory: $root"
    }
    $stage = Join-Path $root ('.package-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage | Out-Null
    try {
        & $Build $stage

        # Validate all target directories before publishing any file.
        $entries = Get-ChildItem -LiteralPath $stage -Recurse -Force
        foreach ($entry in $entries) {
            $target = Join-Path $root $entry.FullName.Substring($stage.Length + 1)
            if ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Unexpected link in build: $($entry.FullName)"
            }
            if (Test-Path -LiteralPath $target) {
                $existing = Get-Item -LiteralPath $target -Force
                if (($existing.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                    ($entry.PSIsContainer -ne $existing.PSIsContainer)) {
                    throw "Unexpected output path: $target"
                }
            }
        }
        foreach ($entry in $entries) {
            if ($entry.PSIsContainer) { continue }
            $target = Join-Path $root $entry.FullName.Substring($stage.Length + 1)
            $parent = Split-Path -Parent $target
            if (-not (Test-Path -LiteralPath $parent -PathType Container)) {
                New-Item -ItemType Directory -Path $parent -Force | Out-Null
            }
            if (Test-Path -LiteralPath $target -PathType Leaf) {
                [IO.File]::Replace($entry.FullName, $target, [System.Management.Automation.Language.NullString]::Value)
            } else {
                [IO.File]::Move($entry.FullName, $target)
            }
        }
    }
    finally {
        # Only this invocation's private staging directory is disposable.
        $resolved = Get-Item -LiteralPath $stage -Force -ErrorAction SilentlyContinue
        if ($resolved -and $resolved.Parent.FullName -eq $root -and
            $resolved.FullName -eq $stage -and $resolved.Name -match '^\.package-[0-9a-f]{32}$' -and
            -not ($resolved.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            Remove-Item -LiteralPath $resolved.FullName -Recurse -Force
        }
    }
}
