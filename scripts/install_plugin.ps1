[CmdletBinding()]
param(
    [string]$SourceRoot = "",
    [string]$ExePath = "",
    [switch]$DisableOverlay,
    [switch]$DisableHooks,
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$destRoot = Join-Path $env:USERPROFILE ".gemini\config\plugins\computer-use-for-windows-cpp"
$destBin  = Join-Path $destRoot "bin"
$destExe  = Join-Path $destBin "computer-use-for-windows-cpp.exe"

if ($Uninstall) {
    if (Get-Process -Name "computer-use-for-windows-cpp" -ErrorAction SilentlyContinue) {
        Write-Warning "computer-use-for-windows-cpp.exe is running. Close Antigravity first if removal fails."
    }
    if (Test-Path $destRoot) {
        Remove-Item $destRoot -Recurse -Force
        Write-Host "Removed plugin directory: $destRoot"
    } else {
        Write-Host "Plugin directory not found (already uninstalled): $destRoot"
    }
    return
}

if ([string]::IsNullOrWhiteSpace($SourceRoot)) {
    $scriptDir = if (-not [string]::IsNullOrWhiteSpace($PSScriptRoot)) {
        $PSScriptRoot
    } else {
        (Get-Location).Path
    }
    $parentDir = Split-Path -Parent $scriptDir
    if ((Test-Path (Join-Path $scriptDir "plugin.json")) -or
        (Test-Path (Join-Path $scriptDir "plugin_src\plugin.json"))) {
        $SourceRoot = $scriptDir
    } elseif (-not [string]::IsNullOrWhiteSpace($parentDir) -and (
        (Test-Path (Join-Path $parentDir "plugin_src\plugin.json")) -or
        (Test-Path (Join-Path $parentDir "plugin.json")))) {
        $SourceRoot = $parentDir
    } else {
        $SourceRoot = $scriptDir
    }
}

if ([string]::IsNullOrWhiteSpace($ExePath)) {
    $candidates = @(
        (Join-Path $SourceRoot "bin\computer-use-for-windows-cpp.exe"),
        (Join-Path $SourceRoot "build\Release\computer-use-for-windows-cpp.exe")
    )
    $ExePath = $candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if ([string]::IsNullOrWhiteSpace($ExePath) -or -not (Test-Path $ExePath)) {
    throw "Cannot find computer-use-for-windows-cpp.exe under $SourceRoot. Download a Release zip or build Release first."
}

$pluginSrc = if (Test-Path (Join-Path $SourceRoot "plugin_src\plugin.json")) {
    Join-Path $SourceRoot "plugin_src"
} elseif (Test-Path (Join-Path $SourceRoot "plugin.json")) {
    $SourceRoot
} else {
    throw "Cannot find plugin.json in $SourceRoot or $SourceRoot\plugin_src."
}

$workflow = "skills/computer-use-for-windows-cpp/references/ai_apps_workflow.md"
$workflowHash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $pluginSrc $workflow)).Hash
$sums = Join-Path $pluginSrc "SHA256SUMS.txt"
if ((Test-Path -LiteralPath $sums) -and
    ((Get-Content -LiteralPath $sums -Encoding UTF8) -notcontains "$workflowHash  $workflow")) {
    throw "Missing or mismatched SHA-256 entry for $workflow."
}

$hooksPath = Join-Path $pluginSrc "hooks.json"
$destHooks = Join-Path $destRoot "hooks.json"
Get-Content -Raw -Encoding UTF8 -LiteralPath $hooksPath | ConvertFrom-Json | Out-Null
$manifestPath = Join-Path $pluginSrc "plugin.json"
try {
    Get-Content -Raw -Encoding UTF8 $manifestPath | ConvertFrom-Json | Out-Null
} catch {
    throw "Invalid JSON in ${manifestPath}: $($_.Exception.Message)"
}

if (Get-Process -Name "computer-use-for-windows-cpp" -ErrorAction SilentlyContinue) {
    Write-Warning "computer-use-for-windows-cpp.exe is currently running. Close Antigravity first if Copy-Item fails."
}

New-Item -ItemType Directory -Force -Path $destBin | Out-Null
Copy-Item $manifestPath (Join-Path $destRoot "plugin.json") -Force
foreach ($sub in @("rules", "skills", "assets", "agents")) {
    $srcSub = Join-Path $pluginSrc $sub
    $targetSub = Join-Path $destRoot $sub
    if (Test-Path $targetSub) {
        Remove-Item $targetSub -Recurse -Force
    }
    if (Test-Path $srcSub) {
        Copy-Item $srcSub $targetSub -Recurse -Force
    }
}
if ((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $destRoot $workflow)).Hash -ne $workflowHash) {
    throw "Installed SHA-256 mismatch for $workflow."
}
Copy-Item $ExePath $destExe -Force

# Short server key "anti-cu" keeps namespaced tool names under the 64-char LLM limit.
$serverDef = [ordered]@{
    command = $destExe
}
if ($DisableOverlay) {
    $serverDef["env"] = [ordered]@{
        COMPUTER_USE_FOR_WINDOWS_CPP_OVERLAY = "0"
    }
}

$mcpObj = [ordered]@{
    mcpServers = [ordered]@{
        "anti-cu" = $serverDef
    }
}
$mcpJson = ($mcpObj | ConvertTo-Json -Depth 6) + "`r`n"
[System.IO.File]::WriteAllText((Join-Path $destRoot "mcp_config.json"), $mcpJson, $utf8NoBom)

if ($DisableHooks) {
    if (Test-Path -LiteralPath $destHooks) { Remove-Item -LiteralPath $destHooks -Force }
} else {
    Copy-Item -LiteralPath $hooksPath -Destination $destHooks -Force
}
Get-ChildItem $destRoot -Recurse -File -Filter *.json | ForEach-Object {
    Get-Content -Raw -Encoding UTF8 -LiteralPath $_.FullName | ConvertFrom-Json | Out-Null
}

Write-Host "Running installed binary --self-test..."
& $destExe --self-test | Out-Null
if ($LASTEXITCODE -ne 0) {
    throw "Installed binary --self-test failed with exit code $LASTEXITCODE."
}

Write-Host "`nInstalled native Antigravity plugin (v1.0.2 by zero_and_zero) to:"
Write-Host "  $destRoot"
Write-Host "`nNext: Restart Antigravity, open Plugins / Customizations, and confirm 'computer-use-for-windows-cpp' is enabled."