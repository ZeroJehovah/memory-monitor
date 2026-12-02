# Run with a live taskbar viewer, after enabling its Windhawk module.
param([switch]$RequireOverflow)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,WindowsBase,System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class TaskbarLayoutNative {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindow(string cls, IntPtr title);
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left,Top,Right,Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h,out Rect r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h,IntPtr dc,uint flags);
    [DllImport("user32.dll")]
    public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
}
'@
[void][TaskbarLayoutNative]::SetProcessDpiAwarenessContext([IntPtr](-4))
$hwnd = [TaskbarLayoutNative]::FindWindow('Shell_TrayWnd', [IntPtr]::Zero)
$root = [System.Windows.Automation.AutomationElement]::FromHandle($hwnd)
$items = $root.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                       [System.Windows.Automation.Condition]::TrueCondition)
function Find-Visible([string]$automationId) {
    $items | Where-Object {
        $_.Current.AutomationId -eq $automationId -and !$_.Current.IsOffscreen -and
        $_.Current.BoundingRectangle.Width -gt 0
    } | Sort-Object { $_.Current.BoundingRectangle.Left } | Select-Object -First 1
}
$panel = Find-Visible 'MemoryMonitorPanel'
$tray = Find-Visible 'SystemTrayIcon'
$overflow = Find-Visible 'OverflowButton'
if (!$panel -or !$tray) { throw 'The taskbar monitor or notification area is missing' }
$bounds = $panel.Current.BoundingRectangle
$columns = $null
$firstRowBounds = $null
foreach ($rowId in 'WinRow','WslRow') {
    $row = Find-Visible $rowId
    if (!$row -or !$row.Current.Name.Trim() -or !$bounds.Contains($row.Current.BoundingRectangle)) {
        throw "Missing or clipped row: $rowId"
    }
    $line = $row.Current.Name
    if ($line -cnotmatch '^(?: *[0-9]+\.[0-9]/ *[0-9]+\.[0-9]G +[0-9]+\.[0-9]%| *-/ +- +-)$') {
        throw "Unexpected taskbar separators or spacing in $rowId"
    }
    $rect = $row.Current.BoundingRectangle
    if ($firstRowBounds -and ($firstRowBounds.Left -ne $rect.Left -or $firstRowBounds.Right -ne $rect.Right)) {
        throw 'The two text rows must start and end at the same coordinates'
    }
    $firstRowBounds = $rect
    if ($line.Contains('.')) {
        $dots = ([regex]::Matches($line, '\.').Index) -join ','
        if ($null -ne $columns -and $columns -ne $dots) { throw 'Decimal points are not in shared columns' }
        $columns = $dots
    }
    # The font is monospaced. UIA rounds each transformed edge to physical pixels.
    $digitWidth = $row.Current.BoundingRectangle.Width / $line.Length
    $rightGap = $bounds.Right - $row.Current.BoundingRectangle.Right
    if ([Math]::Abs($digitWidth - $rightGap) -gt 2) {
        throw "Expected one digit of padding after $rowId"
    }
}
# Compare each symbol against digit ink in the captured taskbar. The right
# padding supplies a background sample for each scanline on the textured tray.
$trayRect=New-Object TaskbarLayoutNative+Rect
if (-not [TaskbarLayoutNative]::GetWindowRect($hwnd,[ref]$trayRect)) { throw 'Missing taskbar rectangle' }
$image=New-Object Drawing.Bitmap(($trayRect.Right-$trayRect.Left),($trayRect.Bottom-$trayRect.Top))
$graphics=[Drawing.Graphics]::FromImage($image)
try {
    $dc=$graphics.GetHdc()
    try { if (-not [TaskbarLayoutNative]::PrintWindow($hwnd,$dc,2)) { throw 'Taskbar capture failed' } }
    finally { $graphics.ReleaseHdc($dc) }
    foreach ($rowId in 'WinRow','WslRow') {
        $row=Find-Visible $rowId
        $line=$row.Current.Name
        if (!$line.EndsWith('%')) { continue }
        $used=$row.FindFirst([System.Windows.Automation.TreeScope]::Children,
            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'Used')))
        $rest=$row.FindFirst([System.Windows.Automation.TreeScope]::Children,
            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::AutomationIdProperty,'Rest')))
        if (!$used -or !$rest) { throw "$rowId has no numeric text" }
        $r=$row.Current.BoundingRectangle
        $u=$used.Current.BoundingRectangle
        $t=$rest.Current.BoundingRectangle
        $band=@{}
        foreach ($part in 'digits','icon','slash','percent') {
            $left,$right=switch ($part) {
                digits  { $u.Left; $u.Right }
                icon    { $bounds.Left; $u.Left }
                slash   { $u.Right; $t.Left }
                percent { $t.Right; $r.Right }
            }
            $ys=@(for ($y=[int]$r.Top-2;$y -lt [int]$r.Bottom+2;$y++) {
                $localY=$y-$trayRect.Top
                $bg=$image.GetPixel(([int]$bounds.Right-2-$trayRect.Left),$localY)
                for ($x=[int]$left;$x -lt [int]$right;$x++) {
                    $p=$image.GetPixel(($x-$trayRect.Left),$localY)
                    if ([Math]::Abs($p.R-$bg.R) -gt 32 -or [Math]::Abs($p.G-$bg.G) -gt 32 -or
                        [Math]::Abs($p.B-$bg.B) -gt 32) { $y; break }
                }
            })
            if (!$ys.Count) { throw "$rowId $part has no visible pixels" }
            $band[$part]="$($ys[0])..$($ys[-1])"
            if ($band[$part] -ne $band['digits']) {
                throw "$rowId $part spans $($band[$part]), digits span $($band['digits'])"
            }
        }
    }
} finally { $graphics.Dispose(); $image.Dispose() }
if ($RequireOverflow -and !$overflow) { throw 'Open more windows until the taskbar overflows' }
if ($tray.Current.BoundingRectangle.Left -lt $bounds.Right) { throw 'Notification area overlaps the panel' }
$buttons = @($items | Where-Object {
    $_.Current.ClassName -eq 'Taskbar.TaskListButtonAutomationPeer' -and !$_.Current.IsOffscreen
})
if ($overflow) { $buttons += $overflow }
foreach ($button in $buttons) {
    if ($button.Current.BoundingRectangle.Right -gt $bounds.Left) { throw 'App area overlaps the panel' }
}
Write-Output "Both rows fit between the app buttons and notification area. Overflow: $([bool]$overflow)"
