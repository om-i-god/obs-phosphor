# Install Phosphor for OBS on Windows (run in an administrator PowerShell from the unzipped release
# folder, or after a build). Copies phosphor\ into C:\ProgramData\obs-studio\plugins\. Restart OBS afterwards.
param([string]$From = "")
$ErrorActionPreference = "Stop"
if (-not $From) {
  $here = Split-Path -Parent $MyInvocation.MyCommand.Path
  foreach ($c in @("$here\phosphor", "$here\..\build\stage\phosphor")) {
    if (Test-Path "$c\bin\64bit\phosphor.dll") { $From = $c; break }
  }
}
if (-not $From -or -not (Test-Path "$From\bin\64bit\phosphor.dll")) { throw "could not find phosphor\bin\64bit\phosphor.dll" }
$dest = "$env:ProgramData\obs-studio\plugins\phosphor"
if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
Copy-Item -Recurse $From $dest
Write-Host "installed -> $dest  (restart OBS, then right-click any source > Filters > + > Phosphor)"
