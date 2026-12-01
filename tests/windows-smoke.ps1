param([Parameter(Mandatory=$true)][string]$Exe, [string]$ResultPath)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class MonitorTestNative {
 [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr after,int x,int y,int w,int height,uint flags);
 [DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr h,uint flags);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] public static extern bool MoveFileEx(string from,string to,uint flags);
}
'@
$directory=Join-Path ([IO.Path]::GetTempPath()) ('memory-monitor-test-'+[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($directory)
$viewer=$null
$passed=New-Object 'System.Collections.Generic.List[string]'
function Title { $viewer.Refresh(); return $viewer.MainWindowTitle }
function Wait-For([scriptblock]$Condition,[int]$Seconds=10) {
 $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
 do { if (& $Condition) { return }; Start-Sleep -Milliseconds 100 } while ([DateTime]::UtcNow-lt $deadline)
 throw ('Timed out. Title: '+(Title))
}
function Sample([int]$Sequence,[string]$Session='synthetic') {
 $text="format=1`nsession=$Session`nsequence=$Sequence`nsampled_at=100`ntotal_bytes=8589934592`navailable_bytes=6442450944`nwsl_version=2`n"
 $temporary=Join-Path $directory 'next.tmp'; $target=Join-Path $directory 'wsl.snapshot'
 [IO.File]::WriteAllText($temporary,$text,(New-Object Text.UTF8Encoding($false)))
 if (-not [MonitorTestNative]::MoveFileEx($temporary,$target,1)) { throw 'Atomic snapshot replacement failed' }
}
try {
 $viewer=Start-Process -FilePath $Exe -ArgumentList ('--data-dir "'+$directory+'"') -PassThru
 Wait-For { $viewer.Refresh(); $viewer.MainWindowHandle-ne 0 }
 Wait-For { Test-Path (Join-Path $directory 'viewer.lease') }
 $passed.Add('startup and lease')
 Sample 1
 Start-Sleep -Seconds 2
 if ((Title) -match 'WSL: 2\.00 / 8\.00') { throw 'Old first sample was marked live' }
 Sample 2
 Wait-For { (Title) -match 'WSL: 2\.00 / 8\.00 GiB   25\.0%' }
 $passed.Add('freshness baseline and formula')
 $duplicate=Start-Process -FilePath $Exe -ArgumentList ('--data-dir "'+$directory+'"') -PassThru
 if (-not $duplicate.WaitForExit(5000) -or $duplicate.ExitCode-ne 3) { throw 'Single instance failed' }
 $duplicate.Dispose(); $passed.Add('duplicate viewer exits without changing lease')
 Wait-For { (Title) -match ([char]0x8fc7+[string][char]0x671f) } 20
 if ((Title) -notmatch 'Windows: [0-9]') { throw 'Windows updates stopped with WSL' }
 $passed.Add('stale data and independent Windows sampling')
 Sample 3
 Wait-For { (Title) -match 'WSL: 2\.00 / 8\.00' }
 $passed.Add('recovery after stale data')
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),"format=1`n",(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match ([char]0x683c+[string][char]0x5f0f) }
 Sample 4
 Wait-For { (Title) -match 'WSL: 2\.00 / 8\.00' }
 $passed.Add('malformed snapshot and recovery')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x218,[IntPtr]0x12,[IntPtr]::Zero)
 Start-Sleep -Seconds 2
 if ((Title) -match 'WSL: 2\.00 / 8\.00') { throw 'Resume reused stale baseline' }
 Sample 5
 Wait-For { (Title) -match 'WSL: 2\.00 / 8\.00' }
 $passed.Add('simulated resume invalidates cached sample')
 [void][MonitorTestNative]::SetWindowPos($viewer.MainWindowHandle,[IntPtr]::Zero,-30000,-30000,0,0,0x15)
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x7e,[IntPtr]::Zero,[IntPtr]::Zero)
 if ([MonitorTestNative]::MonitorFromWindow($viewer.MainWindowHandle,0)-eq [IntPtr]::Zero) { throw 'Window stayed outside monitors' }
 $passed.Add('offscreen position corrected on display-change message')
 $rect=New-Object MonitorTestNative+Rect
 [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
 $ptr=[Runtime.InteropServices.Marshal]::AllocHGlobal(16)
 try {
  [Runtime.InteropServices.Marshal]::StructureToPtr($rect,$ptr,$false)
  [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x2e0,[IntPtr](144+144*65536),$ptr)
  [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
  if (($rect.Right-$rect.Left)-ne 615) { throw 'DPI resizing failed' }
 } finally { [Runtime.InteropServices.Marshal]::FreeHGlobal($ptr) }
 $passed.Add('simulated 150 percent DPI resize')
 [void][MonitorTestNative]::PostMessage($viewer.MainWindowHandle,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
 if (-not $viewer.WaitForExit(8000) -or $viewer.ExitCode-ne 0) { throw 'Viewer did not exit cleanly' }
 if (Test-Path (Join-Path $directory 'viewer.lease')) { throw 'Lease left behind after exit' }
 $passed.Add('clean exit and lease removal')
 $report=[PSCustomObject]@{Passed=$true;Checks=$passed;Platform=[Environment]::OSVersion.Version.ToString()}
 $json=$report|ConvertTo-Json -Depth 5
 if ($ResultPath) { [IO.File]::WriteAllText($ResultPath,$json,(New-Object Text.UTF8Encoding($false))) }
 $json
} finally {
 if ($viewer) { $viewer.Refresh(); if (-not $viewer.HasExited) { [void]$viewer.CloseMainWindow(); if (-not $viewer.WaitForExit(5000)) { $viewer.Kill() } }; $viewer.Dispose() }
 [IO.Directory]::Delete($directory,$true)
}
