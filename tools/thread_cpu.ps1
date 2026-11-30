# CPU use per named thread of a process over a window, grouped by name (RPCS3 names its
# threads "PPU[...] ...", "SPU[...] ...", "rsx::thread" and so on).
param([string]$Name = 'rpcs3', [int]$Seconds = 20, [int]$Top = 25)

Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class ThreadInfo {
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern IntPtr OpenThread(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll")]
    static extern bool CloseHandle(IntPtr h);
    [DllImport("kernel32.dll")]
    static extern int GetThreadDescription(IntPtr h, out IntPtr desc);
    [DllImport("kernel32.dll")]
    static extern IntPtr LocalFree(IntPtr p);
    [DllImport("kernel32.dll")]
    static extern bool GetThreadTimes(IntPtr h, out long create, out long exit, out long kernel, out long user);
    // QUERY_LIMITED_INFORMATION
    public static string Describe(uint id, out long cpu100ns) {
        cpu100ns = -1;
        IntPtr h = OpenThread(0x0800, false, id);
        if (h == IntPtr.Zero) return null;
        string name = "";
        IntPtr p;
        if (GetThreadDescription(h, out p) >= 0 && p != IntPtr.Zero) {
            name = Marshal.PtrToStringUni(p);
            LocalFree(p);
        }
        long c, e, k, u;
        if (GetThreadTimes(h, out c, out e, out k, out u)) cpu100ns = k + u;
        CloseHandle(h);
        return name;
    }
}
"@

function Snapshot($proc) {
    $map = @{}
    foreach ($t in (Get-Process -Id $proc.Id).Threads) {
        $cpu = 0L
        $n = [ThreadInfo]::Describe([uint32]$t.Id, [ref]$cpu)
        if ($cpu -ge 0) { $map[$t.Id] = @($n, $cpu) }
    }
    return $map
}

$proc = Get-Process -Name $Name -ErrorAction Stop | Select-Object -First 1
$a = Snapshot $proc
$t0 = Get-Date
Start-Sleep -Seconds $Seconds
$b = Snapshot $proc
$wall = ((Get-Date) - $t0).TotalSeconds * 1e7

$rows = foreach ($id in $b.Keys) {
    $prev = if ($a.ContainsKey($id)) { $a[$id][1] } else { 0 }
    $name = $b[$id][0]
    if (-not $name) { $name = "(tid $id)" }
    [pscustomobject]@{ Name = $name; Pct = 100.0 * ($b[$id][1] - $prev) / $wall }
}
$group = $rows | Group-Object { if ($_.Name -match '^(PPU|SPU|RSX|rsx)') { $Matches[1].ToUpper() } elseif ($_.Name -match '^(\S+)') { $Matches[1] } else { 'other' } } |
    ForEach-Object { [pscustomobject]@{ Group = $_.Name; Threads = $_.Count; CorePct = [math]::Round(($_.Group | Measure-Object Pct -Sum).Sum, 1) } } |
    Sort-Object CorePct -Descending
"window $Seconds s; percent of one core"
$group | Where-Object CorePct -gt 0.5 | Format-Table -AutoSize | Out-String -Width 200
$rows | Sort-Object Pct -Descending | Select-Object -First $Top |
    ForEach-Object { "{0,6:n1}%  {1}" -f $_.Pct, $_.Name }
