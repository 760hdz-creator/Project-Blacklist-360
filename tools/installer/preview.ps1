# Renders the installer window to a PNG (PrintWindow, works behind other windows), then closes it.
# usage: powershell -File tools\installer\preview.ps1 <out.png> [cropBottomPx]
param([string]$Out, [int]$CropBottom = 0)
Add-Type @"
using System; using System.Runtime.InteropServices;
public class PzWin {
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public struct RECT { public int L, T, R, B; }
}
"@
Add-Type -AssemblyName System.Drawing
[PzWin]::SetProcessDPIAware() | Out-Null
$p = Start-Process (Join-Path $PSScriptRoot "TCSCC_Setup.exe") -PassThru
Start-Sleep -Seconds 3
$p.Refresh()
$r = New-Object PzWin+RECT
[PzWin]::GetClientRect($p.MainWindowHandle, [ref]$r) | Out-Null
$bmp = New-Object System.Drawing.Bitmap $r.R, $r.B
$g = [System.Drawing.Graphics]::FromImage($bmp)
$dc = $g.GetHdc(); [PzWin]::PrintWindow($p.MainWindowHandle, $dc, 3) | Out-Null; $g.ReleaseHdc($dc)
if ($CropBottom -gt 0) {
  $bmp = $bmp.Clone((New-Object System.Drawing.Rectangle 0, ($r.B - $CropBottom), $r.R, $CropBottom), $bmp.PixelFormat)
}
$bmp.Save($Out)
Stop-Process -Id $p.Id
