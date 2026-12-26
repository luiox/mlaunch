# Run from PowerShell 7, after building the x64 Release target and running tests.
# Never publish a recursive copy of build/: local configs and debug data can live there.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = Split-Path $PSScriptRoot -Parent
$build = Get-Content -Raw -LiteralPath (Join-Path $root 'xmake.lua')
if ($build -notmatch '(?m)^set_version\("(\d+\.\d+\.\d+)"\)\s*$') { throw 'Expected a numeric xmake release version.' }
$version = $Matches[1]
$exe = Get-Item -LiteralPath (Join-Path $root 'build/windows/x64/release/mlaunch.exe')
$info = $exe.VersionInfo
# Explorer exposes both display strings and the fixed numeric VERSIONINFO fields.
$fileVersion = $info.FileMajorPart, $info.FileMinorPart, $info.FileBuildPart, $info.FilePrivatePart -join '.'
$productVersion = $info.ProductMajorPart, $info.ProductMinorPart, $info.ProductBuildPart, $info.ProductPrivatePart -join '.'
if ($info.FileDescription -cne 'mlaunch' -or $info.ProductName -cne 'mlaunch' -or $info.OriginalFilename -cne 'mlaunch.exe' -or
    $info.FileVersion -ne $version -or $info.ProductVersion -ne $version -or
    $fileVersion -ne "$version.0" -or $productVersion -ne "$version.0") {
    throw "Expected mlaunch $version. Rebuild before packaging. Found '$($info.FileDescription)', file $($info.FileVersion) ($fileVersion), product $($info.ProductVersion) ($productVersion)."
}
$bytes = [IO.File]::ReadAllBytes($exe.FullName)
$pe = [BitConverter]::ToInt32($bytes, 60)
if ([BitConverter]::ToUInt32($bytes, $pe) -ne 0x4550 -or [BitConverter]::ToUInt16($bytes, $pe + 4) -ne 0x8664) {
    throw 'Expected a Windows x64 binary.'
}
$log = Get-Content -LiteralPath (Join-Path $root 'CHANGELOG.md') -Raw -Encoding utf8
$pattern = '(?ms)^## \[' + [regex]::Escape($version) + '\][^\r\n]*\r?\n(?<body>.*?)(?=^## |\z)'
if ($log -notmatch $pattern -or -not $Matches.body.Trim()) { throw "Missing release notes for $version." }
$notes = $Matches.body.Trim()
$dist = Join-Path $root 'dist'
[IO.Directory]::CreateDirectory($dist) | Out-Null
$name = "mlaunch-v$version-windows-x64.zip"
$zip = Join-Path $dist $name
$files = @($exe.FullName) + @('README.md', 'LICENSE', 'THIRD-PARTY-NOTICES.txt', 'CHANGELOG.md' | ForEach-Object { Join-Path $root $_ })
foreach ($file in $files) { if ((Get-Item -LiteralPath $file).Length -eq 0) { throw "Empty input: $file" } }
Compress-Archive -LiteralPath $files -DestinationPath $zip -Force
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $name" | Set-Content -LiteralPath "$zip.sha256" -Encoding ascii
$notes | Set-Content -LiteralPath (Join-Path $dist 'release-notes.md') -Encoding utf8NoBOM
Write-Host "$name SHA256: $hash"
