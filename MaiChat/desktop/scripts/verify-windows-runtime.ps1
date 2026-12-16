# Validate the executable's PE imports before starting a Windows GUI process.
# A missing import fails before main() and can leave a system error dialog open.
param(
    [Parameter(Mandatory = $true)][string]$AppDir,
    [Parameter(Mandatory = $true)][string]$DumpbinPath,
    [switch]$RequireCodex
)

$ErrorActionPreference = 'Stop'
$exe = Join-Path $AppDir 'maichat.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "Missing executable: $exe" }
if (-not (Test-Path -LiteralPath $DumpbinPath)) { throw "Missing dumpbin: $DumpbinPath" }

# ORT is loaded dynamically and is absent from maichat.exe's PE import graph.
# Validate its own direct/delay imports before shipping a package that can load Portrait.
$binaries = @($exe)
# Current packaging requires both dynamically loaded Codex artifacts. Keep
# standalone validation usable for older packages, but never accept a partial
# pair and inspect their imports whenever either artifact is present.
$nativeNames = @('codex_maichat_agent.dll', 'maichat-codex-helper.exe')
$hasNative = $RequireCodex
foreach ($name in $nativeNames) {
    if (Test-Path -LiteralPath (Join-Path $AppDir $name) -PathType Leaf) { $hasNative = $true }
}
if ($hasNative) {
    foreach ($name in $nativeNames) {
        $native = Join-Path $AppDir $name
        if (-not (Test-Path -LiteralPath $native -PathType Leaf)) {
            throw "Missing Codex runtime dependency: $native"
        }
        $binaries += $native
    }
}
# Verify the complete official tree against the pin outside the package.
# The metadata inside the archive alone cannot detect missing components.
$connector = Join-Path $AppDir 'connector'
$checkConnector = $RequireCodex -or (Test-Path -LiteralPath $connector)
if ($checkConnector) {
    $release = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'windows-connector-release.json') -Raw | ConvertFrom-Json
    $manifest = Get-Content -LiteralPath (Join-Path $connector 'codex-package.json') -Raw | ConvertFrom-Json
    $expectedVersion = "codex-cli $($release.version)"
    if ($release.repository -cne 'openai/codex' -or $release.version -eq '0.0.0' -or
        $release.tag -cne "rust-v$($release.version)" -or $manifest.version -cne $release.version -or
        $manifest.target -cne 'x86_64-pc-windows-msvc' -or $manifest.entrypoint -cne 'bin/codex.exe') {
        throw "Expected the official $expectedVersion Windows connector in $connector"
    }
    $expectedFiles = @($release.files.PSObject.Properties)
    $actualFiles = @(Get-ChildItem -LiteralPath $connector -Recurse -File -Force)
    if ($expectedFiles.Count -eq 0 -or $actualFiles.Count -ne $expectedFiles.Count) {
        throw "Unexpected Codex package inventory in $connector"
    }
    foreach ($entry in $expectedFiles) {
        $file = Join-Path $connector $entry.Name
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $entry.Value) {
            throw "Connector hash mismatch: $file"
        }
        if ($file -match '\.(exe|dll)$') { $binaries += $file }
    }
}
foreach ($runtimeName in 'onnxruntime.dll', 'onnxruntime_providers_shared.dll') {
    $runtime = Join-Path $AppDir $runtimeName
    if (Test-Path -LiteralPath $runtime -PathType Leaf) { $binaries += $runtime }
}
$imports = New-Object System.Collections.Generic.List[string]
$missing = New-Object System.Collections.Generic.List[string]
foreach ($binary in $binaries) {
    $output = & $DumpbinPath /dependents $binary
    if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed for ${binary}: $LASTEXITCODE" }
    $inImports = $false
    $binaryImportCount = 0
    foreach ($line in $output) {
        if ($line -match 'Image has the following (delay load )?dependencies:') {
            $inImports = $true
            continue
        }
        if ($inImports -and $line -match '^\s*([A-Za-z0-9._-]+\.dll)\s*$') {
            $name = $Matches[1]
            $imports.Add($name)
            $binaryImportCount++
            # Voice DLLs are private to the voice host. A DLL in a sibling
            # directory cannot satisfy an import of a different executable.
            if ($name -match '^(api|ext)-ms-win-') { continue }
            if ((Test-Path -LiteralPath (Join-Path (Split-Path -Parent $binary) $name)) -or
                (Test-Path -LiteralPath (Join-Path $env:WINDIR "System32\$name"))) { continue }
            $missing.Add("$binary -> $name")
        }
    }
    if ($binaryImportCount -eq 0) { throw "No PE imports found in $binary" }
}

foreach ($plugin in 'platforms\qwindows.dll', 'imageformats\qsvg.dll', 'imageformats\qjpeg.dll') {
    if (-not (Test-Path -LiteralPath (Join-Path $AppDir $plugin))) {
        $missing.Add($plugin)
    }
}
foreach ($retired in 'Qt6Network.dll', 'Qt6WebSockets.dll', 'Qt6Sql.dll',
                    'Qt6Multimedia.dll', 'Qt6MultimediaWidgets.dll') {
    if (($imports -contains $retired) -or (Test-Path -LiteralPath (Join-Path $AppDir $retired))) {
        throw "Retired Qt dependency in ${AppDir}: $retired"
    }
}
foreach ($retiredPlugin in 'qwebp.dll', 'qtiff.dll', 'qicns.dll', 'qtga.dll', 'qwbmp.dll', 'qmng.dll', 'qjp2.dll') {
    if (Test-Path -LiteralPath (Join-Path $AppDir "imageformats\$retiredPlugin")) {
        throw "Retired Qt image decoder in ${AppDir}: $retiredPlugin"
    }
}
if ($missing.Count -gt 0) {
    throw "Missing MaiChat runtime dependencies in ${AppDir}: $($missing -join ', ')"
}
# Test the exact file being shipped, after checking its hash and PE imports.
if ($checkConnector) {
    $reported = & (Join-Path $connector 'bin\codex.exe') --version
    if ($LASTEXITCODE -ne 0 -or ([string]$reported).Trim() -cne $expectedVersion) {
        throw "Incorrect Codex CLI version in $connector. Expected $expectedVersion"
    }
}
Write-Host "MaiChat runtime verified: $($binaries.Count) binaries, $($imports.Count) PE imports and Qt plugins"
