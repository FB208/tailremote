[CmdletBinding()]
param(
    [ValidateSet('x64')][string]$Architecture='x64',
    [string]$Version='2.0.0',
    [string]$Cache=(Join-Path $env:LOCALAPPDATA 'TailRemoteBuild'),
    [string]$OutputDir=(Join-Path (Split-Path $PSScriptRoot -Parent) 'dist'),
    [string]$SignThumbprint=$env:SIGN_THUMBPRINT,
    [string]$SignTimestampServer=$(if ($env:SIGN_TIMESTAMP_SERVER) { $env:SIGN_TIMESTAMP_SERVER } else { 'http://timestamp.sectigo.com' }),
    [switch]$SkipBuild
)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent

$signToolPath=$null
if ($SignThumbprint) {
    $cmd=Get-Command signtool.exe -ErrorAction SilentlyContinue
    if ($cmd) {
        $signToolPath=$cmd.Source
    } else {
        $sdkTool=Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Recurse -Filter 'signtool.exe' -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\' } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($sdkTool) { $signToolPath=$sdkTool.FullName }
    }
    if (-not $signToolPath) {
        throw "SignThumbprint was provided, but signtool.exe was not found in PATH or Windows 10 SDK."
    }
}

function Invoke-CodeSign([string]$FilePath) {
    if (-not $SignThumbprint) { return }
    Write-Host "Signing $FilePath..."
    & $signToolPath sign /v /as /fd sha256 /sha1 $SignThumbprint /tr $SignTimestampServer /td sha256 $FilePath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool sign failed for $FilePath (exit $LASTEXITCODE)"
    }
    & $signToolPath verify /pa /all /v $FilePath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool verify failed for $FilePath (exit $LASTEXITCODE)"
    }
}

if ($SkipBuild) {
    $out=Join-Path (Resolve-Path $Cache).Path "build-$Architecture\Release"
} else {
    $buildArgs=@{ Architecture=$Architecture; Version=$Version; Cache=$Cache }
    $out=(& "$PSScriptRoot/build.ps1" @buildArgs | Select-Object -Last 1)
}
$exePath=Join-Path $out 'TailRemote.exe'
if (!(Test-Path -LiteralPath $exePath)) {
    throw "Release binaries not found in $out"
}
$expectedVer=($Version -replace '^[vV]','')
if ($expectedVer -match '^(\d+\.\d+\.\d+)') {
    $numericVer=$Matches[1]
    $actualVer=(Get-Item -LiteralPath $exePath).VersionInfo.FileVersion
    if (-not $actualVer -or ($actualVer -ne $numericVer -and -not $actualVer.StartsWith("$numericVer."))) {
        throw "TailRemote.exe FileVersion mismatch: expected $numericVer, got '$actualVer'"
    }
}

New-Item -ItemType Directory -Force $OutputDir | Out-Null
$stage=Join-Path ([System.IO.Path]::GetTempPath()) ("TailRemote-stage-" + [System.Guid]::NewGuid().ToString('N'))
$bundle=Join-Path $stage 'TailRemote'
New-Item -ItemType Directory -Force $bundle | Out-Null
try {
    $required=@('TailRemote.exe','tailremote.com')
    foreach($name in $required){
        $src=Join-Path $out $name
        if(!(Test-Path -LiteralPath $src)){ throw "Missing required release file: $src" }
        $dst=Join-Path $bundle $name
        Copy-Item -LiteralPath $src -Destination $dst -Force
        Invoke-CodeSign $dst
    }
    Copy-Item -LiteralPath (Join-Path $out 'Web') -Destination (Join-Path $bundle 'Web') -Recurse -Force
    $stagedIcon180 = Join-Path $bundle 'Web\icon-180.png'
    if (Test-Path -LiteralPath $stagedIcon180) { Remove-Item -LiteralPath $stagedIcon180 -Force }
    $minifyScript = Join-Path $root 'scripts\minify-web.py'
    $pythonExe = $null
    $pythonArgs = @()
    foreach ($cand in @(
        @{ Name = 'py'; Args = @('-3') },
        @{ Name = 'python'; Args = @() },
        @{ Name = 'python3'; Args = @() }
    )) {
        $cmd = Get-Command $cand.Name -ErrorAction SilentlyContinue
        if (-not $cmd) { continue }
        try {
            & $cmd.Source @($cand.Args) -c "import sys; raise SystemExit(0 if sys.version_info[0] == 3 else 1)" 2>$null | Out-Null
            if ($LASTEXITCODE -eq 0) {
                $pythonExe = $cmd.Source
                $pythonArgs = $cand.Args
                break
            }
        } catch {
            continue
        }
    }
    if (-not $pythonExe) {
        throw "A working Python 3 interpreter is required to minify Web assets and package Windows release artifacts."
    }
    & $pythonExe @pythonArgs -m pip install --disable-pip-version-check -r "$PSScriptRoot/requirements-release.txt"
    if ($LASTEXITCODE -ne 0) { throw 'Windows release dependency installation failed' }
    if (Test-Path -LiteralPath $minifyScript) {
        & $pythonExe @pythonArgs $minifyScript (Join-Path $bundle 'Web')
        if ($LASTEXITCODE -ne 0) { throw 'Web asset minification failed' }
    }
    foreach($doc in @('LICENSE','THIRD_PARTY_LICENSES.md')){
        $src=Join-Path $root $doc
        if(Test-Path -LiteralPath $src){ Copy-Item -LiteralPath $src -Destination $bundle -Force }
    }
    $zipPath=Join-Path (Resolve-Path $OutputDir).Path "TailRemote-$Version-windows-$Architecture.zip"
    if(Test-Path -LiteralPath $zipPath){ Remove-Item -LiteralPath $zipPath -Force }
    & $pythonExe @pythonArgs "$PSScriptRoot/package_payload.py" zip $bundle $zipPath
    if ($LASTEXITCODE -ne 0) { throw "Zopfli 15 ZIP packaging failed (Python zopfli module required)." }
    Write-Output $zipPath

    $setupSrc=Join-Path $out 'TailRemote.Setup.exe'
    if(Test-Path -LiteralPath $setupSrc){
        $setupPath=Join-Path (Resolve-Path $OutputDir).Path "TailRemote-$Version-windows-$Architecture-setup.exe"
        $setupStage=Join-Path $stage 'setup.exe'
        Copy-Item -LiteralPath $setupSrc -Destination $setupStage -Force
        if (-not ('TailRemoteResEmbed' -as [type])) {
            Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class TailRemoteResEmbed {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr BeginUpdateResourceW(string pFileName, bool bDeleteExistingResources);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool EndUpdateResourceW(IntPtr hUpdate, bool fDiscard);
}
"@
        }
        $lzmaPath=Join-Path $stage 'payload.trl2'
        & $pythonExe @pythonArgs "$PSScriptRoot/package_payload.py" payload $bundle $lzmaPath
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $lzmaPath)) {
            throw "TRL2 payload compression or round-trip verification failed"
        }
        $payloadBytes=[System.IO.File]::ReadAllBytes($lzmaPath)
        $hUpd=[TailRemoteResEmbed]::BeginUpdateResourceW($setupStage, $false)
        if ($hUpd -eq [IntPtr]::Zero) {
            throw "BeginUpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        $ok=[TailRemoteResEmbed]::UpdateResourceW($hUpd, [IntPtr]10, [IntPtr]201, 0, $payloadBytes, [uint32]$payloadBytes.Length)
        if (-not $ok) {
            [void][TailRemoteResEmbed]::EndUpdateResourceW($hUpd, $true)
            throw "UpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        if (-not [TailRemoteResEmbed]::EndUpdateResourceW($hUpd, $false)) {
            throw "EndUpdateResourceW failed for $setupStage (err=$([System.Runtime.InteropServices.Marshal]::GetLastWin32Error()))"
        }
        Invoke-CodeSign $setupStage
        Move-Item -LiteralPath $setupStage -Destination $setupPath -Force
        Write-Output $setupPath
    }

    $binBytes = (Get-Item -LiteralPath (Join-Path $bundle 'TailRemote.exe')).Length
    $webBytes = ((Get-ChildItem -LiteralPath (Join-Path $bundle 'Web') -File -Recurse | Measure-Object -Property Length -Sum).Sum)
    if ($null -eq $webBytes) { $webBytes = 0 }
    $installerBytes = if ($setupPath -and (Test-Path -LiteralPath $setupPath)) { (Get-Item -LiteralPath $setupPath).Length } else { 0 }
    $budgetLimit = 500000
    $budgetStatus = if ($installerBytes -lt $budgetLimit) {
        "PASS ($($budgetLimit - $installerBytes) B under 500 KB)"
    } else {
        "FAIL ($($installerBytes - $budgetLimit) B at/over 500 KB)"
    }
    Write-Host "Size ledger (Windows):"
    Write-Host ("  Binary:                {0} B ({1:F1} KB)" -f $binBytes, ($binBytes / 1000.0))
    Write-Host ("  Web assets:            {0} B ({1:F1} KB)" -f $webBytes, ($webBytes / 1000.0))
    Write-Host ("  Installer (setup.exe): {0} B ({1:F1} KB)" -f $installerBytes, ($installerBytes / 1000.0))
    Write-Host ("  Budget (< 500 KB):     {0}" -f $budgetStatus)
    if ($installerBytes -ge $budgetLimit) {
        Write-Host "::warning::Windows setup.exe is $installerBytes bytes (>= $budgetLimit B soft guideline)."
    }
} finally {
    Remove-Item -LiteralPath $stage -Recurse -Force -ErrorAction SilentlyContinue
}
