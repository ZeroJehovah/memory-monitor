param([Parameter(Mandatory=$true)][string]$Exe, [string]$ResultPath)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class MonitorTestNative {
 [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
 [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; }
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point p);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
 [DllImport("user32.dll")] public static extern int ReleaseDC(IntPtr h,IntPtr dc);
 [DllImport("gdi32.dll")] public static extern uint GetPixel(IntPtr dc,int x,int y);
 [DllImport("user32.dll")] public static extern bool UpdateWindow(IntPtr h);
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
function Panel-Rect {
 $rect=New-Object MonitorTestNative+Rect
 [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
 return $rect
}
function Panel-Background {
 $dc=[MonitorTestNative]::GetDC($viewer.MainWindowHandle)
 try { return [MonitorTestNative]::GetPixel($dc,4,4) }
 finally { [void][MonitorTestNative]::ReleaseDC($viewer.MainWindowHandle,$dc) }
}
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
 if ((Title) -match 'WSL: +2\.0 / +8\.0 G') { throw 'Old first sample was marked live' }
 Sample 2
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G  +25\.0%' }
 $passed.Add('freshness baseline and formula')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]102,[IntPtr]::Zero)
 [void][MonitorTestNative]::UpdateWindow($viewer.MainWindowHandle)
 if ((Panel-Background)-ne 0x242120) { throw 'Dark theme background was not applied' }
 if ((Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch 'dark_theme=1') { throw 'Dark theme was not persisted' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]102,[IntPtr]::Zero)
 [void][MonitorTestNative]::UpdateWindow($viewer.MainWindowHandle)
 if ((Panel-Background)-ne 0xFFFFFF) { throw 'Light theme background was not restored' }
 $passed.Add('light/dark theme rendering and persistence')
 $normalSize=Panel-Rect
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]105,[IntPtr]::Zero)
 $largeSize=Panel-Rect
 if (($largeSize.Right-$largeSize.Left)-le ($normalSize.Right-$normalSize.Left) -or
     ($largeSize.Bottom-$largeSize.Top)-le ($normalSize.Bottom-$normalSize.Top)) { throw 'Large size did not enlarge the panel' }
 if ((Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch 'ui_scale_percent=120') { throw 'Large size was not persisted' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]103,[IntPtr]::Zero)
 $smallSize=Panel-Rect
 if (($smallSize.Right-$smallSize.Left)-ge ($normalSize.Right-$normalSize.Left) -or
     ($smallSize.Bottom-$smallSize.Top)-ge ($normalSize.Bottom-$normalSize.Top)) { throw 'Small size did not shrink the panel' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]104,[IntPtr]::Zero)
 $passed.Add('persistent window size options')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x20a,[IntPtr]7864320,[IntPtr]::Zero)
 $wheelLarge=Panel-Rect
 if (($wheelLarge.Right-$wheelLarge.Left)-le ($normalSize.Right-$normalSize.Left) -or
     (Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch 'ui_scale_percent=120') { throw 'Mouse wheel did not increase the persisted window size' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x20a,[IntPtr](-7864320),[IntPtr]::Zero)
 $wheelNormal=Panel-Rect
 if (($wheelNormal.Right-$wheelNormal.Left)-ne ($normalSize.Right-$normalSize.Left)) { throw 'Reverse wheel delta did not restore the standard size' }
 $passed.Add('mouse wheel size adjustment')
 $cursor=New-Object MonitorTestNative+Point
 [void][MonitorTestNative]::GetCursorPos([ref]$cursor)
 $beforeDrag=Panel-Rect
 try {
  [void][MonitorTestNative]::SetCursorPos($beforeDrag.Left+20,$beforeDrag.Top+20)
  [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x201,[IntPtr]1,[IntPtr]::Zero)
  [void][MonitorTestNative]::SetCursorPos($beforeDrag.Left+60,$beforeDrag.Top+45)
  [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x200,[IntPtr]1,[IntPtr]::Zero)
  [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x202,[IntPtr]::Zero,[IntPtr]::Zero)
  Start-Sleep -Milliseconds 100
 } finally { [void][MonitorTestNative]::SetCursorPos($cursor.X,$cursor.Y) }
 $afterDrag=Panel-Rect
 if ([Math]::Abs(($afterDrag.Left-$beforeDrag.Left)-40)-gt 12 -or
     [Math]::Abs(($afterDrag.Top-$beforeDrag.Top)-25)-gt 12) {
  throw ('Native caption drag delta was '+($afterDrag.Left-$beforeDrag.Left)+','+($afterDrag.Top-$beforeDrag.Top))
 }
 $passed.Add('captured drag and deferred refresh')
 $duplicate=Start-Process -FilePath $Exe -ArgumentList ('--data-dir "'+$directory+'"') -PassThru
 if (-not $duplicate.WaitForExit(5000) -or $duplicate.ExitCode-ne 3) { throw 'Single instance failed' }
 $duplicate.Dispose(); $passed.Add('duplicate viewer exits without changing lease')
 Wait-For { (Title) -match ([char]0x8fc7+[string][char]0x671f) } 20
 if ((Title) -notmatch 'Windows: +[0-9]') { throw 'Windows updates stopped with WSL' }
 $passed.Add('stale data and independent Windows sampling')
 Sample 3
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('recovery after stale data')
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),"format=1`n",(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match ([char]0x683c+[string][char]0x5f0f) }
 Sample 4
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('malformed snapshot and recovery')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x218,[IntPtr]0x12,[IntPtr]::Zero)
 Start-Sleep -Seconds 2
 if ((Title) -match 'WSL: +2\.0 / +8\.0 G') { throw 'Resume reused stale baseline' }
 Sample 5
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('simulated resume invalidates cached sample')
 $beforePercentGrowth=Panel-Rect
 $text="format=1`nsession=synthetic`nsequence=6`nsampled_at=100`ntotal_bytes=8589934592`navailable_bytes=0`nwsl_version=2`n"
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),$text,(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL:   8\.0 /   8\.0 G  100\.0%' }
 $afterPercentGrowth=Panel-Rect
 if ((Title) -notmatch 'Windows:  +[0-9]') {
  throw 'The Windows used-memory field did not expand to share the wider numeric columns'
 }
 if (($afterPercentGrowth.Right-$afterPercentGrowth.Left)-lt ($beforePercentGrowth.Right-$beforePercentGrowth.Left)) {
  throw 'The panel became narrower after its shared numeric columns expanded'
 }
 $passed.Add('numeric columns grow together for three-digit percentages')
 $beforeCapacityGrowth=Panel-Rect
 $text="format=1`nsession=synthetic`nsequence=7`nsampled_at=100`ntotal_bytes=8589934592000`navailable_bytes=6442450944000`nwsl_version=2`n"
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),$text,(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL: +2000\.0 / +8000\.0 G' }
 $afterCapacityGrowth=Panel-Rect
 if (($afterCapacityGrowth.Right-$afterCapacityGrowth.Left)-le ($beforeCapacityGrowth.Right-$beforeCapacityGrowth.Left)) {
  throw 'Wider memory numbers did not expand the panel'
 }
 $passed.Add('window expands to fit wider memory values')
 [void][MonitorTestNative]::SetWindowPos($viewer.MainWindowHandle,[IntPtr]::Zero,-30000,-30000,0,0,0x15)
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x7e,[IntPtr]::Zero,[IntPtr]::Zero)
 if ([MonitorTestNative]::MonitorFromWindow($viewer.MainWindowHandle,0)-eq [IntPtr]::Zero) { throw 'Window stayed outside monitors' }
 $passed.Add('offscreen position corrected on display-change message')
 $rect=New-Object MonitorTestNative+Rect
 [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
 $ptr=[Runtime.InteropServices.Marshal]::AllocHGlobal(16)
 try {
  [Runtime.InteropServices.Marshal]::StructureToPtr($rect,$ptr,$false)
  $beforeDpiWidth=$rect.Right-$rect.Left; $beforeDpiHeight=$rect.Bottom-$rect.Top
  [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x2e0,[IntPtr](144+144*65536),$ptr)
  [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
  if (($rect.Right-$rect.Left)-le $beforeDpiWidth -or ($rect.Bottom-$rect.Top)-le $beforeDpiHeight) { throw 'DPI resizing failed' }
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
