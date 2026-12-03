param([string]$Compiler = "clang++")
$ErrorActionPreference = "Stop"
$output = Join-Path $PSScriptRoot "CodexComposerMeter.exe"
& $Compiler -std=c++20 -O2 -static -municode -mwindows (Join-Path $PSScriptRoot "meter.cpp") -o $output -lole32 -loleaut32 -luuid -luiautomationcore -lgdi32 -luser32 -lshell32 -ladvapi32 -ld2d1 -ldwrite
if ($LASTEXITCODE) { throw "Native build failed ($LASTEXITCODE)" }
Get-Item $output | Select-Object FullName,Length

