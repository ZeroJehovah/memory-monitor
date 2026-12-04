param([Parameter(Mandatory=$true)][string]$Exe, [string]$ResultPath, [string]$CaptureDirectory)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing,System.Windows.Forms
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class MonitorTestNative {
 [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
 [StructLayout(LayoutKind.Sequential)] public struct Point { public int X,Y; }
 [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h,out Rect r);
 [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint flags);
 [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
 [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point p);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern bool UpdateWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
 [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h,IntPtr after,int x,int y,int w,int height,uint flags);
 [DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr h,uint flags);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] public static extern bool MoveFileEx(string from,string to,uint flags);
}
'@
[void][MonitorTestNative]::SetThreadDpiAwarenessContext([IntPtr](-4))
$directory=Join-Path ([IO.Path]::GetTempPath()) ('memory-monitor-test-'+[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($directory)
$viewer=$null
$passed=New-Object 'System.Collections.Generic.List[string]'
$script:waitIndex=0
function Title { $viewer.Refresh(); return $viewer.MainWindowTitle }
function Panel-Rect {
 $rect=New-Object MonitorTestNative+Rect
 [void][MonitorTestNative]::GetWindowRect($viewer.MainWindowHandle,[ref]$rect)
 return $rect
}
function Assert-PanelInsideWorkArea([string]$Label) {
 $rect=Panel-Rect
 $area=[Windows.Forms.Screen]::FromHandle($viewer.MainWindowHandle).WorkingArea
 if ($rect.Left -lt $area.Left -or $rect.Top -lt $area.Top -or
     $rect.Right -gt $area.Right -or $rect.Bottom -gt $area.Bottom) {
  throw "$Label panel $($rect.Left),$($rect.Top),$($rect.Right),$($rect.Bottom) is outside work area $area"
 }
 return $rect
}
function Assert-PanelPixelLayout([string]$Label,[int]$SizePercent=100,[switch]$StatusRow,[switch]$Dark,[switch]$EqualGaps,[switch]$SimulatedDpi,[int]$HighRows=-1) {
 $window=$viewer.MainWindowHandle
 $client=New-Object MonitorTestNative+Rect
 [void][MonitorTestNative]::GetClientRect($window,[ref]$client)
 $width=$client.Right; $height=$client.Bottom
 $dpi=[MonitorTestNative]::GetDpiForWindow($window)
 $scale=$dpi/96.0*$SizePercent/100
 $textStart=0
 $bitmap=New-Object Drawing.Bitmap($width,$height)
 $graphics=[Drawing.Graphics]::FromImage($bitmap)
 try {
  $dc=$graphics.GetHdc()
  try {
   if (-not [MonitorTestNative]::PrintWindow($window,$dc,1)) { throw 'Window capture failed' }
  } finally { $graphics.ReleaseHdc($dc) }
  if ($CaptureDirectory) {
   [void][IO.Directory]::CreateDirectory($CaptureDirectory)
   $captureName=($Label -replace '[^A-Za-z0-9._-]','-')+'.png'
   $bitmap.Save((Join-Path $CaptureDirectory $captureName),[Drawing.Imaging.ImageFormat]::Png)
  }

  $background=$bitmap.GetPixel(0,0).ToArgb()
  $expected=if ($Dark) { [Drawing.Color]::FromArgb(32,33,36) } else { [Drawing.Color]::White }
  if ($background -ne $expected.ToArgb()) { throw "$Label background color did not match the theme" }
  # Locate the first separator independently from its y position. The title
  # supplies digit counts; GDI supplies the advances at this font size.
  $baseFontPixels=if ($SizePercent -eq 80) { 13 } elseif ($SizePercent -eq 120) { 18 } else { 15 }
  $fontPixels=if ($SimulatedDpi) {
   [Math]::Round(15*$scale, [MidpointRounding]::AwayFromZero)
  } else {
   [Math]::Round($baseFontPixels*$dpi/96.0, [MidpointRounding]::AwayFromZero)
  }
  $font=New-Object Drawing.Font('Segoe UI',[single]$fontPixels,[Drawing.GraphicsUnit]::Pixel)
  $flags=[Windows.Forms.TextFormatFlags]'NoPadding,SingleLine,NoPrefix'
  try {
   $digit=[Windows.Forms.TextRenderer]::MeasureText($graphics,'0',$font,[Drawing.Size]::Empty,$flags).Width
   $point=[Windows.Forms.TextRenderer]::MeasureText($graphics,'.',$font,[Drawing.Size]::Empty,$flags).Width
   $space=[Windows.Forms.TextRenderer]::MeasureText($graphics,' ',$font,[Drawing.Size]::Empty,$flags).Width
   $slashAdvance=[Windows.Forms.TextRenderer]::MeasureText($graphics,'/',$font,[Drawing.Size]::Empty,$flags).Width
   $pctAdvance=[Windows.Forms.TextRenderer]::MeasureText($graphics,'%',$font,[Drawing.Size]::Empty,$flags).Width
   $probe=New-Object Drawing.Bitmap(128,40)
   $probeGraphics=[Drawing.Graphics]::FromImage($probe)
   try {
    $probeGraphics.Clear([Drawing.Color]::White)
    [void][Windows.Forms.TextRenderer]::DrawText($probeGraphics,'0123456789',$font,[Drawing.Point]::new(0,0),[Drawing.Color]::Black,$flags)
    $top=$probe.Height; $bottom=-1
    for ($py=0;$py -lt $probe.Height;$py++) { for ($px=0;$px -lt $probe.Width;$px++) {
     $pixel=$probe.GetPixel($px,$py)
     if ($pixel.R -lt 245 -or $pixel.G -lt 245 -or $pixel.B -lt 245) {
      $top=[Math]::Min($top,$py); $bottom=[Math]::Max($bottom,$py)
     }
    } }
    if ($bottom -lt $top) { throw 'Could not measure the digit ink height' }
    $iconHeight=$bottom-$top+1
    $expectedIcon=[int][Math]::Round($iconHeight*11/9,[MidpointRounding]::AwayFromZero)
   } finally { $probeGraphics.Dispose(); $probe.Dispose() }
   $textStart=2*$digit+$expectedIcon
  } finally { $font.Dispose() }
  if (-not $StatusRow) {
   $script:usedChars=4
   foreach ($value in [regex]::Matches((Title),'(?:Windows|WSL): +([0-9]+\.[0-9])')) {
    $script:usedChars=[Math]::Max($script:usedChars,$value.Groups[1].Length)
   }
  }
  $rows=@()
  $allTop=$height
  $allBottom=-1
  for ($row=0;$row -lt 2;$row++) {
   $start=[int][Math]::Floor($height*$row/2); $end=[int][Math]::Floor($height*($row+1)/2)
   $ink=New-Object bool[] $width
   $tops=New-Object int[] $width
   $bottoms=New-Object int[] $width
   $redIcon=$false; $redText=$false; $iconEdgeColors=@{}
   $iconTop=$height; $iconBottom=-1; $textTop=$height; $textBottom=-1; $textRight=-1
   for ($y=$start;$y -lt $end;$y++) {
    for ($x=0;$x -lt $width;$x++) {
     $pixel=$bitmap.GetPixel($x,$y)
     if ($pixel.ToArgb() -eq $background) { continue }
     if ($HighRows -ge 0 -and [Math]::Abs($pixel.R-219) -lt 16 -and
         [Math]::Abs($pixel.G-64) -lt 16 -and [Math]::Abs($pixel.B-64) -lt 16) {
      if ($x -lt $textStart) { $redIcon=$true } else { $redText=$true }
     }
     if ($allTop -eq $height) { $allTop=$y }
     $allBottom=$y
     if ($x -lt $textStart) {
      $foreground=if ($Dark) { [Drawing.Color]::FromArgb(241,243,244) } elseif ($HighRows -ge 0 -and (($HighRows -band (1 -shl $row)) -ne 0)) { [Drawing.Color]::FromArgb(219,64,64) } else { [Drawing.Color]::FromArgb(32,33,36) }
      if ($pixel.ToArgb() -ne $foreground.ToArgb()) { $iconEdgeColors[$pixel.ToArgb()]=$true }
     }
     if (-not $ink[$x]) { $tops[$x]=$y }
     $bottoms[$x]=$y
     $ink[$x]=$true
     if ($x -lt $textStart) {
      $iconTop=[Math]::Min($iconTop,$y); $iconBottom=$y
     } else {
      $textTop=[Math]::Min($textTop,$y); $textBottom=$y; $textRight=[Math]::Max($textRight,$x)
     }
    }
   }
   $textHeight=$textBottom-$textTop+1
   $observedIcon=$iconBottom-$iconTop+1
   if ($textRight -lt 0 -or [Math]::Abs(($iconTop+$iconBottom)-($textTop+$textBottom)) -gt 2) {
    throw "$Label row $row has misaligned icon y=$iconTop..$iconBottom and text y=$textTop..$textBottom"
   }
   if ([Math]::Abs($observedIcon-$expectedIcon) -gt 1 -or $observedIcon -le $textHeight) {
    throw "$Label row $row icon is $observedIcon px while text is $textHeight px; expected about $expectedIcon px"
   }
   $expectedRed=($HighRows -band (1 -shl $row)) -ne 0
   if ($HighRows -ge 0 -and ($redIcon -ne $expectedRed -or $redText -ne $expectedRed)) {
    throw "$Label row $row expected red=$expectedRed, saw icon=$redIcon text=$redText"
   }
   if ($iconEdgeColors.Count -lt 2) {
    throw "$Label row $row has too few intermediate icon shades; the vector mark may be aliased"
   }
   $runs=@([regex]::Matches((-join ($ink | ForEach-Object { if ($_) { '1' } else { '0' } })),'1+'))
   $padding=$runs[0].Index
   $first=2*$padding+$expectedIcon
   $slash=$first+($script:usedChars-1)*$digit+$point
   # ClearType can place the slash a few pixels to the right of the integer
   # advance estimate. Identify that lower-left tip without mistaking the
   # preceding digit for the separator.
   $tip=-1
   for ($candidate=$slash;$candidate -le $slash+2;$candidate++) {
    if ($ink[$candidate]) {
     $tip=$candidate
     break
    }
   }
   if ($tip -lt 0) {
    throw "$Label row $row expected the slash at x=$slash, flush with the used column"
   }
   $slash=$tip
   $ranges=@{slash=@($slash,($slash+$slashAdvance))}
   if (-not ($StatusRow -and $row -eq 1)) {
    $ranges['digits']=@($first,($slash-1))
    $ranges['percent']=@(($textRight-$pctAdvance+1),$textRight)
   }
   foreach ($region in $ranges.Keys) {
    $left,$right=$ranges[$region]
    $columns=@($left..$right | Where-Object { $ink[$_] })
    $top=($tops[$columns] | Measure-Object -Minimum).Minimum
    $bottom=($bottoms[$columns] | Measure-Object -Maximum).Maximum
    if ([Math]::Abs(($top+$bottom)-($iconTop+$iconBottom)) -gt 2) {
     throw "$Label row $row has misaligned $region at y=$top..$bottom and icon at $iconTop..$iconBottom"
    }
   }
   $rows+=@{Right=$textRight}
   if ($padding -ne $width-1-$textRight) { throw "$Label row $row has unequal outer margins" }
   if ($EqualGaps -and $row -eq 1) {
    $gaps=@()
    for ($i=1;$i -lt $runs.Count;$i++) { $gaps+=($runs[$i].Index-$runs[$i-1].Index-$runs[$i-1].Length) }
    $percentEnd=$runs.Count-1
    $groupGaps=@(for ($i=1;$i -lt $runs.Count;$i++) {
     if ($runs[$i].Index -gt $slash -and $i -le $percentEnd) { $gaps[$i-1] }
    })
    if (-not $groupGaps.Count -or $groupGaps[-1] -ne $space) {
     throw "$Label expected a $space-pixel G-to-percent gap, saw $gaps"
    }
   }
   if ($StatusRow -and $row -eq 1) {
    # Count the three short strokes on their common midline. Ignore the
    # separator cell; its projection can touch the first dash horizontally.
    $mid=$bottoms[$textRight]
    $strokes=-join $(for ($x=$first;$x -le $textRight;$x++) {
     if (($x -lt $slash -or $x -gt $slash+$slashAdvance+1) -and
         $bitmap.GetPixel($x,$mid).ToArgb() -ne $background) { '1' } else { '0' }
    })
    if ([regex]::Matches($strokes,'1+').Count -ne 3) { throw "$Label expected three placeholders" }
   }
  }
  if (-not $StatusRow -and ($rows[0].Right -ne $rows[1].Right)) {
   throw "$Label has misaligned numeric columns"
  }
  $margin=$width-1-[Math]::Max($rows[0].Right,$rows[1].Right)
  if ([Math]::Abs($margin-$digit) -gt 1) {
   throw "$Label has $margin unused pixels at the right edge; expected one digit width ($digit)"
  }
  $topMargin=$allTop
  $bottomMargin=$height-1-$allBottom
  if ($topMargin -ne $bottomMargin -or [Math]::Abs($topMargin-$padding) -gt 1) {
   throw "$Label has top=$topMargin, bottom=$bottomMargin, left=$padding and right=$margin margins"
  }
 } finally { $graphics.Dispose(); $bitmap.Dispose() }
}
function Wait-For([scriptblock]$Condition,[int]$Seconds=10) {
 $script:waitIndex++
 $waitId=$script:waitIndex
 $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
 do { if (& $Condition) { return }; Start-Sleep -Milliseconds 100 } while ([DateTime]::UtcNow-lt $deadline)
 $logPath=Join-Path $directory 'viewer.log'
 $logTail=if (Test-Path $logPath) { (Get-Content $logPath -Tail 8) -join ' | ' } else { 'no viewer.log' }
 throw ('Timed out at wait #{0}. Title: {1}; log: {2}' -f $waitId,(Title),$logTail)
}
function Sample([int]$Sequence,[string]$Session='synthetic',[long]$Available=6442450944,[long]$Total=8589934592) {
 $text="format=1`nsession=$Session`nsequence=$Sequence`nsampled_at=100`ntotal_bytes=$Total`navailable_bytes=$Available`nwsl_version=2`n"
 $temporary=Join-Path $directory 'next.tmp'; $target=Join-Path $directory 'wsl.snapshot'
 [IO.File]::WriteAllText($temporary,$text,(New-Object Text.UTF8Encoding($false)))
 if (-not [MonitorTestNative]::MoveFileEx($temporary,$target,1)) { throw 'Atomic snapshot replacement failed' }
}
try {
 [IO.File]::WriteAllText((Join-Path $directory 'window.ini'),"[window]`r`nx=30000`r`ny=30000`r`ntaskbar=0`r`n[thresholds]`r`nwindows_percent=1`r`nwsl_percent=25`r`n")
 $viewer=Start-Process -FilePath $Exe -ArgumentList ('--data-dir "'+$directory+'"') -PassThru
 Wait-For { $viewer.Refresh(); $viewer.MainWindowHandle-ne 0 }
 Wait-For { Test-Path (Join-Path $directory 'viewer.lease') }
 $startupRect=Assert-PanelInsideWorkArea 'Startup restoration'
 $startupConfig=Get-Content (Join-Path $directory 'window.ini') -Raw
 if ($startupConfig -notmatch "(?m)^x=$($startupRect.Left)\r?$" -or
     $startupConfig -notmatch "(?m)^y=$($startupRect.Top)\r?$") {
  throw 'Startup did not persist the corrected on-screen position'
 }
 $passed.Add('startup and lease')
 $passed.Add('offscreen saved position corrected and persisted at startup')
 Sample 1
 Start-Sleep -Seconds 2
 if ((Title) -match 'WSL: +2\.0 / +8\.0 G') { throw 'Old first sample was marked live' }
 Sample 2
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G  +25\.0%' }
 $passed.Add('freshness baseline and formula')
 Assert-PanelPixelLayout 'Light theme' -HighRows 3
 $passed.Add('numeric ink bounds for icons, slash and percent with compact spacing')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]102,[IntPtr]::Zero)
 [void][MonitorTestNative]::UpdateWindow($viewer.MainWindowHandle)
 if ((Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch 'dark_theme=1') { throw 'Dark theme was not persisted' }
 Assert-PanelPixelLayout 'Dark theme' -Dark -HighRows 3
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]102,[IntPtr]::Zero)
 [void][MonitorTestNative]::UpdateWindow($viewer.MainWindowHandle)
 Assert-PanelPixelLayout 'Restored light theme'
 $passed.Add('light/dark theme rendering and persistence')
 $normalSize=Panel-Rect
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]105,[IntPtr]::Zero)
 $largeSize=Panel-Rect
 Assert-PanelPixelLayout 'Large size' 120
 if (($largeSize.Right-$largeSize.Left)-le ($normalSize.Right-$normalSize.Left) -or
     ($largeSize.Bottom-$largeSize.Top)-le ($normalSize.Bottom-$normalSize.Top)) { throw 'Large size did not enlarge the panel' }
 if ((Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch 'ui_scale_percent=120') { throw 'Large size was not persisted' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]103,[IntPtr]::Zero)
 $smallSize=Panel-Rect
 Assert-PanelPixelLayout 'Small size' 80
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
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]103,[IntPtr]::Zero)
 $smallWidth=Panel-Rect
 $minimumDpi=[MonitorTestNative]::GetDpiForWindow($viewer.MainWindowHandle)
 $minimumMaxWidth=[Math]::Ceiling(135*$minimumDpi/96.0)
 if (($smallWidth.Right-$smallWidth.Left) -gt $minimumMaxWidth) {
  throw "The minimum-size readout exceeded the taskbar 135-DIP width cap: width=$($smallWidth.Right-$smallWidth.Left), max=$minimumMaxWidth"
 }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]104,[IntPtr]::Zero)
 $passed.Add('minimum-size layout uses the taskbar width cap')
 $cursor=New-Object MonitorTestNative+Point
 [void][MonitorTestNative]::GetCursorPos([ref]$cursor)
 [void][MonitorTestNative]::SetWindowPos($viewer.MainWindowHandle,[IntPtr]::Zero,100,100,0,0,0x15)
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
 Wait-For { (Title) -match 'WSL: - / - -$' }
 Wait-For { (Get-Content (Join-Path $directory 'viewer.log') -Raw) -match 'sample expired.*last_sequence=2' }
 Assert-PanelPixelLayout 'Stale placeholder' -StatusRow -HighRows 1
 if ((Title) -notmatch 'Windows: +[0-9]') { throw 'Windows updates stopped with WSL' }
 $passed.Add('stale data and independent Windows sampling')
 Sample 3
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('recovery after stale data')
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),"format=1`n",(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL: - / - -$' }
 Wait-For { (Get-Content (Join-Path $directory 'viewer.log') -Raw) -match 'missing required snapshot fields.*bytes_read=9' }
 Assert-PanelPixelLayout 'Error status' -StatusRow
 Sample 4
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('malformed snapshot and recovery')
 $errorMarker=Join-Path $directory 'wsl.snapshot'
 [IO.File]::WriteAllText($errorMarker,"error=meminfo`n",(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL: - / - -$' }
 Wait-For { (Get-Content (Join-Path $directory 'viewer.log') -Raw) -match 'collector could not sample /proc/meminfo' }
 [IO.File]::Delete($errorMarker)
 Wait-For { (Get-Content (Join-Path $directory 'viewer.log') -Raw) -match 'cannot open wsl.snapshot; win32=2' }
 $passed.Add('producer failure marker and file-open diagnostics')
 Sample 5
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x218,[IntPtr]0x12,[IntPtr]::Zero)
 if ((Title) -notmatch 'Windows: - / - - \| WSL: - / - -$') { throw 'Resume did not clear both rows together' }
 Start-Sleep -Seconds 2
 if ((Title) -match 'WSL: +2\.0 / +8\.0 G') { throw 'Resume reused stale baseline' }
 Sample 6
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('simulated resume invalidates cached sample')
 $beforePercentGrowth=Panel-Rect
 $text="format=1`nsession=synthetic`nsequence=7`nsampled_at=100`ntotal_bytes=8589934592`navailable_bytes=0`nwsl_version=2`n"
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),$text,(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL: +8\.0 / +8\.0 G  +100\.0%' }
 $afterPercentGrowth=Panel-Rect
 $growth=($afterPercentGrowth.Right-$afterPercentGrowth.Left)-($beforePercentGrowth.Right-$beforePercentGrowth.Left)
 $dpi=[MonitorTestNative]::GetDpiForWindow($viewer.MainWindowHandle)
 if ($growth -le 0 -or $growth -gt [Math]::Ceiling(15*$dpi/96.0)) {
  throw "Three-digit percentage should grow only one column, observed $growth extra pixels"
 }
 Assert-PanelPixelLayout 'Three-digit percentage'
 $passed.Add('only the percentage column grows at 100 percent')
 $beforeCapacityGrowth=Panel-Rect
 $text="format=1`nsession=synthetic`nsequence=8`nsampled_at=100`ntotal_bytes=8589934592000`navailable_bytes=6442450944000`nwsl_version=2`n"
 [IO.File]::WriteAllText((Join-Path $directory 'wsl.snapshot'),$text,(New-Object Text.UTF8Encoding($false)))
 Wait-For { (Title) -match 'WSL: +2000\.0 / +8000\.0 G' }
 $afterCapacityGrowth=Panel-Rect
 if (($afterCapacityGrowth.Right-$afterCapacityGrowth.Left)-le ($beforeCapacityGrowth.Right-$beforeCapacityGrowth.Left)) {
  throw "Wider memory numbers did not expand the panel: before=$($beforeCapacityGrowth.Right-$beforeCapacityGrowth.Left) after=$($afterCapacityGrowth.Right-$afterCapacityGrowth.Left), $(Title)"
 }
 Assert-PanelPixelLayout 'Wide capacity' -EqualGaps
 Wait-For { (Title) -match 'WSL: - / - -$' }
 $staleWide=Panel-Rect
 if ($staleWide.Right-$staleWide.Left -ne $afterCapacityGrowth.Right-$afterCapacityGrowth.Left) { throw 'Placeholder shrank the wider columns' }
 Assert-PanelPixelLayout 'Wide placeholder' -StatusRow
 Sample 9
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $restored=Panel-Rect
 if (($restored.Right-$restored.Left) -ne ($beforePercentGrowth.Right-$beforePercentGrowth.Left)) {
  throw "The panel did not return to its original width after the large sample: original=$($beforePercentGrowth.Right-$beforePercentGrowth.Left) restored=$($restored.Right-$restored.Left), $(Title)"
 }
 $passed.Add('window expands and shrinks to fit wider memory values')
 [void][MonitorTestNative]::SetWindowPos($viewer.MainWindowHandle,[IntPtr]::Zero,-30000,-30000,0,0,0x15)
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x7e,[IntPtr]::Zero,[IntPtr]::Zero)
 if ([MonitorTestNative]::MonitorFromWindow($viewer.MainWindowHandle,0)-eq [IntPtr]::Zero) { throw 'Window stayed outside monitors' }
 $displayRect=Assert-PanelInsideWorkArea 'Display-change restoration'
 $displayConfig=Get-Content (Join-Path $directory 'window.ini') -Raw
 if ($displayConfig -notmatch "(?m)^x=$($displayRect.Left)\r?$" -or
     $displayConfig -notmatch "(?m)^y=$($displayRect.Top)\r?$") {
  throw 'Display-change correction was not persisted'
 }
 $passed.Add('offscreen position corrected and persisted on display-change message')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]106,[IntPtr]::Zero)
 if ((Get-Content (Join-Path $directory 'window.ini') -Raw) -notmatch '(?m)^taskbar=1\r?$') {
  throw 'Taskbar mode was not persisted before the return-to-floating test'
 }
 [void][MonitorTestNative]::SetWindowPos($viewer.MainWindowHandle,[IntPtr]::Zero,-30000,-30000,0,0,0x15)
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]106,[IntPtr]::Zero)
 $floatingRect=Assert-PanelInsideWorkArea 'Return-to-floating restoration'
 $floatingConfig=Get-Content (Join-Path $directory 'window.ini') -Raw
 if ($floatingConfig -notmatch '(?m)^taskbar=0\r?$' -or
     $floatingConfig -notmatch "(?m)^x=$($floatingRect.Left)\r?$" -or
     $floatingConfig -notmatch "(?m)^y=$($floatingRect.Top)\r?$") {
  throw 'Returning to floating mode did not restore and persist the on-screen position'
 }
 $passed.Add('offscreen position corrected and persisted when switching back to floating mode')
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
 Assert-PanelPixelLayout 'Simulated 144 DPI' ([int](14400/$dpi)) -SimulatedDpi
 $passed.Add('simulated 150 percent DPI resize and pixel alignment')
 # Both samples still display 25.0% and the same capacities. Only color changes.
 Sample 10 -Available 6442450945
 Wait-For {
  if ((Title) -notmatch 'WSL: +2\.0 / +8\.0 G  +25\.0%') { return $false }
  try { Assert-PanelPixelLayout 'One byte below threshold' ([int](14400/$dpi)) -SimulatedDpi -HighRows 1; return $true } catch { return $false }
 }
 Sample 11
 Wait-For {
  try { Assert-PanelPixelLayout 'Exactly at threshold' ([int](14400/$dpi)) -SimulatedDpi -HighRows 3; return $true } catch { return $false }
 }
 $passed.Add('independent thresholds, red text and icons, and color changes with identical rounded values')
 [void][MonitorTestNative]::SendMessage($viewer.MainWindowHandle,0x111,[IntPtr]103,[IntPtr]::Zero)
 Sample 12 -Available 6442450944000 -Total 8589934592000
 Wait-For { (Title) -match 'WSL: +2000\.0 / +8000\.0 G' }
 $smallWide=Panel-Rect
 if (($smallWide.Right-$smallWide.Left) -gt [Math]::Ceiling(135*144/96.0)) {
  throw 'The minimum-size wide-reading font did not shrink to the taskbar width cap'
 }
 Sample 13
 Wait-For { (Title) -match 'WSL: +2\.0 / +8\.0 G' }
 $passed.Add('minimum-size font fits wide readings and returns to 13px for compact readings')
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
