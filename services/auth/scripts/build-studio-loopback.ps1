# Isolated native test gateway only. Run from a VS x64 Developer shell after build-sdk.py.
param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference='Stop'
$root=(Resolve-Path (Join-Path $PSScriptRoot '../../..')).Path
$hash=(Get-FileHash -Algorithm SHA256 (Join-Path $root 'MaiAgent/third_party/openssl/VERSION.dat')).Hash.Substring(0,12).ToLowerInvariant()
$ssl=Join-Path $root ".cache/maiim-sdk/build/win32-x64/session-openssl-$hash"
$source=Join-Path $PSScriptRoot '../maiim-quic-gateway.cpp'
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
Push-Location $OutputDirectory
try {
    & cl.exe /nologo /std:c++17 /permissive- /EHsc /MD /O2 /utf-8 /DMAIIM_LOCAL_FIXTURE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /DWIN32_LEAN_AND_MEAN `
        "/I$ssl/include" "/I$root/MaiAgent/third_party/openssl/include" $source /Fe:maiim-quic-gateway.exe `
        /link "$ssl/libssl.lib" "$ssl/libcrypto.lib" ws2_32.lib crypt32.lib advapi32.lib user32.lib bcrypt.lib
    if ($LASTEXITCODE -ne 0) {throw 'Building the loopback QUIC fixture failed'}
    (Resolve-Path 'maiim-quic-gateway.exe').Path
} finally { Pop-Location }
