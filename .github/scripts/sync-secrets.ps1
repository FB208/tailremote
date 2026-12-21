<# 
.SYNOPSIS
    Sync .env.secrets to GitHub Secrets and ensure AtomGit repository variables

.DESCRIPTION
    Read .env.secrets file and sync key-value pairs to GitHub Secrets using gh CLI,
    while setting ATOMGIT_OWNER and ATOMGIT_REPO repository variables.

.EXAMPLE
    .\.github\scripts\sync-secrets.ps1
#>

$ErrorActionPreference = "Stop"

# 强制控制台与外部进程管道使用无 BOM 的 UTF-8，避免向 gh 管道写入 EF BB BF
$Utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[Console]::InputEncoding = $Utf8NoBom
[Console]::OutputEncoding = $Utf8NoBom
$OutputEncoding = $Utf8NoBom

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectRoot = Split-Path -Parent (Split-Path -Parent $ScriptDir)
$EnvFile = Join-Path $ProjectRoot ".env.secrets"

if (-not (Test-Path $EnvFile)) {
    Write-Host "[ERROR] .env.secrets not found" -ForegroundColor Red
    Write-Host "        Please copy .env.secrets.example to .env.secrets and fill in ATOMGIT_ACCESS_TOKEN" -ForegroundColor Yellow
    exit 1
}

if (-not (Get-Command gh -ErrorAction SilentlyContinue)) {
    Write-Host "[ERROR] GitHub CLI (gh) not installed" -ForegroundColor Red
    Write-Host "        Run: winget install GitHub.cli" -ForegroundColor Yellow
    exit 1
}

$null = gh auth status 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "[ERROR] GitHub CLI not logged in" -ForegroundColor Red
    Write-Host "        Run: gh auth login" -ForegroundColor Yellow
    exit 1
}

Write-Host "[INFO] Ensuring AtomGit repository variables..." -ForegroundColor Cyan
gh variable set ATOMGIT_OWNER --body "FB208" --repo FB208/tailremote
gh variable set ATOMGIT_REPO --body "tailremote" --repo FB208/tailremote

Write-Host "[INFO] Reading config: $EnvFile" -ForegroundColor Cyan
Write-Host ""

$secrets = @{}
Get-Content $EnvFile -Encoding UTF8 | ForEach-Object {
    $line = $_.Trim()
    if ($line -and -not $line.StartsWith("#")) {
        $eqIndex = $line.IndexOf("=")
        if ($eqIndex -gt 0) {
            $key = $line.Substring(0, $eqIndex).Trim()
            $value = $line.Substring($eqIndex + 1).Trim()
            if ($value.Length -ge 2 -and (($value[0] -eq '"' -and $value[$value.Length - 1] -eq '"') -or ($value[0] -eq "'" -and $value[$value.Length - 1] -eq "'"))) {
                $value = $value.Substring(1, $value.Length - 2)
            }
            if ($value) {
                $secrets[$key] = $value
            }
        }
    }
}

if ($secrets.Count -eq 0) {
    Write-Host "[WARN] No valid secret found in file" -ForegroundColor Yellow
    exit 0
}

Write-Host "[INFO] Syncing $($secrets.Count) secrets to GitHub (FB208/tailremote)..." -ForegroundColor Cyan
Write-Host ""

$successCount = 0
$failCount = 0

foreach ($key in $secrets.Keys) {
    $value = $secrets[$key]
    Write-Host "   Setting $key ... " -NoNewline
    $value | gh secret set $key --repo FB208/tailremote 2>&1 | Out-Null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "[OK]" -ForegroundColor Green
        $successCount++
    } else {
        Write-Host "[FAIL]" -ForegroundColor Red
        $failCount++
    }
}

Write-Host ""
Write-Host "========================================" -ForegroundColor Gray
if ($failCount -eq 0) {
    Write-Host "[DONE] Successfully synced $successCount secrets" -ForegroundColor Green
} else {
    Write-Host "[DONE] Success: $successCount, Failed: $failCount" -ForegroundColor Yellow
}

Write-Host ""
Write-Host "[INFO] Current repository secrets & variables:" -ForegroundColor Cyan
gh secret list --repo FB208/tailremote
gh variable list --repo FB208/tailremote
