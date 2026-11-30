# Post a key release for every key the PS3 pad config uses, to clear keys stuck "down".
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class W8 {
  public delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
}
"@
$script:h = [IntPtr]::Zero
[W8]::EnumWindows({ param($w, $x) $sb = New-Object System.Text.StringBuilder 512; [void][W8]::GetWindowText($w, $sb, 512); if ($sb.ToString() -match 'BLJM61248') { $script:h = $w }; $true }, [IntPtr]::Zero) | Out-Null
foreach ($code in @(0x0D, 0x25, 0x26, 0x27, 0x28, 0x2D, 0x2E, 0x24, 0x23, 0x21, 0x22) + (0x70..0x78)) {
    $scan = [W8]::MapVirtualKey($code, 0)
    $ext = if ($code -in 0x21..0x28 + 0x2D + 0x2E) { 1 -shl 24 } else { 0 }
    $up = [IntPtr]([int64](1 -bor ($scan -shl 16) -bor $ext -bor (1 -shl 30)) -bor 0x80000000L)
    [void][W8]::PostMessage($script:h, 0x101, [IntPtr]$code, $up)
}
"released"
