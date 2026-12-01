# Install or remove the Vibepollo Stereo 3D ReShade bridge add-on in a game
# executable folder, matching 64-bit vs 32-bit PE architecture automatically.
param(
    [string]$GameExe = '',
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

function Select-GameExecutable {
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = 'Select a game executable (.exe) for Vibepollo Stereo 3D ReShade add-on'
    $dialog.Filter = 'Executable files (*.exe)|*.exe|All files (*.*)|*.*'
    $dialog.CheckFileExists = $true
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        return $null
    }
    return $dialog.FileName
}

function Get-PeMachine([string]$ExePath) {
    $stream = [System.IO.File]::OpenRead($ExePath)
    try {
        $reader = New-Object System.IO.BinaryReader($stream)
        if ($stream.Length -lt 64) {
            throw "File is too small to be a Windows executable: $ExePath"
        }
        $mz = $reader.ReadUInt16()
        if ($mz -ne 0x5A4D) {
            throw "File does not have an MZ DOS header: $ExePath"
        }
        $stream.Seek(0x3C, [System.IO.SeekOrigin]::Begin) | Out-Null
        $peOffset = $reader.ReadInt32()
        if ($peOffset -lt 64 -or ($peOffset + 6) -gt $stream.Length) {
            throw "Invalid PE header offset in $ExePath"
        }
        $stream.Seek($peOffset, [System.IO.SeekOrigin]::Begin) | Out-Null
        $peSig = $reader.ReadUInt32()
        if ($peSig -ne 0x00004550) {
            throw "Invalid PE signature in $ExePath"
        }
        return $reader.ReadUInt16()
    } finally {
        $stream.Dispose()
    }
}

if ([string]::IsNullOrWhiteSpace($GameExe)) {
    $GameExe = Select-GameExecutable
    if ([string]::IsNullOrWhiteSpace($GameExe)) {
        Write-Host 'Cancelled; no game executable selected.'
        exit 0
    }
}

$resolvedExe = (Resolve-Path -LiteralPath $GameExe -ErrorAction Stop).ProviderPath
if (-not (Test-Path -LiteralPath $resolvedExe -PathType Leaf)) {
    throw "Game executable was not found: $resolvedExe"
}

$gameDir = Split-Path -Parent $resolvedExe
$addon64Dest = Join-Path $gameDir 'vibepollo_stereo3d.addon64'
$addon32Dest = Join-Path $gameDir 'vibepollo_stereo3d.addon32'

if ($Uninstall) {
    $removed = 0
    foreach ($candidate in @($addon64Dest, $addon32Dest)) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            Remove-Item -LiteralPath $candidate -Force
            Write-Host "Removed $candidate"
            $removed++
        }
    }
    if ($removed -eq 0) {
        Write-Host "No Vibepollo Stereo 3D ReShade add-on found in $gameDir"
    }
    exit 0
}

$machine = Get-PeMachine $resolvedExe
if ($machine -eq 0x8664) {
    $addonName = 'vibepollo_stereo3d.addon64'
} elseif ($machine -eq 0x014C) {
    $addonName = 'vibepollo_stereo3d.addon32'
} else {
    throw ("Unsupported PE machine type 0x{0:X4} for {1}. Expected x64 (0x8664) or x86 (0x014C)." -f $machine, $resolvedExe)
}

$sourceAddon = Join-Path $PSScriptRoot $addonName
if (-not (Test-Path -LiteralPath $sourceAddon -PathType Leaf)) {
    throw "Bundled add-on file not found: $sourceAddon"
}

$destAddon = Join-Path $gameDir $addonName
Copy-Item -LiteralPath $sourceAddon -Destination $destAddon -Force
Write-Host "Installed $addonName into $gameDir"

$hasReshade = (Test-Path -LiteralPath (Join-Path $gameDir 'ReShade.ini') -PathType Leaf)
if (-not $hasReshade) {
    foreach ($proxy in @('dxgi.dll', 'd3d11.dll', 'd3d12.dll', 'd3d9.dll', 'd3d10.dll', 'opengl32.dll')) {
        if (Test-Path -LiteralPath (Join-Path $gameDir $proxy) -PathType Leaf) {
            $hasReshade = $true
            break
        }
    }
}

if (-not $hasReshade) {
    Write-Warning "ReShade was not detected in $gameDir. Install ReShade *with full add-on support* and SuperDepth3D (Depth3D) into this folder so ReShade loads $addonName."
} else {
    Write-Host 'Next: enable SuperDepth3D in ReShade, set Output Mode = Side-by-Side (or RGB+D), and pick "Native Half" Stereo Source on your 3DS / VR client.'
}
