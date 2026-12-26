# Build one x86 /MT release. A sibling DuiLib checkout takes precedence over the packaged fallback.
[CmdletBinding()]
param(
    [string]$DuiLibSource,
    [string]$ThunksPackage,
    [string]$XpSystemDir,
    [switch]$WithTests
)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $cache = (New-Item -ItemType Directory -Force -Path 'build/xp').FullName
    $sha256 = 'B6BD2E5CB854C4C822B1CEEC46A14F8E9AF7DC017D0D24E142EC2B6183D95685'
    if (!$ThunksPackage) {
        $ThunksPackage = Join-Path $cache 'yy-thunks.1.2.3.nupkg'
        if (!(Test-Path -LiteralPath $ThunksPackage)) {
            $url = 'https://api.nuget.org/v3-flatcontainer/yy-thunks/1.2.3/yy-thunks.1.2.3.nupkg'
            Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $ThunksPackage
        }
    }
    if ((Get-FileHash -LiteralPath $ThunksPackage -Algorithm SHA256).Hash -ne $sha256) {
        throw "YY-Thunks 1.2.3 SHA-256 mismatch: $ThunksPackage"
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $ThunksPackage).Path)
    try {
        $entry = $archive.GetEntry('build/native/objs/x86/YY_Thunks_for_WinXP.obj')
        if (!$entry) { throw 'Missing x86 XP thunk object' }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $cache $entry.Name), $true)
    } finally { $archive.Dispose() }

    if (!$DuiLibSource -and (Test-Path '../DuiLib_DuiEditor/DuiLib/UIlib.h')) {
        $DuiLibSource = '../DuiLib_DuiEditor'
    }
    if ($DuiLibSource) {
        $DuiLibSource = (Resolve-Path -LiteralPath $DuiLibSource).Path
        Write-Host "Using local DuiLib: $DuiLibSource"
    }
    else { Write-Verbose 'Using the DuiLib revision pinned in xmake.lua.' }
    $tests = if ($WithTests) { 'y' } else { 'n' }
    xmake f -y -p windows -a x86 -m release --runtimes=MT --winxp=y "--xp_tests=$tests" "--duilib_src=$DuiLibSource"
    if ($LASTEXITCODE) { throw 'XP configuration failed' }
    xmake build -y mlaunch
    if ($LASTEXITCODE) { throw 'XP build failed' }
    $exe = (Resolve-Path 'build/windows/x86/release/mlaunch.exe').Path
    $files = @($exe)
    if ($WithTests) {
        xmake build -y core_tests
        if ($LASTEXITCODE) { throw 'XP core test build failed' }
        $files += (Resolve-Path 'build/windows/x86/release/core_tests.exe').Path
    }
    if ($XpSystemDir) {
        python tools/check_xp_pe.py --system-dir $XpSystemDir @files
        if ($LASTEXITCODE) { throw 'XP import check failed or incomplete' }
    }
    Write-Output $files
} finally { Pop-Location }
