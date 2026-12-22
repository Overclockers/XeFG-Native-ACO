# Collect only presentation events for this game's PID. Never modify the game folder.
param([ValidateRange(10,300)][int]$Seconds = 70)
$ErrorActionPreference = 'Stop'
$tool = Join-Path $env:ProgramFiles 'AMD\CNext\CNext\PresentMon-x64.exe'
if (!(Test-Path -LiteralPath $tool)) { throw "PresentMon not found at $tool" }
$target = Get-Process -Name yysls -ErrorAction SilentlyContinue | Select-Object -First 1
if (!$target) { throw 'Start yysls first, then run this capture.' }
$root = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\..\..\..')).Path
$out = Join-Path $root ('obj\mlfg-p0\p13-cadence\' + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
New-Item -ItemType Directory -Path $out | Out-Null
$csv = Join-Path $out 'present.csv'
$game = 'E:\Games\yysls\yysls_medium\Engine\Binaries\Win64r'
$plugin = Join-Path $game 'OptiScaler\custom\dlssg-to-xefg\dlssg\dlssg_to_xefg_intel_is_better.log'
Write-Output "Capturing yysls PID $($target.Id) for $Seconds seconds. CSV at $csv"
& $tool --process_id $target.Id --session_name "YyslsCadence$PID" --date_time --no_track_input --output_file $csv --no_console_stats --timed $Seconds --terminate_after_timed --terminate_on_proc_exit
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $csv)) { throw 'No presentation data was recorded.' }
if (Test-Path -LiteralPath $plugin) {
    Select-String -LiteralPath $plugin -Pattern 'FSR Fields|Creating XeFG context' |
        ForEach-Object { $_.Line } | Set-Content -LiteralPath (Join-Path $out 'routes.log') -Encoding utf8
}
Write-Output "Done. Results saved in $out"
