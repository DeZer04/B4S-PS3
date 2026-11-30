# Boot the disc-layout game in RPCS3 and push its window behind the user's windows.
param([string]$Eboot = 'F:\basara_work\ps3\disc\BLJM61248\PS3_GAME\USRDIR\EBOOT.BIN')

Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class W3 {
  public delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
}
"@
$p = Start-Process -FilePath 'F:\basara_work\ps3\rpcs3\rpcs3.exe' -ArgumentList "--no-gui `"$Eboot`"" -WorkingDirectory 'F:\basara_work\ps3\rpcs3' -PassThru
"pid $($p.Id) started $(Get-Date -Format HH:mm:ss)"
for ($i = 0; $i -lt 120; $i++) {
    Start-Sleep -Milliseconds 500
    $script:h = [IntPtr]::Zero
    [W3]::EnumWindows({ param($w, $x) $sb = New-Object System.Text.StringBuilder 512; [void][W3]::GetWindowText($w, $sb, 512); if ($sb.ToString() -match 'BLJM61248|FPS:') { $script:h = $w }; $true }, [IntPtr]::Zero) | Out-Null
    if ($script:h -ne [IntPtr]::Zero) {
        # HWND_BOTTOM, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
        [void][W3]::SetWindowPos($script:h, [IntPtr]1, 0, 0, 0, 0, 0x0013)
        "window sent to back after $([math]::Round($i / 2, 1)) s"
        break
    }
}
