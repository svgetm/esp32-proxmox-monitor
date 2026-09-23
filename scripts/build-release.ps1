param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9]+\.[0-9]+\.[0-9]+(?:[-+][0-9A-Za-z.-]+)?$')]
    [string]$Version
)

$ErrorActionPreference = 'Stop'
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$distDir = Join-Path $projectRoot 'dist'
$outputFile = Join-Path $distDir "proxmox-monitor-v$Version.bin"

$pioCommand = Get-Command pio -ErrorAction SilentlyContinue
if ($pioCommand) {
    $pio = $pioCommand.Source
} else {
    $pio = Join-Path $env:USERPROFILE '.platformio\penv\Scripts\pio.exe'
    if (-not (Test-Path -LiteralPath $pio -PathType Leaf)) {
        throw 'PlatformIO CLI was not found. Install PlatformIO or add pio to PATH.'
    }
}

function Invoke-Pio {
    param([string[]]$Arguments)
    & $pio @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "PlatformIO failed with exit code $LASTEXITCODE."
    }
}

function Resolve-FlashFile {
    param(
        [string]$BuildDir,
        [string]$DeclaredPath,
        [string]$Role
    )

    $candidates = [System.Collections.Generic.List[string]]::new()
    $candidates.Add((Join-Path $BuildDir $DeclaredPath))
    $candidates.Add((Join-Path $BuildDir ([System.IO.Path]::GetFileName($DeclaredPath))))

    if ($Role -eq 'bootloader') {
        $candidates.Add((Join-Path $BuildDir 'bootloader.bin'))
    } elseif ($Role -eq 'partition-table') {
        $candidates.Add((Join-Path $BuildDir 'partitions.bin'))
    } elseif ($Role -eq 'app') {
        $candidates.Add((Join-Path $BuildDir 'firmware.bin'))
    }

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }

    throw "Required image '$DeclaredPath' from flasher_args.json was not found."
}

Push-Location $projectRoot
try {
    Write-Host 'Cleaning project...'
    Invoke-Pio -Arguments @('run', '-t', 'clean')
    Write-Host 'Building project...'
    Invoke-Pio -Arguments @('run')

    $argumentFiles = @(Get-ChildItem -LiteralPath (Join-Path $projectRoot '.pio\build') -Recurse -Filter 'flasher_args.json' -File)
    if ($argumentFiles.Count -ne 1) {
        throw "Expected exactly one flasher_args.json, found $($argumentFiles.Count)."
    }

    $argumentsFile = $argumentFiles[0]
    $buildDir = $argumentsFile.DirectoryName
    $flashConfig = Get-Content -LiteralPath $argumentsFile.FullName -Raw | ConvertFrom-Json
    $chip = [string]$flashConfig.extra_esptool_args.chip
    $flashMode = [string]$flashConfig.flash_settings.flash_mode
    $flashFrequency = [string]$flashConfig.flash_settings.flash_freq
    $flashSize = [string]$flashConfig.flash_settings.flash_size

    if (-not $chip -or -not $flashMode -or -not $flashFrequency -or -not $flashSize) {
        throw 'Required flash settings are missing from flasher_args.json.'
    }
    if ($chip -ne 'esp32c6') {
        throw "Expected ESP32-C6, but the current build targets '$chip'."
    }
    if ($flashSize -ne '8MB') {
        throw "Expected 8MB flash, but the current build reports '$flashSize'."
    }

    $roles = @{}
    foreach ($role in @('bootloader', 'app', 'partition-table')) {
        $entry = $flashConfig.$role
        if ($entry) {
            $roles[[string]$entry.file] = $role
        }
    }

    $images = foreach ($property in $flashConfig.flash_files.PSObject.Properties) {
        $offsetText = [string]$property.Name
        $declaredPath = [string]$property.Value
        if ($offsetText -notmatch '^0x[0-9A-Fa-f]+$') {
            throw "Invalid address '$offsetText' in flasher_args.json."
        }
        $role = if ($roles.ContainsKey($declaredPath)) { $roles[$declaredPath] } else { '' }
        $resolvedPath = Resolve-FlashFile -BuildDir $buildDir -DeclaredPath $declaredPath -Role $role
        $fileInfo = Get-Item -LiteralPath $resolvedPath
        if ($fileInfo.Length -eq 0) {
            throw "Required image '$resolvedPath' is empty."
        }
        [PSCustomObject]@{
            Offset = $offsetText
            OffsetValue = [Convert]::ToInt64($offsetText.Substring(2), 16)
            DeclaredPath = $declaredPath
            Path = $resolvedPath
            Size = $fileInfo.Length
        }
    }

    $images = @($images | Sort-Object OffsetValue)
    if ($images.Count -eq 0) {
        throw 'flash_files is missing from flasher_args.json.'
    }
    if (($images.OffsetValue | Select-Object -Unique).Count -ne $images.Count) {
        throw 'Duplicate flash addresses were found in flasher_args.json.'
    }
    if ($images[0].OffsetValue -ne 0) {
        throw 'The merged image cannot be flashed at 0x0 because its first image has a different address.'
    }

    New-Item -ItemType Directory -Path $distDir -Force | Out-Null
    if (Test-Path -LiteralPath $outputFile) {
        Remove-Item -LiteralPath $outputFile -Force
    }

    $mergeArguments = @(
        'pkg', 'exec', '--package', 'tool-esptoolpy', '--',
        'esptool.py', '--chip', $chip, 'merge_bin',
        '--flash_mode', $flashMode,
        '--flash_freq', $flashFrequency,
        '--flash_size', $flashSize,
        '-o', $outputFile
    )
    foreach ($image in $images) {
        $mergeArguments += $image.Offset
        $mergeArguments += $image.Path
    }

    Write-Host 'Merging images from flasher_args.json...'
    Invoke-Pio -Arguments $mergeArguments

    if (-not (Test-Path -LiteralPath $outputFile -PathType Leaf)) {
        throw 'The merged image was not created.'
    }
    $release = Get-Item -LiteralPath $outputFile
    if ($release.Length -le 0 -or $release.Length -gt 8MB) {
        throw "Invalid merged image size: $($release.Length) bytes."
    }

    Write-Host ''
    Write-Host 'Flash layout from flasher_args.json:'
    foreach ($image in $images) {
        Write-Host ("  {0,-9} {1} ({2} bytes)" -f $image.Offset, [System.IO.Path]::GetFileName($image.Path), $image.Size)
    }
    $relativeOutput = "dist/proxmox-monitor-v$Version.bin"
    Write-Host ''
    Write-Host "Release: $($release.FullName)"
    Write-Host "Size: $($release.Length) bytes"
    Write-Host "Flash: python -m esptool --chip $chip write_flash 0x0 $relativeOutput"
} finally {
    Pop-Location
}
