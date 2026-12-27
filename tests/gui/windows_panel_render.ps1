#requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ExePath,
    [Parameter(Mandatory)][string]$CaptureDirectory
)

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/windows_ui_smoke.ps1" -ExePath $ExePath

Add-Type -AssemblyName System.Drawing.Common
$drawingReferences = @('System.Drawing.Common', 'System.Drawing.Primitives') +
    @(Get-ChildItem $PSHOME -Filter 'System.Private.Windows.*.dll' | ForEach-Object FullName)
Add-Type -ReferencedAssemblies $drawingReferences @'
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;
public static class PanelPixels {
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr hwnd, IntPtr rect, IntPtr region, uint flags);
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr hwnd, ref POINT point);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hwnd, out RECT rect);
    public static void Capture(IntPtr hwnd, string path) {
        RECT r;
        GetClientRect(hwnd, out r);
        var p = new POINT();
        ClientToScreen(hwnd, ref p);
        using (var bitmap = new Bitmap(r.Right, r.Bottom)) {
            using (var g = Graphics.FromImage(bitmap)) {
                g.CopyFromScreen(p.X, p.Y, 0, 0, bitmap.Size);
            }
            int dark = 0, colored = 0;
            for (int y = 0; y < bitmap.Height; y++) {
                for (int x = 0; x < bitmap.Width; x++) {
                    var c = bitmap.GetPixel(x, y);
                    if (c.R < 160 && c.G < 160 && c.B < 160) dark++;
                    if (Math.Max(c.R, Math.Max(c.G, c.B)) - Math.Min(c.R, Math.Min(c.G, c.B)) > 40) colored++;
                }
            }
            if (dark < 300 || colored < 300) throw new Exception("Panel pixels missing: dark=" + dark + " colored=" + colored);
            if (!string.IsNullOrEmpty(path)) bitmap.Save(path, ImageFormat.Png);
        }
    }
}
'@

New-Item -ItemType Directory -Force $CaptureDirectory | Out-Null
$server = [MockHostServer]::new()
$activeSession = $null
try {
    $activeSession = Start-IsolatedPanel -Port $server.Port
    $hwnd = $activeSession.Hwnd
    [void][PanelPixels]::SetForegroundWindow($hwnd)
    Start-Sleep -Milliseconds 300
    foreach ($dpiValue in @(96, 144, 192)) {
        if (-not [WinGuiHarness]::SendDpiChanged($hwnd, $dpiValue, 3000)) { throw "DPI change failed: $dpiValue" }
        [void][WinGuiHarness]::MoveWindow($hwnd, 20, 20, (520 * $dpiValue / 96), (460 * $dpiValue / 96), $true)
        [void][PanelPixels]::RedrawWindow($hwnd, [IntPtr]::Zero, [IntPtr]::Zero, 0x101)
        Start-Sleep -Milliseconds 100
        [PanelPixels]::Capture($hwnd, (Join-Path $CaptureDirectory "panel-$dpiValue.png"))
    }
    [void][WinGuiHarness]::SendDpiChanged($hwnd, 96, 3000)
    [void][PanelPixels]::RedrawWindow($hwnd, [IntPtr]::Zero, [IntPtr]::Zero, 0x101)
    $before = [WinGuiHarness]::GetGuiResources($activeSession.Proc.Handle, 0)
    for ($i = 0; $i -lt 60; $i++) {
        $dpiValue = @(96, 144, 192)[$i % 3]
        [void][WinGuiHarness]::SendDpiChanged($hwnd, $dpiValue, 3000)
        [void][WinGuiHarness]::MoveWindow($hwnd, 20, 20, (500 + $i % 7), (400 + $i % 11), $true)
        [void][WinGuiHarness]::SendWheel($hwnd, $(if ($i % 2) { 120 } else { -120 }), 3000)
        [void][PanelPixels]::RedrawWindow($hwnd, [IntPtr]::Zero, [IntPtr]::Zero, 0x101)
        [PanelPixels]::Capture($hwnd, $null)
    }
    $after = [WinGuiHarness]::GetGuiResources($activeSession.Proc.Handle, 0)
    if ($after -ne $before) { throw "Panel GDI handle count changed: $before -> $after" }
    Write-Host "[PASS] Panel pixels: 96/144/192 DPI, 60 resize/scroll/repaint samples, GDI $before -> $after"
} finally {
    if ($activeSession) { Close-IsolatedPanel -Session $activeSession }
    $server.Dispose()
}
