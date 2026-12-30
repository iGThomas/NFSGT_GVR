<#
  Install-NFSGT.ps1

  Installs the arcade game NFS GT (GlobalVR, 2004, the Hot Pursuit 2 engine) into one folder, as a
  normal Windows game. Players start Setup.exe or Install.bat. The switches are for support and testing.

  <install>\Games\HP2\NFSHP2\   the race
  <install>\GvrRoot\NFS\        the menus (UniverShell2)
  <install>\NfsgtLaunch.exe     starts the game
  <install>\nfsgt_settings.ini  display, controls, log
  <install>\nfsgt_registry.ini  the game's registry values (nothing goes into the Windows registry)

  Nothing is installed into Windows: no .NET, no codec, no driver, no administrator rights.
  The original setup turns a PC into an arcade cabinet. It is never run here.
#>
[CmdletBinding()]
param(
    [string]$InstallRoot = "",
    [string[]]$DiscPath = @(),   # drives, folders or ISO files, when the discs are not found by themselves
    [switch]$NoShortcut,
    [switch]$Uninstall,
    [switch]$NoGui,              # no windows, questions are typed
    [switch]$DryRun,             # show what would happen, change nothing
    [switch]$ForceOverwrite,     # install again from the discs over an existing install (player data is kept)
    [switch]$Yes                 # uninstall without asking
)
$GameScript = $PSCommandPath

$Game = @{
    Product     = "NFSGT_GVR"
    Edition     = "1.1"
    Version     = "2026-12-30-nfsgt-0.8"   # 0.8 (release 0.1.1): [Controller] start=share (car reset), Rumble=0 + RumbleCrash, RumbleRoad, RumbleFade in the template. 0.7: [Multiplayer] Asked (first-start online question), [Display] HidePointer, [Graphics] Mirror, LineupNames in the template. 0.6: [Multiplayer] Mode=online, PlayerName, Room, Relay in the template. 0.5: [Multiplayer] Mode=off|lan in the template. 0.4: [Sound] Background and [Display] DpiAware in the template. 0.3: pad, menu and wheel settings in the template. 0.2: high scores kept, README and controls in the install. 0.1: first installer (setup kit 1)
    Name        = "NFS GT"
    Title       = "NFS GT (GlobalVR arcade)"
    FolderLeaf  = "NFSGT_GVR"
    Url         = ""
    Publisher   = "iGThomas"
    Launcher    = "NfsgtLaunch.exe"
    Icon        = "Games\HP2\NFSHP2\NFSHP2.exe"
    Settings    = "nfsgt_settings.ini"
    Processes   = @("NfsgtLaunch", "UniverShell2", "NFSHP2", "nameset")
    # the menus keep high scores and the operator's settings in GVRD files (checked 2026-12-28 against the disc)
    PlayerData  = @("nfsgt_settings.ini", "nfsgt_registry.ini", "nfsgt_calibration.ini", "UserData", "Games\HP2\NFSHP2\records",
                    "GvrRoot\NFS\GVR\OperatorPersistantData.gvr") +
                  @(foreach ($t in "Alpine", "Calypso", "Coastal", "Fallwinds", "Palmcity") { "GvrRoot\NFS\GVR\${t}_HighScoreData.gvr"; "GvrRoot\NFS\GVR\${t}LINKED_HighScoreData.gvr" })
    Controls    = "CONTROLS.txt"
    NeedsAdmin  = $false
    SpaceGB     = 3
    DiscText    = "the two NFS GT discs"
    BackupName  = "NFSGT_GVR Backup"
    # disc 1 1.1.0 REV C (also as 2448-byte-sector ISO dumps) and disc 2
    DiscParts   = @(
        @{ File = "data1.hdr"; Disc = 1; Size = 258521; Sha = "645236AEF88D5E446E2D02D66E3E7928E01AA1085846EBDE10128C9C66B43E1F" },
        @{ File = "data1.cab"; Disc = 1; Size = 466752 },
        @{ File = "data2.cab"; Disc = 1; Size = 680724480 },
        @{ File = "_Codec\indeoxp.exe"; Disc = 1; Size = 2202870; Sha = "9398B0003FAD92003DB9E9BAF4C016594F704FF8728E8ACBEE0422BFBE6049C6" },
        @{ File = "_Registry\update\Electronic Arts.reg"; Disc = 1; Size = 698 },
        @{ File = "data3.cab"; Disc = 2; Size = 120170888 })
    ReleaseFiles = @("Install.bat", "README.txt", "CONTROLS.txt", "Deploy\NfsgtLaunch.exe", "Deploy\GVRInputRaw.dll")
}

$DiscFileCount = 2624                # files in the InstallShield set of discs 1 + 2
$Race = "Games\HP2\NFSHP2"
$Menus = "GvrRoot\NFS"
# The cabinet's Windows\System32 DLLs. Both programs get their own copy; the cabinet's input DLL
# becomes GVRInputRaw_oem.dll behind our GVRInputRaw.dll. Not copied: shutdown.exe, ImmGDRef.chm.
$System32Dlls = @("GVRInputRaw.dll", "GVR_Resources.dll", "GVRcoins.dll", "GvrId.dll", "GvrLobbyDll.dll", "GvrLogDll.dll", "GvrScript.dll",
                  "GvrTransaction.dll", "MSVCRTD.DLL", "UsbTrackerDll.dll", "msvbvm60.dll", "perl58.dll")
$CodecSha = "B3329E2F8F0D6035A054DD22958D1E9DF8736420B4F9ACBB9CEB38C7E89E106F"   # ir50_32.dll, Ligos Indeo XP 5.2.15.58
$KeySection = "Electronic Arts\EA Games\Need For Speed Hot Pursuit 2\ergc"

# ---------------------------------------------------------------- new install: discs -> files
function Install-GamePayload($root, $work) {
    $cabs = Join-Path $work "discs"; $files = Join-Path $work "files"
    New-Dir $cabs
    Get-Discs $cabs
    Expand-InstallShield $cabs $files $DiscFileCount "the game (1.5 GB, a minute or two)"

    Log "--- placing the files ---"
    Move-Tree (Join-Path $files "GvrGame\NFSHP2") (Join-Path $root $Race)
    $ea = @(Get-ChildItem -LiteralPath (Join-Path $files "EA_Games") -Directory)       # the race's default ini files
    if ($ea.Count -ne 1) { throw "The discs' EA_Games folder is not as expected." }
    foreach ($f in Get-ChildItem -LiteralPath $ea[0].FullName -File) { Move-Item -LiteralPath $f.FullName -Destination (Join-Path $root $Race) -Force }
    Move-Tree (Join-Path $files "GvrRoot") (Join-Path $root "GvrRoot")
    foreach ($dir in $Race, $Menus) {
        foreach ($f in $System32Dlls) {
            $to = if ($f -ieq "GVRInputRaw.dll") { "GVRInputRaw_oem.dll" } else { $f }
            Copy-Item -LiteralPath (Join-Path $files "System32\$f") -Destination (Join-Path $root "$dir\$to") -Force
        }
    }
    Log "  race, menus and the cabinet's DLLs are in place (the cabinet's system tools are left out)"

    Install-Codec $root (Join-Path $cabs "_Codec\indeoxp.exe") (Join-Path $work "codec")
    Install-CdKey $root (Join-Path $cabs "_Registry\update\Electronic Arts.reg")
    Remove-Item -LiteralPath $cabs, $files -Recurse -Force -ErrorAction SilentlyContinue
}

# The menus' videos are Indeo 5. The codec comes from the disc's own codec setup (an InstallShield
# package inside a Microsoft cabinet inside indeoxp.exe) and is used by the menus only - Windows
# gets nothing. Unpacked with Windows' expand.exe and unshield, without running the setup.
function Install-Codec($root, $exe, $work) {
    Log "--- video codec (Indeo 5, from disc 1) ---"
    $dst = Join-Path $root "$Menus\ir50_32.dll"
    New-Dir $work
    $b = [IO.File]::ReadAllBytes($exe)
    $at = -1
    for ($i = 0x1000; $i -lt $b.Length - 16; $i++) {
        if ($b[$i] -eq 0x4D -and $b[$i + 1] -eq 0x53 -and $b[$i + 2] -eq 0x43 -and $b[$i + 3] -eq 0x46 -and $b[$i + 4] -eq 0 -and $b[$i + 5] -eq 0 -and
            [BitConverter]::ToInt32($b, $i + 8) -eq $b.Length - $i) { $at = $i; break }
    }
    if ($at -lt 0) { throw "The codec package on disc 1 (_Codec\indeoxp.exe) is not as expected." }
    $cab = Join-Path $work "codec.cab"
    $fs = [IO.File]::Create($cab); try { $fs.Write($b, $at, $b.Length - $at) } finally { $fs.Close() }
    $is = Join-Path $work "is"; New-Dir $is
    $null = & (Join-Path $env:windir "System32\expand.exe") $cab "-F:*" $is
    if (!(Test-Path -LiteralPath (Join-Path $is "data1.cab"))) { throw "The codec package on disc 1 could not be unpacked (expand.exe)." }
    Expand-InstallShield $is (Join-Path $work "out") 0 "the codec package"
    $dll = Join-Path $work "out\Indeo_5_codec\ir50_32.dll"
    if (!(Test-Path -LiteralPath $dll) -or (Get-FileSha256 $dll) -ne $CodecSha) { throw "The Indeo codec from disc 1 is missing or not the expected version." }
    Copy-Item -LiteralPath $dll -Destination $dst -Force
    Log "  ir50_32.dll -> $Menus (for the menus' videos only)"
}

# The race's CD key (multiplayer sends a checksum of it) comes from disc 1's registry file into the
# game's own registry ini. It is never shipped with the installer.
function Install-CdKey($root, $reg) {
    $key = $null
    foreach ($l in [IO.File]::ReadAllLines($reg, [Text.Encoding]::Unicode)) { if ($l -match '^@="([A-Z0-9]{8,32})"') { $key = $Matches[1] } }
    if (!$key) { throw "The game's key was not found on disc 1 (_Registry\update\Electronic Arts.reg)." }
    Set-RegistryIniValue (Join-Path $root "nfsgt_registry.ini") $KeySection "@" "`"$key`""
    Log "  the game's key from disc 1 -> nfsgt_registry.ini"
}
function Set-RegistryIniValue($ini, $section, $name, $value) {
    $lines = New-Object System.Collections.ArrayList
    if (Test-Path -LiteralPath $ini) { $lines.AddRange([IO.File]::ReadAllLines($ini)) }
    $s = -1; for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i].Trim() -ieq "[$section]") { $s = $i; break } }
    if ($s -lt 0) { if ($lines.Count -and $lines[$lines.Count - 1].Trim()) { [void]$lines.Add("") }; [void]$lines.Add("[$section]"); [void]$lines.Add("$name=$value") }
    else {
        $j = $s + 1; $done = $false
        while ($j -lt $lines.Count -and !$lines[$j].Trim().StartsWith("[")) {
            if ($lines[$j] -match ('^\s*' + [regex]::Escape($name) + '\s*=')) { $lines[$j] = "$name=$value"; $done = $true; break }
            $j++
        }
        if (!$done) { $lines.Insert($s + 1, "$name=$value") }
    }
    [IO.File]::WriteAllLines($ini, [string[]]$lines.ToArray())
}

# ---------------------------------------------------------------- every run (also updates)
function Install-GameFiles($root) {
    Log "--- launcher and input shim ---"
    if ($DryRun) { Log "  would copy NfsgtLaunch.exe and GVRInputRaw.dll, and fix the operator menu's clean-up scripts"; return }
    $dep = Join-Path $SourceRoot "Deploy"
    New-Dir (Join-Path $root "LOG")
    Copy-Item -LiteralPath (Join-Path $dep "NfsgtLaunch.exe") -Destination $root -Force
    foreach ($f in "README.txt", "CONTROLS.txt") { $p = Join-Path $SourceRoot $f; if (Test-Path -LiteralPath $p) { Copy-Item -LiteralPath $p -Destination $root -Force } }
    foreach ($dir in $Race, $Menus) { Copy-Item -LiteralPath (Join-Path $dep "GVRInputRaw.dll") -Destination (Join-Path $root $dir) -Force }
    # The operator menu's "clear the records" scripts delete in C:\Gvr\Games\HP2\NFSHP2: make them use their own folder.
    $n = 0
    foreach ($bat in Get-ChildItem -LiteralPath (Join-Path $root $Race) -Filter "clean*.bat" -File) {
        $t = [IO.File]::ReadAllText($bat.FullName)
        $new = [regex]::Replace($t, '(?i)C:\\Gvr\\Games\\HP2\\NFSHP2\\', '%~dp0')
        if ($new -ne $t) { [IO.File]::WriteAllText($bat.FullName, $new); $n++ }
    }
    if ($n) { Log "  $n clean-up scripts now work in the install folder" }
    $reg = Join-Path $root "nfsgt_registry.ini"
    if (!(Test-Path -LiteralPath $reg) -or !(Select-String -LiteralPath $reg -SimpleMatch "[$KeySection]" -Quiet)) {
        Warn "  the game's key is missing from nfsgt_registry.ini - multiplayer will not work. Run $StartedFile with -ForceOverwrite and the discs."
    }
    Log "  NfsgtLaunch.exe and the input shim are in place"
}

function Get-GameRequiredFiles($root) {
    @("$Menus\UniverShell2.exe", "$Menus\GVRInputRaw.dll", "$Menus\GVRInputRaw_oem.dll", "$Menus\GVR_Resources.dll", "$Menus\MSVCRTD.DLL",
      "$Menus\ir50_32.dll", "$Menus\GVR\scriptData.gvr", "$Menus\GVR\CommandlineArgs_data.gvr", "$Menus\Video",
      "$Race\NFSHP2.exe", "$Race\nameset.exe", "$Race\GVRInputRaw.dll", "$Race\GVRInputRaw_oem.dll", "$Race\MSVCRTD.DLL",
      "$Race\tracks", "$Race\Cars", "$Race\FrontEnd", "$Race\Text\text.ENG", "$Race\rendercaps.ini", "nfsgt_registry.ini", "LOG")
}

. (Join-Path $PSScriptRoot "GvrSetup.ps1")
Invoke-GvrSetup
