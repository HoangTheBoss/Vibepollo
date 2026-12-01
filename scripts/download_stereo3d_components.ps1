# Stage and SHA-256-verify pinned Stereo 3D companion payloads from public
# GitHub releases so MSI/portable packaging stays reproducible and binary-free
# in git.
param(
    [Parameter(Mandatory = $true)][ValidateSet('ai-model', 'reshade')][string]$Component,
    [Parameter(Mandatory = $true)][string]$OutDir,
    [string]$CacheDir = ''
)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

if ([string]::IsNullOrWhiteSpace($CacheDir)) {
    $CacheDir = Join-Path (Split-Path -Parent $OutDir) 'stereo3d-downloads'
}

$AssetsByComponent = @{
    'ai-model' = @(
        @{
            Name = 'dpt256.param'
            Url = 'https://github.com/HoangTheBoss/libstereo3d-depth/releases/download/v0.1.0-stereo3d/dpt256.param'
            Sha256 = 'c9bcae4bbf22d803ac27953e9a9e5cc9feafabff7040500519bc4998c0850e76'
        },
        @{
            Name = 'dpt256.bin'
            Url = 'https://github.com/HoangTheBoss/libstereo3d-depth/releases/download/v0.1.0-stereo3d/dpt256.bin'
            Sha256 = '7a8f672a8734b312e1e6c3ba66392eb4cef07bcda48f1b308391d1df7e6e1de5'
        }
    )
    'reshade' = @(
        @{
            Name = 'vibepollo_stereo3d.addon64'
            Url = 'https://github.com/HoangTheBoss/reshade-vibepollo-stereo3d/releases/download/v0.1.0-stereo3d/vibepollo_stereo3d.addon64'
            Sha256 = '233a8cb818907c1b8ac13dab376fe6ee4d262c279615d040786fceb4be5a0554'
        },
        @{
            Name = 'vibepollo_stereo3d.addon32'
            Url = 'https://github.com/HoangTheBoss/reshade-vibepollo-stereo3d/releases/download/v0.1.0-stereo3d/vibepollo_stereo3d.addon32'
            Sha256 = '6b63f55143e2690ce2b128fc56fb14ccfeec4e8538729517494f52a7e18c959a'
        },
        @{
            Name = 'stereo3d_bridge_cli.py'
            Url = 'https://github.com/HoangTheBoss/reshade-vibepollo-stereo3d/releases/download/v0.1.0-stereo3d/stereo3d_bridge_cli.py'
            Sha256 = 'b295b1baa69b35d7376eee2a5b6f7552256d643d5e9125e7887f1b788a9ef0da'
        },
        @{
            Name = 'README.md'
            Url = 'https://github.com/HoangTheBoss/reshade-vibepollo-stereo3d/releases/download/v0.1.0-stereo3d/README.md'
            Sha256 = '3bf358ee131ac93a2ec1070c642c44109cfb3673c0dfd38d8f7daa2b552eed57'
        }
    )
}

function Test-FileSha256([string]$Path, [string]$ExpectedSha256) {
    if (!(Test-Path -LiteralPath $Path -PathType Leaf)) {
        return $false
    }
    $actual = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
    return $actual.Equals($ExpectedSha256, [System.StringComparison]::OrdinalIgnoreCase)
}

function Get-VerifiedFile([string]$Url, [string]$Path, [string]$ExpectedSha256) {
    if (Test-FileSha256 $Path $ExpectedSha256) {
        return
    }
    if (Test-Path -LiteralPath $Path -PathType Leaf) {
        Remove-Item -LiteralPath $Path -Force
    }

    $partial = "$Path.partial"
    $maxAttempts = 3
    for ($attempt = 1; $attempt -le $maxAttempts; $attempt++) {
        try {
            if (Test-Path -LiteralPath $partial) {
                Remove-Item -LiteralPath $partial -Force
            }
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $partial
            $actual = (Get-FileHash -LiteralPath $partial -Algorithm SHA256).Hash
            if (-not $actual.Equals($ExpectedSha256, [System.StringComparison]::OrdinalIgnoreCase)) {
                throw "SHA-256 mismatch for $Url (expected $ExpectedSha256, got $actual)"
            }
            Move-Item -LiteralPath $partial -Destination $Path -Force
            return
        } catch {
            if (Test-Path -LiteralPath $partial) {
                Remove-Item -LiteralPath $partial -Force
            }
            if ($attempt -ge $maxAttempts -or $_.Exception.Message -like 'SHA-256 mismatch*') {
                throw
            }
            Start-Sleep -Seconds (2 * $attempt)
        }
    }
}

New-Item -ItemType Directory -Path $CacheDir -Force | Out-Null
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

$componentCache = Join-Path $CacheDir $Component
New-Item -ItemType Directory -Path $componentCache -Force | Out-Null

foreach ($asset in $AssetsByComponent[$Component]) {
    $cachedPath = Join-Path $componentCache $asset.Name
    Get-VerifiedFile -Url $asset.Url -Path $cachedPath -ExpectedSha256 $asset.Sha256

    $destPath = Join-Path $OutDir $asset.Name
    if (-not (Test-FileSha256 $destPath $asset.Sha256)) {
        Copy-Item -LiteralPath $cachedPath -Destination $destPath -Force
        if (-not (Test-FileSha256 $destPath $asset.Sha256)) {
            throw "Staged Stereo 3D file failed post-copy SHA-256 verification: $destPath"
        }
    }
}

Write-Output "Verified and staged Stereo 3D '$Component' payload in $OutDir."
