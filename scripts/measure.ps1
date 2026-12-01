param([Parameter(Mandatory=$true)][int]$ProcessId, [int]$Seconds=1800, [string]$OutputPath)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
if ($Seconds -lt 10) { throw 'Measure at least 10 seconds.' }
$process=Get-Process -Id $ProcessId
$processorCount=[Environment]::ProcessorCount
$startCpu=$process.TotalProcessorTime.TotalSeconds
$timer=[Diagnostics.Stopwatch]::StartNew()
$samples=New-Object 'System.Collections.Generic.List[object]'
do {
 $process.Refresh()
 if ($process.HasExited) { throw 'The measured process exited.' }
 $samples.Add([PSCustomObject]@{Elapsed=$timer.Elapsed.TotalSeconds;PrivateBytes=$process.PrivateMemorySize64;WorkingSetBytes=$process.WorkingSet64;Handles=$process.HandleCount;Threads=$process.Threads.Count})
 Start-Sleep -Seconds 1
} while ($timer.Elapsed.TotalSeconds -lt $Seconds)
$process.Refresh()
$elapsed=$timer.Elapsed.TotalSeconds
$cpu=$process.TotalProcessorTime.TotalSeconds-$startCpu
$private=$samples|Measure-Object PrivateBytes -Average -Minimum -Maximum
$working=$samples|Measure-Object WorkingSetBytes -Average -Minimum -Maximum
$handles=$samples|Measure-Object Handles -Minimum -Maximum
$report=[PSCustomObject]@{
 ProcessId=$ProcessId;ElapsedSeconds=$elapsed;Samples=$samples.Count;LogicalProcessors=$processorCount
 CpuSeconds=$cpu;CpuPercentMachine=100*$cpu/$elapsed/$processorCount
 PrivateBytesAverage=$private.Average;PrivateBytesPeak=$private.Maximum
 WorkingSetBytesAverage=$working.Average;WorkingSetBytesPeak=$working.Maximum
 HandlesMinimum=$handles.Minimum;HandlesMaximum=$handles.Maximum
 Scope='Windows viewer process only; excludes Linux collector and discovery child processes.'
}
$json=$report|ConvertTo-Json
if ($OutputPath) { [IO.File]::WriteAllText($OutputPath,$json,(New-Object Text.UTF8Encoding($false))) }
$json
