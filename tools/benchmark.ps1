# SPDX-License-Identifier: MIT
# Times White Room on this computer and writes results.txt next to this file.
# ie_benchmark.exe must be next to it too.
#
#   powershell -ExecutionPolicy Bypass -File benchmark.ps1 -App <folder with WhiteRoom.exe>
#
# The upscale models and their library (about 440 MB) come from the addresses in
# ai_models.json into a folder "models" here, which can be deleted afterwards.
# -Quick only tries that everything runs: a small picture and the smallest model.
param([Parameter(Mandatory = $true)][string]$App, [switch]$Quick)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # the progress bar makes downloads very slow
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$App = (Resolve-Path $App).Path
$here = $PSScriptRoot
$bench = Join-Path $here 'ie_benchmark.exe'
$out = Join-Path $here 'results.txt'
$part = Join-Path $here 'startup.txt'
$exe = Join-Path $App 'WhiteRoom.exe'
$models = Join-Path $here 'models'

function Note($line) {
    Write-Host $line
    Add-Content -Path $out -Value $line -Encoding UTF8
}

function Fetch($entry, $to) {
    if ((Test-Path $to) -and (Get-FileHash $to -Algorithm SHA256).Hash -eq $entry.sha256) { return }
    Invoke-WebRequest -Uri $entry.url -OutFile "$to.part" -UseBasicParsing
    if ((Get-FileHash "$to.part" -Algorithm SHA256).Hash -ne $entry.sha256) {
        Remove-Item "$to.part"
        throw "$($entry.url): not the expected file"
    }
    Move-Item -Force "$to.part" $to
}

Set-Content -Path $out -Value "started`t$(Get-Date -Format s)" -Encoding UTF8
Note "app`t$App`t$((Get-FileHash $exe -Algorithm SHA256).Hash)"
Note "processor`t$((Get-CimInstance Win32_Processor | Select-Object -First 1).Name.Trim())"
Note "memory`t$([math]::Round((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB)) GB"
Get-CimInstance Win32_VideoController | ForEach-Object { Note "graphics`t$($_.Name)`t$($_.DriverVersion)" }
Note "windows`t$([Environment]::OSVersion.Version)"

# Startup: the window opens and closes by itself. The first run is the slow one.
for ($i = 0; $i -le 10; $i++) {
    if (Test-Path $part) { Remove-Item $part }
    $p = Start-Process -FilePath $exe -ArgumentList '--startup-time', "`"$part`"" -PassThru
    if (-not $p.WaitForExit(60000)) { $p.Kill(); Note "startup`t$i`tFAILED: still open after a minute"; break }
    if (Test-Path $part) { Note "startup`t$i`t$((Get-Content $part) -join ' | ')" }
    else { Note "startup`t$i`tFAILED: no times written" }
}
if (Test-Path $part) { Remove-Item $part }

# Whole frames while painting, in a maximised window. Do not touch the mouse.
$p = Start-Process -FilePath $exe -ArgumentList '--paint-time', "`"$part`"" -PassThru
if (-not $p.WaitForExit(300000)) { $p.Kill(); Note "frames`tFAILED: still running after five minutes" }
elseif (Test-Path $part) { Get-Content $part | ForEach-Object { Note "frames`t$_" }; Remove-Item $part }
else { Note "frames`tFAILED: no times written" }

# What the open window takes, before any picture is loaded.
$p = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 6
$p.Refresh()
if (-not $p.HasExited) {
    Note "memory`topen window`t$([math]::Round($p.PrivateMemorySize64 / 1MB)) MB"
    if (-not $p.CloseMainWindow() -or -not $p.WaitForExit(5000)) { $p.Kill() }
}

foreach ($bits in 8, 16, 32) {
    $size = if ($Quick) { 1500, 1000 } else { 6000, 4000 }
    & $bench picture $bits $size | ForEach-Object { Note $_ }
}

New-Item -ItemType Directory -Force $models | Out-Null
$catalog = Join-Path $App 'ai_models.json'
$text = (Get-Content $catalog -Encoding UTF8 | Where-Object { $_ -notmatch '^\s*//' }) -join "`n"
$list = $text | ConvertFrom-Json
$runtime = $list.runtime | Where-Object { $_.system -eq 'windows-x64' }
$zip = Join-Path $models 'runtime.zip'
Fetch $runtime $zip
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
foreach ($f in $runtime.files.PSObject.Properties) {
    [IO.Compression.ZipFileExtensions]::ExtractToFile($archive.GetEntry($f.Name), (Join-Path $models $f.Value), $true)
}
$archive.Dispose()
# The editor looks for the graphs next to the catalogue, so use the one in its folder.
foreach ($m in $list.models | Where-Object { $_.task -eq 'upscale' -and (-not $Quick -or $_.id -eq 'realesr-general-x4v3') }) {
    try { Fetch $m (Join-Path $models $m.file) } catch { Note "upscale`t$($m.id)`tFAILED: $_"; continue }
    $took = @{}
    foreach ($run in @(@('auto', 256), @('cpu', 256), @('auto', 1024))) {
        # Without a graphics card that helps, the large picture could take half an hour.
        if ($run[1] -eq 1024 -and -not $Quick -and -not ($took['auto'] -lt $took['cpu'] * 0.7)) {
            Note "upscale`t$($m.id)`t1024 skipped: the graphics card is not clearly faster"
            continue
        }
        $line = & $bench upscale (Join-Path $App 'plugins') $models $catalog $run[0] $run[1] $m.id | Out-String
        Note $line.Trim()
        if ($line -match 'again (\d+) ms') { $took[$run[0]] = [int]$Matches[1] }
    }
}
Note "finished`t$(Get-Date -Format s)"
