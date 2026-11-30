# Sample RPCS3's per-thread CPU every $Window seconds, with a screenshot per sample.
param([int]$Samples = 18, [int]$Window = 10, [string]$Out = "$PSScriptRoot\battle_log")
New-Item -ItemType Directory -Force $Out | Out-Null
for ($i = 1; $i -le $Samples; $i++) {
    $t = Get-Date -Format HH:mm:ss
    $res = & "$PSScriptRoot\thread_cpu.ps1" -Seconds $Window -Top 8 | Out-String
    $title = (Get-Process rpcs3 -ErrorAction SilentlyContinue | Select-Object -First 1).MainWindowTitle
    & "$PSScriptRoot\ps3key.ps1" -Shot ("{0}\s{1:d2}.png" -f $Out, $i) | Out-Null
    "=== sample $i at $t | $title`n$res" | Add-Content -Path "$Out\log.txt"
}
"done" | Add-Content -Path "$Out\log.txt"
