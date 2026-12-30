# Copyright (c) 2026 Vaski Embedded BV
# SPDX-License-Identifier: GPL-3.0-only
<#
.SYNOPSIS
    Builds the driver, the ASIO DLL, the settings program and the setup program that installs them.

.DESCRIPTION
    Works in Windows PowerShell and PowerShell 7. The setup programs end up in build\release.

    A driver that is built here is test-signed. Its setup program is only for test PCs: Windows starts that driver only
    with test signing turned on. For other PCs, Microsoft has to sign the driver first:

      1. .\build.ps1 -DriverCab -CertificateThumbprint <EV certificate>
      2. Submit the .cab files from build\release in Partner Center for attestation signing. Unzip the results into one
         folder, with a folder x64 and a folder ARM64 in it.
      3. .\build.ps1 -SignedDriverPath <that folder> -CertificateThumbprint <certificate>

.PARAMETER Platform
    x64, ARM64 or both.

.PARAMETER DriverCab
    Builds only the driver, and puts it in a .cab file per platform to send to Microsoft.

.PARAMETER SignedDriverPath
    The folder with the driver that Microsoft signed.

.PARAMETER CertificateThumbprint
    Signs the .cab files, the DLL and the programs with this certificate, through sign-files.ps1.
#>
[CmdletBinding()]
param(
    [ValidateSet('x64', 'ARM64')]
    [string[]] $Platform = @('x64', 'ARM64'),

    [switch] $DriverCab,

    [string] $SignedDriverPath,

    [string] $CertificateThumbprint
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$source = (Resolve-Path (Join-Path $PSScriptRoot '..\src')).Path
$out = Join-Path $source 'vsfiles\out'
$release = Join-Path $PSScriptRoot 'release'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\amd64\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild was not found. Install Visual Studio with the C++ desktop workload.' }

function Invoke-Build([string] $Solution, [string] $BuildPlatform, [string[]] $Options = @()) {
    Write-Host "== $Solution, $BuildPlatform" -ForegroundColor Cyan
    & $msbuild (Join-Path $source $Solution) /restore /p:RestorePackagesConfig=true /p:Configuration=Release "/p:Platform=$BuildPlatform" /m /nologo /v:minimal $Options | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "The build of $Solution for $BuildPlatform failed." }
}

function Invoke-Sign([string[]] $Path) {
    if ($CertificateThumbprint) {
        & (Join-Path $PSScriptRoot 'sign-files.ps1') -Path $Path -CertificateThumbprint $CertificateThumbprint | Out-Host
    }
}

New-Item $release -ItemType Directory -Force | Out-Null

foreach ($buildPlatform in $Platform) {
    if (-not $SignedDriverPath) {
        Invoke-Build 'uac2-driver\VaskiUSBAudioDriver.sln' $buildPlatform
    }

    if ($DriverCab) {
        # Microsoft makes the catalog, so that stays out of the .cab file.
        $driver = Join-Path $out "VaskiUSBAudioDriver\$buildPlatform\Release"
        $directives = Join-Path $release "$buildPlatform.ddf"
        @(
            '.OPTION EXPLICIT'
            '.Set MaxDiskSize=0'
            '.Set CompressionType=MSZIP'
            '.Set Cabinet=on'
            '.Set Compress=on'
            ".Set CabinetNameTemplate=VaskiUSBAudio-$buildPlatform.cab"
            ".Set DiskDirectoryTemplate=`"$release`""
            '.Set InfFileName=NUL'
            '.Set RptFileName=NUL'
            ".Set DestinationDir=$buildPlatform"
            "`"$driver\VaskiUSBAudioDriver\VaskiUSBAudio.inf`""
            "`"$driver\VaskiUSBAudioDriver\VaskiUSBAudio.sys`""
            "`"$driver\VaskiUSBAudio.pdb`""
        ) | Set-Content $directives -Encoding ascii
        & "$env:SystemRoot\System32\makecab.exe" /F $directives | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "The .cab file for $buildPlatform couldn't be made." }
        Remove-Item $directives

        $cab = Join-Path $release "VaskiUSBAudio-$buildPlatform.cab"
        Invoke-Sign $cab
        Write-Host "Made $cab"
        continue
    }

    # The ARM64EC build makes a DLL that both ARM64 and x64 music programs can load.
    $asioPlatform = if ($buildPlatform -eq 'ARM64') { 'ARM64EC' } else { 'x64' }
    Invoke-Build 'uac2-asio\USBAsio.sln' $asioPlatform
    Invoke-Build 'uac2-control-panel\VaskiUSBAsioControlPanel.sln' $buildPlatform
    Invoke-Sign (Join-Path $out "USBAsio\$asioPlatform\Release\VaskiUSBAsio.dll"), (Join-Path $out "uac2-control-panel\$buildPlatform\Release\VaskiUSBAsioControlPanel.exe")

    # Always rebuild the setup program, because it holds copies of the other files.
    $options = @('/t:Rebuild')
    $name = "VaskiUSBAudioSetup-$buildPlatform-test.exe"
    if ($SignedDriverPath) {
        $inf = @(Get-ChildItem (Join-Path $SignedDriverPath $buildPlatform) -Recurse -File -Filter 'VaskiUSBAudio.inf')
        if ($inf.Count -ne 1) { throw "There must be one VaskiUSBAudio.inf in the folder $buildPlatform of $SignedDriverPath." }
        $catalog = Get-AuthenticodeSignature (Join-Path $inf[0].DirectoryName 'VaskiUSBAudio.cat')
        if (($catalog.Status -ne 'Valid') -or ($catalog.SignerCertificate.Subject -notlike '*Microsoft Windows Hardware Compatibility Publisher*')) {
            throw "Microsoft didn't sign the driver in $($inf[0].DirectoryName)."
        }
        $options += "/p:SignedDriverFolder=$($inf[0].DirectoryName)"
        $name = "VaskiUSBAudioSetup-$buildPlatform.exe"
    }
    Invoke-Build 'setup\VaskiUSBAudioSetup.sln' $buildPlatform $options

    $setup = Join-Path $release $name
    Copy-Item (Join-Path $out "setup\$buildPlatform\Release\VaskiUSBAudioSetup.exe") $setup -Force
    Invoke-Sign $setup
    Write-Host "Made $setup" -ForegroundColor Green
}
