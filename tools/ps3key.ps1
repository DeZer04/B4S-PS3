# Drive the RPCS3 game window without taking the user's keyboard: post key events to it, and
# optionally capture it to a PNG.
#   ps3key.ps1 -Keys C,C,Return -HoldMs 120 -GapMs 800 -Shot F:\...\x.png
param([string[]]$Keys = @(), [int]$HoldMs = 120, [int]$GapMs = 800, [string]$Shot = '')

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class Win {
    public delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] public static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint ms, out IntPtr res);
    public static void Send(IntPtr h, uint msg, IntPtr w, IntPtr l) { IntPtr r; SendMessageTimeout(h, msg, w, l, 2, 1000, out r); }
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
}
"@

$pids = @(Get-Process rpcs3 -ErrorAction Stop | ForEach-Object Id)
$script:game = [IntPtr]::Zero
$script:title = ''
[Win]::EnumWindows({
    param($h, $p)
    $procId = 0
    [void][Win]::GetWindowThreadProcessId($h, [ref]$procId)
    if ($pids -contains $procId -and [Win]::IsWindowVisible($h)) {
        $sb = New-Object System.Text.StringBuilder 512
        [void][Win]::GetWindowText($h, $sb, 512)
        $t = $sb.ToString()
        if ($t -match 'FPS|BLJM61248|NPJB61248') { $script:game = $h; $script:title = $t }
    }
    return $true
}, [IntPtr]::Zero) | Out-Null
if ($script:game -eq [IntPtr]::Zero) { throw 'no RPCS3 game window' }
"window: $script:title"

$vk = @{ Return = 0x0D; Space = 0x20; Back = 0x08; Esc = 0x1B; Left = 0x25; Up = 0x26; Right = 0x27; Down = 0x28;
         F12 = 0x7B; Ins = 0x2D; Del = 0x2E; End = 0x23; Home = 0x24; PgUp = 0x21; PgDn = 0x22;
         F1 = 0x70; F2 = 0x71; F3 = 0x72; F4 = 0x73; F5 = 0x74; F6 = 0x75; F7 = 0x76; F8 = 0x77; F9 = 0x78 }
# Pad names for config\input_configs\global\Default.yml (letters don't reach RPCS3 through posted messages).
$pad = @{ Cross = 'Ins'; Circle = 'Del'; Square = 'Home'; Triangle = 'End'; L1 = 'PgUp'; R1 = 'PgDn'; L2 = 'F5'; R2 = 'F6';
          L3 = 'F7'; R3 = 'F8'; Select = 'F9'; Start = 'Return'; LsLeft = 'F1'; LsDown = 'F2'; LsRight = 'F3'; LsUp = 'F4' }
$Keys = @($Keys | ForEach-Object { if ($pad.ContainsKey($_)) { $pad[$_] } else { $_ } })
foreach ($k in $Keys) {
    $code = if ($vk.ContainsKey($k)) { $vk[$k] } elseif ($k.Length -eq 1) { [int][char]$k.ToUpper() } else { throw "key $k" }
    $scan = [Win]::MapVirtualKey($code, 0)
    $ext = if ($code -in 0x21..0x28 + 0x2D + 0x2E) { 1 -shl 24 } else { 0 }
    $down = [IntPtr](1 -bor ($scan -shl 16) -bor $ext)
    $up = [IntPtr]([int64](1 -bor ($scan -shl 16) -bor $ext -bor (1 -shl 30)) -bor 0x80000000L)
    # A release first, in case an earlier one got lost (Qt then flags the press as a repeat).
    [Win]::Send($script:game, 0x101, [IntPtr]$code, $up)
    Start-Sleep -Milliseconds 50
    [Win]::Send($script:game, 0x100, [IntPtr]$code, $down)
    Start-Sleep -Milliseconds $HoldMs
    [Win]::Send($script:game, 0x101, [IntPtr]$code, $up)
    Start-Sleep -Milliseconds $GapMs
}

if ($Shot) {
    $r = New-Object Win+RECT
    [void][Win]::GetClientRect($script:game, [ref]$r)
    $bmp = New-Object System.Drawing.Bitmap ([Math]::Max(1, $r.R)), ([Math]::Max(1, $r.B))
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    # PW_CLIENTONLY | PW_RENDERFULLCONTENT
    [void][Win]::PrintWindow($script:game, $hdc, 3)
    $g.ReleaseHdc($hdc)
    $bmp.Save($Shot)
    "shot: $Shot ($($r.R)x$($r.B))"
}
