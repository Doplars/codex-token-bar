param([switch]$Uninstall)
$ErrorActionPreference = "Stop"

$exe = Join-Path $PSScriptRoot "CodexComposerMeter.exe"
$startup = [Environment]::GetFolderPath("Startup")
$lnk = Join-Path $startup "CodexComposerMeterWatch.lnk"

if ($Uninstall) {
    if (Test-Path -LiteralPath $lnk) {
        Remove-Item -LiteralPath $lnk -Force
        Write-Output "Removed startup shortcut: $lnk"
    }
    if (Test-Path -LiteralPath $exe) {
        Start-Process -FilePath $exe -ArgumentList "--unwatch" -WindowStyle Hidden
        Write-Output "Stopped running watch sentinel."
    }
    exit 0
}

if (-not (Test-Path -LiteralPath $exe)) {
    throw "CodexComposerMeter.exe not found at $exe"
}

Start-Process -FilePath $exe -ArgumentList "--unwatch" -WindowStyle Hidden -Wait
Start-Sleep -Milliseconds 200

$ws = New-Object -ComObject WScript.Shell
$sc = $ws.CreateShortcut($lnk)
$sc.TargetPath = $exe
$sc.Arguments = "--watch"
$sc.WorkingDirectory = $PSScriptRoot
$sc.WindowStyle = 7
$sc.Description = "Codex Composer Meter Watch Sentinel"
$sc.Save()
[void][Runtime.InteropServices.Marshal]::ReleaseComObject($sc)
[void][Runtime.InteropServices.Marshal]::ReleaseComObject($ws)

for ($i = 0; $i -lt 5; $i++) {
    try {
        Start-Process -FilePath $exe -ArgumentList "--watch" -WindowStyle Hidden
        break
    } catch {
        if ($i -eq 4) { throw }
        Start-Sleep -Milliseconds 400
    }
}
Write-Output "Installed startup shortcut: $lnk"
Write-Output "Watch sentinel started (0% CPU idle, auto-attaches when Codex opens)."
