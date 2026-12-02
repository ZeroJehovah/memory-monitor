param(
    [Parameter(Mandatory=$true)][string]$Exe,
    [string]$ResultPath
)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class TaskbarOverlayTest {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls, IntPtr title);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd, StringBuilder text, int count);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr hwnd, StringBuilder text, int count);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out Rect rect);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr hwnd, uint command);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint x, uint y, uint data, UIntPtr extra);
    [DllImport("user32.dll")] public static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] public static extern bool MoveFileEx(string from, string to, uint flags);
}
'@
[void][TaskbarOverlayTest]::SetProcessDpiAwarenessContext([IntPtr](-4))

$directory=Join-Path ([IO.Path]::GetTempPath()) ('memory-monitor-taskbar-'+[Guid]::NewGuid().ToString('N'))
$data=Join-Path $directory 'data'
[void][IO.Directory]::CreateDirectory($data)
$localExe=Join-Path $directory 'MemoryMonitor.exe'
Copy-Item -LiteralPath $Exe -Destination $localExe
[IO.File]::WriteAllText((Join-Path $data 'window.ini'), "[window]`r`ntaskbar=1`r`n")
$viewer=$null
$passed=New-Object 'System.Collections.Generic.List[string]'

function Class-Of([IntPtr]$Window) {
    $text=New-Object Text.StringBuilder 128
    [void][TaskbarOverlayTest]::GetClassName($Window,$text,128)
    $text.ToString()
}
function Text-Of([IntPtr]$Window) {
    $text=New-Object Text.StringBuilder 640
    [void][TaskbarOverlayTest]::GetWindowText($Window,$text,640)
    $text.ToString()
}
function Rect-Of([IntPtr]$Window) {
    $rect=New-Object TaskbarOverlayTest+Rect
    if (-not [TaskbarOverlayTest]::GetWindowRect($Window,[ref]$rect)) { throw 'GetWindowRect failed' }
    $rect
}
function Find-ProcessWindow([string]$Class,[int]$ProcessId=0) {
    $script:found=[IntPtr]::Zero
    $callback=[TaskbarOverlayTest+EnumProc]{
        param($window,$lparam)
        if ($script:found -ne [IntPtr]::Zero) { return $false }
        if ((Class-Of $window) -ne $Class) { return $true }
        if ($ProcessId) {
            $pidValue=0
            [void][TaskbarOverlayTest]::GetWindowThreadProcessId($window,[ref]$pidValue)
            if ($pidValue -ne $ProcessId) { return $true }
        }
        $script:found=$window
        return $false
    }
    [void][TaskbarOverlayTest]::EnumWindows($callback,[IntPtr]::Zero)
    $script:found
}
function Find-VisibleMenu {
    $script:found=[IntPtr]::Zero
    $callback=[TaskbarOverlayTest+EnumProc]{
        param($window,$lparam)
        if ((Class-Of $window) -ne '#32768' -or -not [TaskbarOverlayTest]::IsWindowVisible($window)) { return $true }
        $pidValue=0
        [void][TaskbarOverlayTest]::GetWindowThreadProcessId($window,[ref]$pidValue)
        if ($pidValue -ne $viewer.Id) { return $true }
        $rect=Rect-Of $window
        if ($rect.Right -le $rect.Left -or $rect.Bottom -le $rect.Top) { return $true }
        $script:found=$window
        return $false
    }
    [void][TaskbarOverlayTest]::EnumWindows($callback,[IntPtr]::Zero)
    $script:found
}
function Wait-For([scriptblock]$Condition,[int]$Seconds=8,[string]$Message='condition') {
    $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        if (& $Condition) { return }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Timed out waiting for $Message"
}
function Click-At([int]$X,[int]$Y,[switch]$Right) {
    [void][TaskbarOverlayTest]::SetCursorPos($X,$Y)
    Start-Sleep -Milliseconds 80
    $down=if ($Right) { 8 } else { 2 }
    $up=if ($Right) { 16 } else { 4 }
    [TaskbarOverlayTest]::mouse_event($down,0,0,0,[UIntPtr]::Zero)
    [TaskbarOverlayTest]::mouse_event($up,0,0,0,[UIntPtr]::Zero)
}
function Open-Menu {
    $hit=Find-ProcessWindow 'MemoryMonitorTaskbarHitWindow' $viewer.Id
    if ($hit -eq [IntPtr]::Zero) { throw 'Taskbar hit target is missing' }
    if (-not [TaskbarOverlayTest]::IsWindowVisible($hit)) { throw 'Taskbar hit target is not visible' }
    $rect=Rect-Of $hit
    Click-At ([int](($rect.Left+$rect.Right)/2)) ([int](($rect.Top+$rect.Bottom)/2)) -Right
    Wait-For { (Find-VisibleMenu) -ne [IntPtr]::Zero } 3 'native taskbar menu'
    $menu=Find-VisibleMenu
    $menuPid=0
    [void][TaskbarOverlayTest]::GetWindowThreadProcessId($menu,[ref]$menuPid)
    if ($menuPid -ne $viewer.Id) { throw "Taskbar context menu belongs to PID $menuPid, not the viewer" }
    $menu
}
function Sample([int]$Sequence,[long]$Available,[long]$Total=8589934592) {
    $text="format=1`nsession=taskbar-test`nsequence=$Sequence`nsampled_at=100`ntotal_bytes=$Total`navailable_bytes=$Available`nwsl_version=2`n"
    $temporary=Join-Path $data 'next.tmp'
    $target=Join-Path $data 'wsl.snapshot'
    [IO.File]::WriteAllText($temporary,$text,(New-Object Text.UTF8Encoding($false)))
    if (-not [TaskbarOverlayTest]::MoveFileEx($temporary,$target,1)) { throw 'Atomic snapshot replacement failed' }
}

try {
    $viewer=Start-Process -FilePath $localExe -ArgumentList ('--data-dir "'+$data+'"') -PassThru
    Wait-For { Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id -ne [IntPtr]::Zero } 10 'native taskbar overlay'
    $overlay=Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id
    $hit=Find-ProcessWindow 'MemoryMonitorTaskbarHitWindow' $viewer.Id
    $main=Find-ProcessWindow 'MemoryMonitorWindow' $viewer.Id
    if ($hit -eq [IntPtr]::Zero -or $main -eq [IntPtr]::Zero) { throw 'Taskbar companion windows are missing' }
    if ([TaskbarOverlayTest]::IsWindowVisible($main)) { throw 'Floating window did not hide in taskbar mode' }
    $taskbar=[TaskbarOverlayTest]::FindWindow('Shell_TrayWnd',[IntPtr]::Zero)
    $notify=[TaskbarOverlayTest]::FindWindowEx($taskbar,[IntPtr]::Zero,'TrayNotifyWnd',$null)
    if ([TaskbarOverlayTest]::GetWindow($overlay,4) -ne $taskbar) { throw 'Overlay is not owned by the primary taskbar' }
    $rect=Rect-Of $overlay
    $notifyRect=Rect-Of $notify
    $dpi=[TaskbarOverlayTest]::GetDpiForWindow($taskbar)
    if ($rect.Right -ne $notifyRect.Left) { throw 'Overlay does not end at the notification area' }
    if (($rect.Right-$rect.Left) -ne [Math]::Round(150*$dpi/96)) { throw 'Overlay width does not match 150 logical pixels' }
    Wait-For { (Text-Of (Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id)) -match 'Windows: +[0-9]+\.[0-9]/[0-9]+\.[0-9]G +[0-9]+\.[0-9]% \| WSL: +-/ +- +-' } 5 'initial Windows row'
    $passed.Add('native overlay placement, ownership, transparency mode and hidden floating window')

    Sample 1 2147483648
    Start-Sleep -Seconds 2
    Sample 2 0
    Wait-For { (Text-Of (Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id)) -match 'WSL: +8\.0/ +8\.0G +100\.0%' } 4 'live WSL row'
    $overlay=Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id
    $rect=Rect-Of $overlay
    $bitmap=New-Object Drawing.Bitmap(($rect.Right-$rect.Left),($rect.Bottom-$rect.Top))
    $graphics=[Drawing.Graphics]::FromImage($bitmap)
    $debugImage=Join-Path ([IO.Path]::GetTempPath()) 'memory-monitor-taskbar-high.png'
    try {
        $graphics.CopyFromScreen($rect.Left,$rect.Top,0,0,$bitmap.Size)
        $red=0
        for ($y=[int]($bitmap.Height/2);$y -lt $bitmap.Height;$y++) {
            for ($x=0;$x -lt $bitmap.Width;$x++) {
                $pixel=$bitmap.GetPixel($x,$y)
                if ([Math]::Abs($pixel.R-219) -lt 20 -and [Math]::Abs($pixel.G-64) -lt 20 -and [Math]::Abs($pixel.B-64) -lt 20) { $red++ }
            }
        }
        if ($red -lt 20) {
            $bitmap.Save($debugImage,[Drawing.Imaging.ImageFormat]::Png)
            throw "High-usage WSL row did not render in red: $red pixels, image $debugImage"
        }
    } finally { $graphics.Dispose(); $bitmap.Dispose() }
    $passed.Add('live Windows/WSL rows and high-usage red rendering')

    Sample 3 6442450944000 8589934592000
    Wait-For { (Text-Of (Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id)) -match 'WSL: +2000\.0/8000\.0G +25\.0%' } 4 'wide capacity row'
    $wideRect=Rect-Of (Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id)
    if (($wideRect.Right-$wideRect.Left) -ne [Math]::Round(150*$dpi/96)) { throw 'Wide values expanded beyond the fixed taskbar slot' }
    $passed.Add('wide capacities shrink inside the fixed 150-logical-pixel slot')

    $menu=Open-Menu
    [TaskbarOverlayTest]::keybd_event(27,0,0,[UIntPtr]::Zero)
    [TaskbarOverlayTest]::keybd_event(27,0,2,[UIntPtr]::Zero)
    Wait-For { (Find-VisibleMenu) -eq [IntPtr]::Zero } 3 'Escape to close taskbar menu'
    $passed.Add('native taskbar menu opens and closes with Escape')

    $menu=Open-Menu
    $menuRect=Rect-Of $menu
    Click-At ([int](($menuRect.Left+$menuRect.Right)/2)) ($menuRect.Top+14)
    Wait-For { (Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id) -eq [IntPtr]::Zero } 3 'overlay release'
    $main=Find-ProcessWindow 'MemoryMonitorWindow' $viewer.Id
    Wait-For { [TaskbarOverlayTest]::IsWindowVisible($main) } 3 'floating window restore'
    if ((Get-Content (Join-Path $data 'window.ini') -Raw) -notmatch 'taskbar=0') { throw 'Taskbar mode was not persisted off' }
    $passed.Add('menu switches back to the floating window and persists the mode')

    [void][TaskbarOverlayTest]::SendMessage($main,0x111,[IntPtr]106,[IntPtr]::Zero)
    Wait-For { Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id -ne [IntPtr]::Zero } 3 'taskbar mode restore'
    Wait-For { -not [TaskbarOverlayTest]::IsWindowVisible((Find-ProcessWindow 'MemoryMonitorWindow' $viewer.Id)) } 3 'floating window hide'
    $passed.Add('floating-menu command restores taskbar mode')

    [void][TaskbarOverlayTest]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)
    if (-not $viewer.WaitForExit(8000) -or $viewer.ExitCode -ne 0) { throw 'Viewer did not exit cleanly' }
    if (Test-Path (Join-Path $data 'viewer.lease')) { throw 'Lease left behind after exit' }
    if ((Find-ProcessWindow 'MemoryMonitorTaskbarWindow' $viewer.Id) -ne [IntPtr]::Zero) { throw 'Taskbar overlay left after exit' }
    $passed.Add('clean exit removes both taskbar windows and the lease')

    $report=[PSCustomObject]@{Passed=$true;Checks=$passed;Platform=[Environment]::OSVersion.Version.ToString()}
    $json=$report|ConvertTo-Json -Depth 5
    if ($ResultPath) { [IO.File]::WriteAllText($ResultPath,$json,(New-Object Text.UTF8Encoding($false))) }
    $json
} finally {
    if ($viewer) {
        $viewer.Refresh()
        if (-not $viewer.HasExited) {
            [void]$viewer.CloseMainWindow()
            if (-not $viewer.WaitForExit(3000)) {
                $viewer.Kill()
                [void]$viewer.WaitForExit(5000)
            }
        }
        $viewer.Dispose()
    }
    Start-Sleep -Milliseconds 200
    if (Test-Path $directory) { [IO.Directory]::Delete($directory,$true) }
}
