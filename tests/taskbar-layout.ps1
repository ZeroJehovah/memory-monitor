# Run with a live taskbar viewer, after enabling its Windhawk module.
param([switch]$RequireOverflow)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes,WindowsBase
Add-Type @'
using System;
using System.Runtime.InteropServices;
public class TaskbarLayoutNative {
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindow(string cls, IntPtr title);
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
