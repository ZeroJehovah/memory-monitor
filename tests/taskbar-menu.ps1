# Interactive Windows test: uses real pointer/keyboard input and its own outside-click window.
$ErrorActionPreference='Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,WindowsBase,System.Drawing,System.Windows.Forms
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.Drawing;
using System.Runtime.InteropServices;
public class MenuProbe {
 [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr c);
 [DllImport("user32.dll")] public static extern bool GetCursorPos(out Point p);
 [DllImport("user32.dll")] public static extern bool SetCursorPos(int x,int y);
 [DllImport("user32.dll")] public static extern void mouse_event(uint f,uint x,uint y,uint d,UIntPtr e);
 [DllImport("user32.dll")] public static extern void keybd_event(byte key,byte scan,uint flags,UIntPtr extra);
 [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(Point p);
 [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h,uint f);
 [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h,System.Text.StringBuilder s,int n);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c,IntPtr n);
 [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
}
'@
[void][MenuProbe]::SetThreadDpiAwarenessContext([IntPtr](-4))
$aType=[System.Windows.Automation.AutomationElement]
$tray=[MenuProbe]::FindWindow('Shell_TrayWnd',[IntPtr]::Zero)
$a=$aType::FromHandle($tray)
function Named($base,[string]$id){
 $cond=New-Object System.Windows.Automation.PropertyCondition($aType::AutomationIdProperty,$id)
 $base.FindFirst([System.Windows.Automation.TreeScope]::Descendants,$cond)
}
function ClassOf($h){
 $buf=New-Object Text.StringBuilder 128;[void][MenuProbe]::GetClassName($h,$buf,128);$buf.ToString()
}
function WindowAt($x,$y){
 $pt=[Drawing.Point]::new($x,$y)
 [MenuProbe]::GetAncestor([MenuProbe]::WindowFromPoint($pt),2)
}
function ClickAt($x,$y,$right){
 [void][MenuProbe]::SetCursorPos($x,$y);Start-Sleep -Milliseconds 70
 if ($right) {$d=8;$u=16}else{$d=2;$u=4}
 [MenuProbe]::mouse_event($d,0,0,0,[UIntPtr]::Zero);[MenuProbe]::mouse_event($u,0,0,0,[UIntPtr]::Zero)
}
function Wait-UI([int]$milliseconds) {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        [Windows.Forms.Application]::DoEvents()
        Start-Sleep -Milliseconds 30
    } while ($timer.ElapsedMilliseconds -lt $milliseconds)
}
function Find-MenuItem {
    $id='MemoryMonitorFloat'
    $item=Named $a $id
    if ($item -and !$item.Current.IsOffscreen) { return $item }
    # XAML may also expose the open menu as a separate Explorer popup.
    $filter=New-Object System.Windows.Automation.PropertyCondition($aType::ProcessIdProperty,$a.Current.ProcessId)
    foreach ($window in $aType::RootElement.FindAll([System.Windows.Automation.TreeScope]::Children,$filter)) {
        if ($window.Current.NativeWindowHandle -eq $a.Current.NativeWindowHandle) { continue }
        $item=Named $window $id
        if ($item -and !$item.Current.IsOffscreen) { return $item }
    }
}
function Wait-Menu([bool]$open) {
    for ($i=0;$i -lt 12;$i++) {
        Wait-UI 100
        if ([bool](Find-MenuItem) -eq $open) { return }
    }
    throw "Menu visibility did not become $open"
}
$panel=Named $a 'MemoryMonitorPanel'
if (!$panel -or $panel.Current.IsOffscreen) { throw 'Enable the taskbar panel before testing' }
$bounds=$panel.Current.BoundingRectangle
$x=[int]($bounds.Left+$bounds.Width/2)
$y=[int]($bounds.Top+$bounds.Height/2)
if ((WindowAt $x $y) -ne $tray) { throw 'Unlock Windows and make the taskbar visible before testing' }
$previousCursor=[Drawing.Point]::new(0,0)
[void][MenuProbe]::GetCursorPos([ref]$previousCursor)
$previousWindow=[MenuProbe]::GetForegroundWindow()
$form=New-Object Windows.Forms.Form
$form.Text='Memory Monitor menu test'
$form.TopMost=$true  # Keep the outside-click target visible when the taskbar takes focus.
$form.StartPosition='Manual'
$form.Bounds=[Drawing.Rectangle]::new([int]$bounds.Left-360,[int]$bounds.Top-250,220,150)
try {
    $form.Show()
    $form.Activate()
    Wait-UI 300
    for ($i=0;$i -lt 6;$i++) {
        if ((WindowAt $x $y) -ne $tray) { throw 'Another window covers the test target' }
        ClickAt $x $y $true
        Wait-Menu $true
        if ($i -eq 2) { Wait-UI 4200 }  # Cross multiple display/heartbeat updates.
        if ($i % 2 -eq 0) {
            $outsideX=$form.Left+70
            $outsideY=$form.Top+90
            $under=WindowAt $outsideX $outsideY
            if ($under -ne $form.Handle -and (ClassOf $under) -notmatch 'Popup|CoreWindow|Xaml') {
                # A foreground application can cover the form. A left click on
                # the monitor panel below its flyout is also a safe outside click.
                $outsideX = [int]($bounds.Left + 2)
                $outsideY = [int]($bounds.Bottom - 2)
                if ((WindowAt $outsideX $outsideY) -ne $tray) { throw 'Neither outside-click target is visible' }
            }
            ClickAt $outsideX $outsideY $false
        } else {
            [MenuProbe]::keybd_event(27,0,0,[UIntPtr]::Zero)
            [MenuProbe]::keybd_event(27,0,2,[UIntPtr]::Zero)
        }
        Wait-Menu $false
    }
    'Taskbar menu dismissed three times by outside click and three times by Escape.'
} finally {
    $form.Close()
    $form.Dispose()
    [void][MenuProbe]::SetCursorPos($previousCursor.X,$previousCursor.Y)
    [void][MenuProbe]::SetForegroundWindow($previousWindow)
}
