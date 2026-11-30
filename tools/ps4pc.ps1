# Drive the PS4 PC port (basara_pc.exe) for comparison runs, through its BB_PAD_FILE scripted input.
#   ps4pc.ps1 -Boot                      start it (window pushed behind the user's windows)
#   ps4pc.ps1 -Press circle -Ms 300      hold pad tokens for Ms, then release
#   ps4pc.ps1 -Shot file.png             capture the game window
param([switch]$Boot, [string[]]$Press = @(), [int]$Ms = 300, [int]$After = 0, [string]$Shot = '')

$W = 'F:\basara_work\ps3\ps4cmp'
$Pad = "$W\pad.txt"
$Release = 'F:\basara_work\Basara4_PC_release_v2.1.2\Basara4_Sumeragi_PC_v2.1.2'
$B4S = 'F:\basara_work\B4S-Android'

Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Text; using System.Runtime.InteropServices;
public static class P4 {
  public delegate bool EnumProc(IntPtr h, IntPtr p);
  [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr p);
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint flags);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  public static IntPtr Find(uint pid) {
    IntPtr found = IntPtr.Zero;
    EnumWindows((h, p) => { uint q; GetWindowThreadProcessId(h, out q); if (q == pid && IsWindowVisible(h)) found = h; return true; }, IntPtr.Zero);
    return found;
  }
}
"@

if ($Boot) {
    Set-Content -Path $Pad -Value '' -NoNewline
    $env:BB_PAD_FILE = $Pad
    $args = @("$B4S\build\out\boot-linked.bin", '--import-names', "$B4S\build\out\import_names.txt",
              '--content-profile', "$B4S\tools\phone\content-nodlc.bin", '--app0', 'F:\PS4\CUSA01159\uroot',
              '--user', "$B4S\build\user")
    $p = Start-Process -FilePath "$Release\basara_pc.exe" -ArgumentList $args -WorkingDirectory $W -PassThru `
        -RedirectStandardOutput "$W\run.log" -RedirectStandardError "$W\run.err"
    "pid $($p.Id)"
    for ($i = 0; $i -lt 120; $i++) {
        Start-Sleep -Milliseconds 500
        $h = [P4]::Find([uint32]$p.Id)
        if ($h -ne [IntPtr]::Zero) { [void][P4]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x0013); "window after $($i / 2) s"; break }
    }
    return
}

if ($Press.Count) {
    Set-Content -Path $Pad -Value ($Press -join ' ') -NoNewline
    Start-Sleep -Milliseconds $Ms
    Set-Content -Path $Pad -Value '' -NoNewline
}
if ($After) { Start-Sleep -Milliseconds $After }
if ($Shot) {
    $proc = Get-Process basara_pc -ErrorAction Stop | Select-Object -First 1
    $h = [P4]::Find([uint32]$proc.Id)
    $r = New-Object P4+RECT
    [void][P4]::GetClientRect($h, [ref]$r)
    $bmp = New-Object System.Drawing.Bitmap ([Math]::Max(1, $r.R)), ([Math]::Max(1, $r.B))
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    [void][P4]::PrintWindow($h, $hdc, 3)
    $g.ReleaseHdc($hdc)
    # Half size keeps the images small.
    $half = New-Object System.Drawing.Bitmap $bmp, ([int]($r.R / 2)), ([int]($r.B / 2))
    $half.Save($Shot)
    "shot $Shot ($($r.R)x$($r.B))"
}
