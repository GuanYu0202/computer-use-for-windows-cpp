[CmdletBinding()]
param(
    [string]$Version = "1.0.2"
)

$ErrorActionPreference = "Stop"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$scriptDir = if (-not [string]::IsNullOrWhiteSpace($PSScriptRoot)) {
    $PSScriptRoot
} else {
    (Get-Location).Path
}
$parentDir = Split-Path -Parent $scriptDir
$root = if (Test-Path (Join-Path $scriptDir "CMakeLists.txt")) {
    $scriptDir
} elseif (-not [string]::IsNullOrWhiteSpace($parentDir) -and (Test-Path (Join-Path $parentDir "CMakeLists.txt"))) {
    $parentDir
} else {
    throw "Cannot locate project root (CMakeLists.txt) from $scriptDir."
}

Push-Location $root
try {
    $manifestPath = Join-Path $root "plugin_src\plugin.json"
    try {
        $manifest = Get-Content -Raw -Encoding UTF8 $manifestPath | ConvertFrom-Json
    } catch {
        throw "Invalid JSON in ${manifestPath}: $($_.Exception.Message)"
    }

    if ($manifest.version -ne $Version) {
        throw "Manifest version $($manifest.version) does not match requested version $Version."
    }
    Get-Content -Raw -Encoding UTF8 (Join-Path $root "plugin_src\hooks.json") | ConvertFrom-Json | Out-Null
    if ($env:CMAKE_GENERATOR -eq "Ninja Multi-Config") {
        cmake -S . -B build
    } else {
        cmake -S . -B build -A x64
    }
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
    cmake --build build --config Release
    if ($LASTEXITCODE -ne 0) { throw "Release build failed." }

    $exe = Join-Path $root "build\Release\computer-use-for-windows-cpp.exe"
    & $exe --self-test | Out-Null
    if ($LASTEXITCODE -ne 0) {
        throw "--self-test failed!"
    }
    Write-Host "Self-test OK."

    $distRoot = Join-Path $root "dist"
    $stageDir = Join-Path $distRoot "computer-use-for-windows-cpp-$Version-win64"
    if (Test-Path $stageDir) { Remove-Item $stageDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "bin") | Out-Null

    Copy-Item $exe (Join-Path $stageDir "bin\computer-use-for-windows-cpp.exe") -Force
    Copy-Item $manifestPath (Join-Path $stageDir "plugin.json") -Force
    foreach ($sub in @("rules", "skills", "assets", "agents")) {
        $srcSub = Join-Path $root "plugin_src\$sub"
        if (Test-Path $srcSub) {
            Copy-Item $srcSub (Join-Path $stageDir $sub) -Recurse -Force
        }
    }
    Copy-Item (Join-Path $root "scripts\install_plugin.ps1") (Join-Path $stageDir "install_plugin.ps1") -Force
    foreach ($doc in @("README.md", "LICENSE")) {
        $docPath = Join-Path $root $doc
        if (Test-Path $docPath) {
            Copy-Item $docPath (Join-Path $stageDir $doc) -Force
        }
    }

    Copy-Item (Join-Path $root "plugin_src\hooks.json") $stageDir -Force
    Get-ChildItem $stageDir -Recurse -File -Filter *.json | ForEach-Object {
        Get-Content -Raw -Encoding UTF8 -LiteralPath $_.FullName | ConvertFrom-Json | Out-Null
    }

    $hashLines = Get-ChildItem $stageDir -Recurse -File | Sort-Object FullName | ForEach-Object {
        $h = (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLowerInvariant()
        $rel = $_.FullName.Substring($stageDir.Length + 1).Replace('\', '/')
        "$h  $rel"
    }
    $shaFile = Join-Path $stageDir "SHA256SUMS.txt"
    [System.IO.File]::WriteAllText($shaFile, ($hashLines -join "`r`n") + "`r`n", $utf8NoBom)

    $zipPath = Join-Path $distRoot "computer-use-for-windows-cpp-$Version-win64.zip"
    if (Test-Path $zipPath) { Remove-Item $zipPath -Force }
    Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath

    $zipHash = (Get-FileHash -Algorithm SHA256 $zipPath).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText(
        (Join-Path $distRoot "SHA256SUMS-release.txt"),
        "$zipHash  $(Split-Path $zipPath -Leaf)`r`n",
        $utf8NoBom
    )

    $wsbXml = @"
<Configuration>
  <VGpu>Default</VGpu>
  <Networking>Disable</Networking>
  <MappedFolders>
    <MappedFolder>
      <HostFolder>$stageDir</HostFolder>
      <SandboxFolder>C:\Users\WDAGUtilityAccount\Desktop\cua-release</SandboxFolder>
      <ReadOnly>true</ReadOnly>
    </MappedFolder>
  </MappedFolders>
  <LogonCommand>
    <Command>powershell.exe -NoExit -Command "[Console]::OutputEncoding=[Text.UTF8Encoding]::new(`$false); C:\Users\WDAGUtilityAccount\Desktop\cua-release\bin\computer-use-for-windows-cpp.exe --self-test"</Command>
  </LogonCommand>
</Configuration>
"@
    $wsbPath = Join-Path $distRoot "verify_sandbox.wsb"
    [System.IO.File]::WriteAllText($wsbPath, $wsbXml + "`r`n", $utf8NoBom)

    Write-Host "`nRelease v$Version artifacts ready:"
    Write-Host "  Stage   : $stageDir"
    Write-Host "  Zip     : $zipPath"
    Write-Host "  ZipSHA  : $zipHash"
    Write-Host "  Sandbox : $wsbPath"
} finally {
    Pop-Location
}