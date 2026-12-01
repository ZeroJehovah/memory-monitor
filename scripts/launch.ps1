param([string]$Exe64, [string]$Data64, [string]$Distro64)
$ErrorActionPreference = 'Stop'
function Decode([string]$Value) { [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($Value)) }
function Quote([string]$Value) {
    # CommandLineToArgvW quoting, including trailing backslashes.
    '"' + [regex]::Replace([regex]::Replace($Value, '(\\*)"', '$1$1\"'), '(\\+)$', '$1$1') + '"'
}
$exe = Decode $Exe64
$data = Decode $Data64
$arguments = '--data-dir ' + (Quote $data) + ' --distro ' + (Quote (Decode $Distro64))
$process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
try { [void]$process.WaitForInputIdle(5000) } catch { }
$lease = Join-Path $data 'viewer.lease'
if ($process.HasExited) {
    if ($process.ExitCode -ne 3) { throw ('Viewer exited during startup, code ' + $process.ExitCode) }
    $existingToken = [IO.File]::ReadAllText($lease).Split(' ')[0]
    $existingId = 0
    if (-not [int]::TryParse($existingToken.Split('-')[0], [ref]$existingId)) { throw 'Invalid viewer lease.' }
    $process = Get-Process -Id $existingId
    if (-not [string]::Equals($process.Path, $exe, [StringComparison]::OrdinalIgnoreCase)) { throw 'Viewer lease belongs to another program.' }
}
$deadline = [DateTime]::UtcNow.AddSeconds(5)
$ready = $false
do {
    if ($process.HasExited) { throw ('Viewer exited during startup, code ' + $process.ExitCode) }
    try { $ready = [IO.File]::ReadAllText($lease).StartsWith([string]$process.Id + '-') } catch { }
    if (-not $ready) { Start-Sleep -Milliseconds 100 }
} while (-not $ready -and [DateTime]::UtcNow -lt $deadline)
if (-not $ready) { [void]$process.CloseMainWindow(); throw 'Viewer could not publish its lease.' }
Write-Output ('Memory Monitor started (PID ' + $process.Id + '). Close the window to stop collection.')
