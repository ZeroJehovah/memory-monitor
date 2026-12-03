param(
    [Parameter(Mandatory=$true)][string]$Exe,
    [string]$TaskbarDll,
    [string]$ResultPath,
    [string]$CaptureDirectory
)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class TaskbarInjectedNative {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls,string title);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd,out Rect rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd,IntPtr dc,uint flags);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc,IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd,StringBuilder text,int count);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd,uint msg,IntPtr w,IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags,uint x,uint y,uint data,UIntPtr extra);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] public static extern bool MoveFileEx(string from,string to,uint flags);
    public static IntPtr FindProcessWindow(uint pid,string className,bool visible) {
        IntPtr found=IntPtr.Zero;
        EnumWindows((hwnd,lparam)=>{
            uint owner=0;
            if(GetWindowThreadProcessId(hwnd,out owner)==0||owner!=pid) return true;
            if(visible&&!IsWindowVisible(hwnd)) return true;
            var text=new StringBuilder(128);
            if(GetClassName(hwnd,text,text.Capacity)==0||!String.Equals(text.ToString(),className,StringComparison.OrdinalIgnoreCase)) return true;
            found=hwnd;
            return false;
        },IntPtr.Zero);
        return found;
    }
    public static IntPtr FindClassWindow(string className) {
        IntPtr found=IntPtr.Zero;
        EnumWindows((hwnd,lparam)=>{
            var text=new StringBuilder(128);
            if(GetClassName(hwnd,text,text.Capacity)==0||!String.Equals(text.ToString(),className,StringComparison.OrdinalIgnoreCase)) return true;
            found=hwnd;
            return false;
        },IntPtr.Zero);
        return found;
    }
    public static void RightClick(int x,int y) {
        SetCursorPos(x,y);
        mouse_event(0x0008,0,0,0,UIntPtr.Zero);
        mouse_event(0x0010,0,0,0,UIntPtr.Zero);
    }
}
'@
[void][TaskbarInjectedNative]::SetThreadDpiAwarenessContext([IntPtr](-4))

if (-not $TaskbarDll) {
    $TaskbarDll=Join-Path (Split-Path -Parent $Exe) 'MemoryMonitorTaskbar.dll'
}
if (-not (Test-Path -LiteralPath $TaskbarDll)) { throw "Taskbar DLL not found: $TaskbarDll" }

$directory=Join-Path ([IO.Path]::GetTempPath()) ('memory-monitor-injected-'+[Guid]::NewGuid().ToString('N'))
$data=Join-Path $directory 'data'
[IO.Directory]::CreateDirectory($data)|Out-Null
$localExe=Join-Path $directory 'MemoryMonitor.exe'
$localDll=Join-Path $directory 'MemoryMonitorTaskbar.dll'
Copy-Item -LiteralPath $Exe -Destination $localExe
Copy-Item -LiteralPath $TaskbarDll -Destination $localDll
$newline=[Environment]::NewLine
[IO.File]::WriteAllText((Join-Path $data 'window.ini'),
    "[window]${newline}taskbar=1${newline}[thresholds]${newline}windows_percent=90${newline}wsl_percent=25${newline}",
    [Text.UTF8Encoding]::new($false))

$passed=New-Object 'System.Collections.Generic.List[string]'
$viewer=$null
$crashViewer=$null
$explorerPid=0
function Find-Uia([Windows.Automation.AutomationElement]$Root,[string]$Property,[string]$Value) {
    $condition=New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::$Property,$Value)
    $Root.FindFirst([Windows.Automation.TreeScope]::Descendants,$condition)
}
function Find-Panel {
    Find-Uia ([Windows.Automation.AutomationElement]::RootElement) 'AutomationIdProperty' 'MemoryMonitorPanel'
}
function Find-PanelChild([Windows.Automation.AutomationElement]$Panel,[string]$Id) {
    Find-Uia $Panel 'AutomationIdProperty' $Id
}
function Wait-For([scriptblock]$Condition,[int]$Seconds=10,[string]$Message='condition') {
    $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $value=& $Condition
        if ($value) { return $value }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Timed out waiting for $Message"
}
function Explorer-Dll {
    $process=Get-Process -Id $explorerPid -ErrorAction SilentlyContinue
    if (-not $process) { return $null }
    $process.Modules | Where-Object { $_.ModuleName -eq 'MemoryMonitorTaskbar.dll' } | Select-Object -First 1
}
function Sample([int]$Sequence,[long]$Available=6442450944,[long]$Total=8589934592) {
    $temporary=Join-Path $data 'next.snapshot'
    $target=Join-Path $data 'wsl.snapshot'
    $text="format=1${newline}session=injected-test${newline}sequence=$Sequence${newline}sampled_at=100${newline}total_bytes=$Total${newline}available_bytes=$Available${newline}wsl_version=2${newline}"
    [IO.File]::WriteAllText($temporary,$text,[Text.UTF8Encoding]::new($false))
    if (-not [TaskbarInjectedNative]::MoveFileEx($temporary,$target,1)) { throw 'Atomic snapshot replacement failed' }
}

function Assert-ReadoutLayout([string]$Label,[switch]$Placeholder) {
    $panel=Find-Panel
    $bounds=$panel.Current.BoundingRectangle
    $anchors=@{}
    foreach ($rowId in @('WinRow','WslRow')) {
        $row=Find-PanelChild $panel $rowId
        foreach ($field in @('Used','Slash','Total','Percent')) {
            $element=Find-PanelChild $row $field
            if (-not $element -or $element.Current.ClassName -ne 'TextBlock') {
                throw "$Label $rowId $field must use a native font glyph"
            }
            $r=$element.Current.BoundingRectangle
            if ($r.Left -lt $bounds.Left -or $r.Right -gt $bounds.Right -or
                $r.Top -lt $bounds.Top -or $r.Bottom -gt $bounds.Bottom) {
                throw "$Label $rowId $field is clipped by the panel"
            }
            if ($rowId -eq 'WinRow') { $anchors[$field]=$r }
            elseif ([Math]::Abs($r.Right-$anchors[$field].Right) -gt 0.01 -or
                    [Math]::Abs($r.Width-$anchors[$field].Width) -gt 0.01) {
                throw "$Label $field columns are misaligned"
            }
            if ($rowId -eq 'WslRow' -and $field -eq 'Percent') {
                $expected=if ($Placeholder) { '^-$' } else { '%$' }
                if ($element.Current.Name -notmatch $expected) { throw "$Label percentage glyph is missing" }
            }
        }
    }
    if ($anchors['Percent'].Left-$anchors['Total'].Right -lt 1) {
        throw "$Label is missing the space between G and the percentage"
    }
    $wr=New-Object TaskbarInjectedNative+Rect
    [void][TaskbarInjectedNative]::GetWindowRect($taskbar,[ref]$wr)
    $bitmap=[Drawing.Bitmap]::new($wr.Right-$wr.Left,$wr.Bottom-$wr.Top)
    $graphics=[Drawing.Graphics]::FromImage($bitmap)
    try {
        $dc=$graphics.GetHdc()
        try {
            if (-not [TaskbarInjectedNative]::PrintWindow($taskbar,$dc,2)) { throw 'Taskbar capture failed' }
        } finally { $graphics.ReleaseHdc($dc) }
        $crop=$bitmap.Clone([Drawing.Rectangle]::new([int]($bounds.Left-$wr.Left),0,
            [int]$bounds.Width,$bitmap.Height),$bitmap.PixelFormat)
        try {
            if (-not $Placeholder) {
                $inkColumns=New-Object 'System.Collections.Generic.List[int]'
                for ($x=0;$x -lt $crop.Width;$x++) {
                    $ink=$false
                    for ($y=0;$y -lt $crop.Height;$y++) {
                        $pixel=$crop.GetPixel($x,$y)
                        if ([Math]::Max($pixel.R,[Math]::Max($pixel.G,$pixel.B)) -ge 192) {
                            $ink=$true
                            break
                        }
                    }
                    if ($ink) { $inkColumns.Add($x) }
                }
                if ($inkColumns.Count -eq 0) { throw "$Label screenshot contains no visible readout pixels" }
                $leftInset=$inkColumns[0]
                $rightInset=$crop.Width-1-$inkColumns[$inkColumns.Count-1]
                $percentText=(Find-PanelChild (Find-PanelChild $panel 'WslRow') 'Percent').Current.Name.Trim()
                $digitWidth=$anchors['Percent'].Width/$percentText.Length
                if ([Math]::Abs($leftInset-$rightInset) -gt 1 -or
                    [Math]::Abs($leftInset-$digitWidth) -gt 2) {
                    throw "$Label expected one digit of matching outer inset, saw left=$leftInset right=$rightInset digit=$digitWidth"
                }
            }
            if ($CaptureDirectory) {
                [void][IO.Directory]::CreateDirectory($CaptureDirectory)
                $crop.Save((Join-Path $CaptureDirectory "$Label.png"),[Drawing.Imaging.ImageFormat]::Png)
            }
        } finally { $crop.Dispose() }
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
    return $anchors
}

try {
    $taskbar=[TaskbarInjectedNative]::FindWindow('Shell_TrayWnd',$null)
    if ($taskbar -eq [IntPtr]::Zero) { throw 'Shell_TrayWnd is unavailable' }
    [void][TaskbarInjectedNative]::GetWindowThreadProcessId($taskbar,[ref]$explorerPid)
    if (Get-Process windhawk -ErrorAction SilentlyContinue) { throw 'Windhawk is running' }

    Sample 1
    $viewer=Start-Process -FilePath $localExe -ArgumentList ("--data-dir `"$data`"") -PassThru
    $panel=Wait-For { Find-Panel } 12 'injected taskbar panel'
    $module=Wait-For { Explorer-Dll } 5 'taskbar DLL in Explorer'
    if ($module.FileName -ne $localDll) { throw "Unexpected injected DLL: $($module.FileName)" }
    $passed.Add('viewer remotely loads its own DLL into Explorer without Windhawk')

    $rect=$panel.Current.BoundingRectangle
    $rasterScale=[TaskbarInjectedNative]::GetDpiForWindow($taskbar)/96.0
    if ($rect.Width -gt 135*$rasterScale+1 -or $rect.Width -le 0 -or $rect.Height -le 0) {
        throw "Unexpected panel bounds: $($rect.Width)x$($rect.Height)"
    }
    $passed.Add('SystemTrayFrameGrid contains a readout-fitted XAML panel no wider than 135 DIP')

    Sample 2
    $win=Wait-For {
        $element=Find-PanelChild $panel 'WinRow'
        if ($element -and $element.Current.Name -notmatch '^\s*-') { $element }
    } 8 'live Windows row'
    Start-Sleep -Milliseconds 1200
    Sample 3
    $wsl=Wait-For {
        $element=Find-PanelChild $panel 'WslRow'
        if ($element -and $element.Current.Name -notmatch '^\s*-') { $element }
    } 8 'live WSL row'
    if ($win.Current.Name -notmatch '^\s*[0-9]+\.[0-9]/\s*[0-9]+\.[0-9]G\s+[0-9]+\.[0-9]%$' -or
        $wsl.Current.Name -notmatch '^\s*2\.0/\s*8\.0G\s+25\.0%$') {
        throw "Unexpected taskbar rows: Windows='$($win.Current.Name)' WSL='$($wsl.Current.Name)'"
    }
    $passed.Add('both Windows and WSL rows update in Explorer XAML')

    $normal=Assert-ReadoutLayout 'normal'
    Sample 4 -Available 0
    [void](Wait-For { (Find-PanelChild (Find-Panel) 'WslRow').Current.Name -match '100\.0%' } 8 '100 percent')
    [void](Assert-ReadoutLayout 'percent-100')
    Sample 5 -Available 0 -Total 8589934592000
    [void](Wait-For { (Find-PanelChild (Find-Panel) 'WslRow').Current.Name -match '8000\.0/8000\.0G' } 8 'wide capacity')
    $wide=Assert-ReadoutLayout 'wide'
    [void](Wait-For { (Find-PanelChild (Find-Panel) 'WslRow').Current.Name -match '^\s*-' } 8 'stale placeholder')
    $stale=Assert-ReadoutLayout 'stale' -Placeholder
    foreach ($field in $wide.Keys) {
        if ($stale[$field].Right -ne $wide[$field].Right -or $stale[$field].Width -ne $wide[$field].Width) {
            throw "Stale sample changed the $field column"
        }
    }
    Sample 6
    [void](Wait-For { (Find-PanelChild (Find-Panel) 'WslRow').Current.Name -match '25\.0%' } 8 'restored sample')
    $script:restoredLayout=$null
    [void](Wait-For {
        try {
            $candidate=Assert-ReadoutLayout 'restored'
            foreach ($field in $normal.Keys) {
                if ($candidate[$field].Right -ne $normal[$field].Right -or
                    $candidate[$field].Width -ne $normal[$field].Width) { return $false }
            }
            $script:restoredLayout=$candidate
            return $true
        } catch { return $false }
    } 5 'restored taskbar column bounds')
    $passed.Add('native symbols and aligned columns fit normal, 100 percent, wide, stale and restored readings')

    $taskbarRoot=[Windows.Automation.AutomationElement]::FromHandle($taskbar)
    $all=$taskbarRoot.FindAll([Windows.Automation.TreeScope]::Descendants,
        [Windows.Automation.Condition]::TrueCondition)
    $taskButtons=@($all | Where-Object { $_.Current.ClassName -eq 'Taskbar.TaskListButtonAutomationPeer' })
    $trayButtons=@($all | Where-Object { $_.Current.ClassName -like 'SystemTray.*Button*' })
    if ($taskButtons.Count -eq 0 -or $trayButtons.Count -eq 0) { throw 'Taskbar layout elements are missing' }
    $taskRight=($taskButtons | ForEach-Object { $_.Current.BoundingRectangle.Right } | Measure-Object -Maximum).Maximum
    $trayLeft=($trayButtons | ForEach-Object { $_.Current.BoundingRectangle.Left } | Measure-Object -Minimum).Minimum
    $rect=$panel.Current.BoundingRectangle
    if ($taskRight -gt $rect.Left + 1 -or $trayLeft -lt $rect.Right - 1) {
        throw "Layout did not reserve the panel: taskRight=$taskRight panel=$($rect.Left)..$($rect.Right) trayLeft=$trayLeft"
    }
    $passed.Add('task buttons and tray content reflow around the injected column')

    $foreground=[TaskbarInjectedNative]::GetForegroundWindow()
    $switchClock=[Diagnostics.Stopwatch]::StartNew()
    $foregroundPid=0
    [void][TaskbarInjectedNative]::GetWindowThreadProcessId($foreground,[ref]$foregroundPid)
    $foregroundProcess=Get-Process -Id $foregroundPid -ErrorAction SilentlyContinue
    $locked=$foregroundProcess -and $foregroundProcess.ProcessName -eq 'LockApp'
    if ($locked) {
        $feed=[TaskbarInjectedNative]::FindClassWindow('MemoryMonitor.TaskbarFeed.3')
        if ($feed -eq [IntPtr]::Zero) { throw 'Taskbar feed window is unavailable' }
        $switchClock.Restart()
        [void][TaskbarInjectedNative]::PostMessage($feed,0x8020,[IntPtr]106,[IntPtr]::Zero)
    } else {
        $cursor=[Windows.Forms.Cursor]::Position
        [TaskbarInjectedNative]::RightClick([int]($rect.Left+$rect.Width/2),[int]($rect.Top+$rect.Height/2))
        $floatItem=Wait-For {
            Find-Uia ([Windows.Automation.AutomationElement]::RootElement) 'AutomationIdProperty' 'MemoryMonitorFloat'
        } 5 'native taskbar menu'
        $aboutItem=Find-Uia ([Windows.Automation.AutomationElement]::RootElement) 'AutomationIdProperty' 'MemoryMonitorAbout'
        if (-not $aboutItem -or $aboutItem.Current.Name -ne '关于') { throw 'Taskbar menu is missing the About item' }
        if (Find-Uia ([Windows.Automation.AutomationElement]::RootElement) 'AutomationIdProperty' 'MemoryMonitorHelp') {
            throw 'Taskbar menu still exposes the usage instructions item'
        }
        $pattern=$null
        if (-not $floatItem.TryGetCurrentPattern([Windows.Automation.InvokePattern]::Pattern,[ref]$pattern)) {
            throw 'Taskbar menu item does not support Invoke'
        }
        $switchClock.Restart()
        ([Windows.Automation.InvokePattern]$pattern).Invoke()
        [Windows.Forms.Cursor]::Position=$cursor
    }
    $floating=Wait-For { [TaskbarInjectedNative]::FindProcessWindow([uint32]$viewer.Id,'MemoryMonitorWindow',$true) } 3 'floating window appears immediately after switching'
    $switchClock.Stop()
    if ($switchClock.ElapsedMilliseconds -ge 1000) { throw "Switch to floating window took $($switchClock.ElapsedMilliseconds) ms" }
    [void](Wait-For { -not (Find-Panel) } 12 'taskbar panel removal')
    [void](Wait-For { -not (Explorer-Dll) } 12 'DLL unload after switching to floating window')
    if ($locked) {
        $passed.Add('lock-screen-safe command channel switches back and unloads the Explorer DLL')
    } else {
        $passed.Add('native taskbar menu switches back and unloads the Explorer DLL')
    }

    $switchClock.Restart()
    [void][TaskbarInjectedNative]::PostMessage($floating,0x0111,[IntPtr]106,[IntPtr]::Zero)
    [void](Wait-For { -not [TaskbarInjectedNative]::FindProcessWindow([uint32]$viewer.Id,'MemoryMonitorWindow',$true) } 8 'floating window hides after taskbar acknowledgement')
    $switchClock.Stop()
    if ($switchClock.ElapsedMilliseconds -ge 1000) { throw "Switch to taskbar took $($switchClock.ElapsedMilliseconds) ms to hide the floating window" }
    $panel=Wait-For { Find-Panel } 12 'taskbar panel after re-enable'
    [void](Wait-For { Explorer-Dll } 5 'DLL reload after re-enable')
    $passed.Add('re-enabling taskbar mode reloads and reinserts the panel')

    $floating=[TaskbarInjectedNative]::FindProcessWindow([uint32]$viewer.Id,'MemoryMonitorWindow',$false)
    if ($floating -ne [IntPtr]::Zero) { [void][TaskbarInjectedNative]::PostMessage($floating,0x0010,[IntPtr]::Zero,[IntPtr]::Zero) }
    if (-not $viewer.WaitForExit(20000)) { throw 'Viewer did not exit cleanly' }
    [void](Wait-For { -not (Find-Panel) } 8 'panel cleanup after exit')
    [void](Wait-For { -not (Explorer-Dll) } 8 'DLL unload after exit')
    $passed.Add('exit removes the XAML column and unloads the DLL')

    $crashViewer=Start-Process -FilePath $localExe -ArgumentList ("--data-dir `"$data`"") -PassThru
    [void](Wait-For { Find-Panel } 12 'panel before viewer crash')
    [void](Wait-For { Explorer-Dll } 5 'DLL before viewer crash')
    Stop-Process -Id $crashViewer.Id -Force
    [void]$crashViewer.WaitForExit(5000)
    [void](Wait-For { -not (Find-Panel) } 12 'panel cleanup after viewer crash')
    [void](Wait-For { -not (Explorer-Dll) } 12 'DLL self-unload after viewer crash')
    $passed.Add('orphaned injection removes its XAML column and self-unloads')
    $crashViewer.Dispose()
    $crashViewer=$null

    $report=[PSCustomObject]@{
        Passed=$true
        Checks=$passed
        ExplorerPid=$explorerPid
        MenuPointerTested=(-not $locked)
        Platform=[Environment]::OSVersion.Version.ToString()
    }
    $json=$report|ConvertTo-Json -Depth 5
    if ($ResultPath) { [IO.File]::WriteAllText($ResultPath,$json,[Text.UTF8Encoding]::new($false)) }
    $json
} catch {
    $log=Join-Path $data 'viewer.log'
    if (Test-Path -LiteralPath $log) {
        Write-Host ("Diagnostic log from {0}:" -f $data)
        Get-Content -LiteralPath $log -Tail 30 | Write-Host
    }
    throw
} finally {
    if ($crashViewer) {
        $crashViewer.Refresh()
        if (-not $crashViewer.HasExited) { Stop-Process -Id $crashViewer.Id -Force }
        $crashViewer.Dispose()
    }
    if ($viewer) {
        $viewer.Refresh()
        if (-not $viewer.HasExited) {
            $window=[TaskbarInjectedNative]::FindProcessWindow([uint32]$viewer.Id,'MemoryMonitorWindow',$false)
            if ($window -ne [IntPtr]::Zero) { [void][TaskbarInjectedNative]::PostMessage($window,0x0010,[IntPtr]::Zero,[IntPtr]::Zero) }
            if (-not $viewer.WaitForExit(12000)) { Stop-Process -Id $viewer.Id -Force }
        }
        $viewer.Dispose()
    }
    if (Test-Path -LiteralPath $directory) { [IO.Directory]::Delete($directory,$true) }
}
