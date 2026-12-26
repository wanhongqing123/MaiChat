# Refuse a stale build when the shared desktop and SDK version changes.
param(
    [Parameter(Mandatory = $true)][string]$ProjectRoot,
    [Parameter(Mandatory = $true)][string]$BuildPath
)

$ErrorActionPreference = 'Stop'
$cachePath = Join-Path $BuildPath 'CMakeCache.txt'
$sourcePath = Join-Path $ProjectRoot '../VERSION'
if (-not (Test-Path -LiteralPath $cachePath) -or -not (Test-Path -LiteralPath $sourcePath)) {
    throw 'MaiChat source and configured CMake cache are required before packaging'
}
$configured = Select-String -LiteralPath $cachePath -Pattern '^CMAKE_PROJECT_VERSION:STATIC=([0-9]+\.[0-9]+\.[0-9]+)$' |
    Select-Object -First 1
$sourceVersion = (Get-Content -LiteralPath $sourcePath -Raw -Encoding UTF8).Trim()
if (-not $configured -or $sourceVersion -notmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') {
    throw 'Invalid MaiChat VERSION or CMake cache'
}
$cacheVersion = $configured.Matches[0].Groups[1].Value
if ($cacheVersion -ne $sourceVersion) {
    throw "MaiChat CMake cache version $cacheVersion differs from source version $sourceVersion"
}
Write-Output $cacheVersion
