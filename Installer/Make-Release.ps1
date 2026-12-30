<#
  Make-Release.ps1 -Version 0.1.0

  Builds the NFS GT download from the current build output:
    dist\NFSGT_GVR-<version>\            the release folder (Install.bat works from here)
    dist\NFSGT_GVR-<version>.zip         the same as a zip ("/" in entry names)
    dist\NFSGT_GVR-<version>-Setup.exe   the one-file download (shared stub, Platform\Setup)
  Run src\build.cmd and the setup kit's src\build.cmd first.
#>
param([Parameter(Mandatory)][string]$Version)
$ErrorActionPreference = "Stop"
$dev = Split-Path -Parent $PSScriptRoot
# the shared setup kit: setup\ in the public repo, Platform\Setup in the development tree
$kit = @("$dev\setup", "$dev\..\..\Platform\Setup") | Where-Object { Test-Path -LiteralPath "$_\GvrSetup.ps1" } | Select-Object -First 1
if (!$kit) { throw "setup kit not found (setup\GvrSetup.ps1)" }
$controls = @("$dev\docs\CONTROLS.md", "$dev\Docs\CONTROLS.md") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
$name = "NFSGT_GVR-$Version"
$dist = Join-Path $dev "dist"
$out = Join-Path $dist $name
if (Test-Path -LiteralPath $out) { throw "$out exists - pick a new version" }

$files = [ordered]@{
    "Install-NFSGT.ps1"      = "$PSScriptRoot\Install-NFSGT.ps1"
    "GvrSetup.ps1"           = "$kit\GvrSetup.ps1"
    "Install.bat"            = "$PSScriptRoot\Install.bat"
    "nfsgt_settings.ini"     = "$PSScriptRoot\nfsgt_settings.ini"
    "Tools\unshield.exe"     = "$kit\Tools\unshield.exe"
    "Deploy\NfsgtLaunch.exe" = "$dev\src\build\NfsgtLaunch.exe"
    "Deploy\GVRInputRaw.dll" = "$dev\src\build\GVRInputRaw.dll"
}
foreach ($k in $files.Keys) {
    $src = $files[$k]
    if (!(Test-Path -LiteralPath $src)) { throw "missing $src" }
    $dst = Join-Path $out $k
    New-Item -ItemType Directory -Force (Split-Path -Parent $dst) | Out-Null
    Copy-Item -LiteralPath $src -Destination $dst
}
$readme = @(
    "NFS GT (GlobalVR arcade) $Version",
    "",
    "Installs the 2004 GlobalVR arcade game NFS GT as a normal Windows game, from your own two discs.",
    "Discs in a drive, copied disc folders and ISO files all work. ISO files with 2448-byte sectors work too.",
    "The disc images are on the Internet Archive: https://archive.org/details/nfsgt-game-disks",
    "",
    "Install, update or repair:",
    "1. Put the two ISO files next to Setup.exe, or insert disc 1.",
    "2. Double-click Setup.exe (or Install.bat in this folder).",
    "3. Choose where to install. The setup asks for a disc it cannot find.",
    "No administrator rights are needed. Nothing is installed into Windows.",
    "",
    "Remove: Windows Settings > Apps > NFS GT (GlobalVR arcade). Your scores and settings are copied to Documents first.",
    "",
    "Controls: CONTROLS.txt. Settings: nfsgt_settings.ini. Both are in the install folder.")
[IO.File]::WriteAllLines((Join-Path $out "README.txt"), $readme)
Copy-Item -LiteralPath $controls -Destination (Join-Path $out "CONTROLS.txt")

Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = Join-Path $dist "$name.zip"
$a = [IO.Compression.ZipFile]::Open($zip, 'Create')
try {
    foreach ($f in Get-ChildItem -LiteralPath $out -Recurse -File) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($a, $f.FullName, $f.FullName.Substring($out.Length + 1).Replace('\', '/'), 'Optimal')
    }
} finally { $a.Dispose() }

& "$kit\Make-GvrSetup.ps1" -Package $out -Out (Join-Path $dist "$name-Setup.exe") -Title "NFS GT setup" -TempName "NFSGT_GVR_Setup" -Script "Install-NFSGT.ps1"
# the zip too: both downloads pass Defender before they are published (the Setup.exe is checked above)
& "$kit\Test-Defender.ps1" -Path $zip
if ($LASTEXITCODE -eq 1) { throw "Defender flags $zip - do not publish it" }
Get-ChildItem -LiteralPath $dist -Filter "$name*" | Select-Object Name, Length | Format-Table -AutoSize
