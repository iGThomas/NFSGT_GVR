<#
  Test-Defender.ps1 - scans release files with Windows Defender before they are published.

    Test-Defender.ps1 -Path <file> [<file> ...]

  Exit 0 = every file clean. Exit 1 = Defender flags a file (its threat name is printed), so the
  release stops before the file reaches players. Exit 2 = no scan possible (Defender off or
  missing): a warning, the release goes on.
  Why: Defender's machine-learning check flagged the NFS GT 0.1.1 Setup.exe as
  Trojan:Win32/Wacatac.H!ml after it was published (player report, 2026-12-30). The check uses the
  cloud when it is on, as on a player's PC. Files are only scanned: nothing is removed.
#>
param([Parameter(Mandatory)][string[]]$Path)
$mp = Join-Path $env:ProgramFiles "Windows Defender\MpCmdRun.exe"
if (!(Test-Path -LiteralPath $mp)) { Write-Warning "Defender check skipped: $mp not found"; exit 2 }
try { $st = Get-MpComputerStatus -ErrorAction Stop } catch { $st = $null }
if ($st -and !$st.AntivirusEnabled) { Write-Warning "Defender check skipped: Defender antivirus is off on this PC"; exit 2 }
$sig = if ($st) { " (definitions $($st.AntivirusSignatureVersion))" } else { "" }
$bad = 0
foreach ($p in $Path) {
    $f = (Resolve-Path -LiteralPath $p -ErrorAction SilentlyContinue)
    if (!$f) { Write-Host "  Defender: $p is gone - Defender may have removed it already" -ForegroundColor Red; $bad++; continue }
    $out = & $mp -Scan -ScanType 3 -File $f.Path -DisableRemediation 2>&1
    if ($LASTEXITCODE -eq 0) { Write-Host "  Defender: clean  $(Split-Path $f.Path -Leaf)$sig" }
    else {
        $name = ($out | Select-String "Threat\s+:" | Select-Object -First 1).Line -replace '.*:\s*', ''
        Write-Host "  Defender: FLAGGED  $(Split-Path $f.Path -Leaf): $name" -ForegroundColor Red
        $bad++
    }
}
if ($bad) {
    Write-Host "Do not publish: Defender flags $bad file(s). A changed packing or a false-positive report to Microsoft is needed first." -ForegroundColor Red
    exit 1
}
exit 0
