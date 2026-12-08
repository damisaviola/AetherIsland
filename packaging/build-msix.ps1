<#
.SYNOPSIS
    Builds (and optionally signs/installs) the Aether Island MSIX package.

.DESCRIPTION
    Stages the Release executable with AppxManifest.xml and generated logo
    assets, packs them with makeappx.exe, and optionally signs the package.

    The manifest declares the packaged-media capabilities:
      * runFullTrust       - required for the full-trust Win32 entry point.
      * globalMediaControl - required for SMTC access from a packaged app.

    Signing requires a code-signing certificate whose subject matches the
    manifest publisher (CN=AetherIsland for local development builds).
    Use -CreateDevCertificate for a self-signed development certificate.
    A self-signed package installs only on machines that trust that
    certificate; public distribution requires a trusted certificate or
    submission through the Microsoft Store.

.EXAMPLE
    .\build-msix.ps1
    Builds bin\x64\Release\AetherIsland.msix (unsigned).

.EXAMPLE
    .\build-msix.ps1 -CreateDevCertificate -Install
    Creates (or reuses) the development certificate, signs the package,
    trusts the certificate (LocalMachine\TrustedPeople; elevation required),
    and installs it.
#>
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release',

    [switch]$CreateDevCertificate,

    [string]$PfxPath = '',
    [string]$PfxPassword = 'AetherIsland',

    [switch]$Install
)

$ErrorActionPreference = 'Stop'

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$rootDir = Split-Path -Parent $scriptDir
$buildDir = Join-Path $scriptDir 'build'
$stagingDir = Join-Path $buildDir 'staging'
$assetsDir = Join-Path $stagingDir 'Assets'
$packagePath = Join-Path $buildDir 'AetherIsland.msix'
$exePath = Join-Path $rootDir "bin\x64\$Configuration\AetherIsland.exe"

if (-not (Test-Path $exePath)) {
    throw "Executable not found: $exePath. Build the $Configuration configuration first."
}

function Find-SdkTool([string]$name) {
    $binRoot = 'C:\Program Files (x86)\Windows Kits\10\bin'
    $tool = Get-ChildItem $binRoot -Recurse -Filter $name -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -like '*\x64\*' } |
        Sort-Object FullName -Descending |
        Select-Object -First 1
    if (-not $tool) {
        throw "$name not found under $binRoot. Install the Windows SDK."
    }
    return $tool.FullName
}

function New-RoundedRectPath([System.Drawing.Graphics]$graphics, [float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $diameter = $r * 2
    $path.AddArc($x, $y, $diameter, $diameter, 180, 90)
    $path.AddArc($x + $w - $diameter, $y, $diameter, $diameter, 270, 90)
    $path.AddArc($x + $w - $diameter, $y + $h - $diameter, $diameter, $diameter, 0, 90)
    $path.AddArc($x, $y + $h - $diameter, $diameter, $diameter, 90, 90)
    $path.CloseFigure()
    return $path
}

function New-PackageAsset([string]$path, [int]$size) {
    Add-Type -AssemblyName System.Drawing
    $bitmap = New-Object System.Drawing.Bitmap $size, $size
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $graphics.Clear([System.Drawing.Color]::Transparent)

    $margin = [float]$size * 0.04
    $inner = [float]$size - 2 * $margin
    $tilePath = New-RoundedRectPath $graphics $margin $margin $inner $inner ([float]$size * 0.22)
    $tileBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 16, 16, 20))
    $graphics.FillPath($tileBrush, $tilePath)

    $pillW = [float]$size * 0.62
    $pillH = [float]$size * 0.30
    $pillX = ([float]$size - $pillW) / 2
    $pillY = ([float]$size - $pillH) / 2
    $pillPath = New-RoundedRectPath $graphics $pillX $pillY $pillW $pillH ($pillH / 2)
    $pillBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 0, 0, 0))
    $penWidth = [Math]::Max(1.0, [float]$size * 0.02)
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(220, 255, 255, 255)), $penWidth
    $graphics.FillPath($pillBrush, $pillPath)
    $graphics.DrawPath($pen, $pillPath)

    $barBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(255, 101, 217, 139))
    $barWidth = [float]$size * 0.045
    $gap = [float]$size * 0.055
    $heights = @(0.35, 0.85, 0.55, 1.0, 0.65)
    $totalWidth = 5 * $barWidth + 4 * $gap
    $startX = ([float]$size - $totalWidth) / 2
    $centerY = [float]$size / 2
    for ($i = 0; $i -lt 5; $i++) {
        $barHeight = [float]$size * 0.075 * $heights[$i] * 2
        $x = $startX + $i * ($barWidth + $gap)
        $y = $centerY - $barHeight / 2
        $barPath = New-RoundedRectPath $graphics $x $y $barWidth $barHeight ($barWidth / 2)
        $graphics.FillPath($barBrush, $barPath)
    }

    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bitmap.Dispose()
}

if (Test-Path $stagingDir) {
    Remove-Item $stagingDir -Recurse -Force
}
New-Item -ItemType Directory -Path $assetsDir -Force | Out-Null

Copy-Item $exePath (Join-Path $stagingDir 'AetherIsland.exe')
Copy-Item (Join-Path $scriptDir 'AppxManifest.xml') (Join-Path $stagingDir 'AppxManifest.xml')
New-PackageAsset (Join-Path $assetsDir 'StoreLogo.png') 50
New-PackageAsset (Join-Path $assetsDir 'Square150x150Logo.png') 150
New-PackageAsset (Join-Path $assetsDir 'Square44x44Logo.png') 44

$makeappx = Find-SdkTool 'makeappx.exe'
& $makeappx pack /d $stagingDir /p $packagePath /o
if ($LASTEXITCODE -ne 0) {
    throw "makeappx failed with exit code $LASTEXITCODE."
}

Write-Host "Packed: $packagePath"

$certificate = $null
if ($CreateDevCertificate) {
    $certificate = Get-ChildItem 'Cert:\CurrentUser\My' |
        Where-Object { $_.Subject -eq 'CN=AetherIsland' } |
        Select-Object -First 1
    if (-not $certificate) {
        $certificate = New-SelfSignedCertificate `
            -Type Custom `
            -Subject 'CN=AetherIsland' `
            -KeyUsage DigitalSignature `
            -KeyExportPolicy Exportable `
            -HashAlgorithm SHA256 `
            -KeyLength 2048 `
            -CertStoreLocation 'Cert:\CurrentUser\My' `
            -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    }

    $securePassword = ConvertTo-SecureString -String $PfxPassword -Force -AsPlainText
    $PfxPath = Join-Path $buildDir 'AetherIsland-dev.pfx'
    Export-PfxCertificate -Cert $certificate -FilePath $PfxPath -Password $securePassword | Out-Null
    Export-Certificate -Cert $certificate -FilePath (Join-Path $buildDir 'AetherIsland-dev.cer') | Out-Null
    Write-Host "Development certificate: $($certificate.Thumbprint)"
}

if ($PfxPath) {
    $signtool = Find-SdkTool 'signtool.exe'
    & $signtool sign /fd SHA256 /f $PfxPath /p $PfxPassword $packagePath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool failed with exit code $LASTEXITCODE."
    }
    Write-Host "Signed: $packagePath"
}

if ($Install) {
    $cerPath = Join-Path $buildDir 'AetherIsland-dev.cer'
    if (Test-Path $cerPath) {
        # AppX deployment requires the signing root in LocalMachine trust
        # (elevation needed). Fall back to the current-user store, which is
        # not sufficient on its own but keeps the certificate available.
        try {
            Import-Certificate -FilePath $cerPath -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' -ErrorAction Stop | Out-Null
        }
        catch {
            Write-Warning "LocalMachine certificate import failed ($($_.Exception.Message)). Import the .cer into LocalMachine\TrustedPeople from an elevated shell, then rerun with -Install."
            Import-Certificate -FilePath $cerPath -CertStoreLocation 'Cert:\CurrentUser\TrustedPeople' | Out-Null
        }
    }

    Add-AppxPackage -Path $packagePath
    $package = Get-AppxPackage -Name AetherIsland
    Write-Host "Installed: $($package.PackageFullName)"
    Write-Host "Launch with: shell:AppsFolder\$($package.PackageFamilyName)!AetherIsland"
}
