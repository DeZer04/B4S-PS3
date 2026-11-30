# Install one PKG with RPCS3's --installpkg, answering its dialogs through UI Automation.
param([Parameter(Mandatory)][string]$Pkg, [int]$TimeoutSec = 1800)

Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
$exe = 'F:\basara_work\ps3\rpcs3\rpcs3.exe'
$proc = Start-Process -FilePath $exe -ArgumentList "--installpkg `"$Pkg`"" -WorkingDirectory (Split-Path $exe) -PassThru
$root = [System.Windows.Automation.AutomationElement]::RootElement
$deadline = (Get-Date).AddSeconds($TimeoutSec)
$seen = @{}
$result = 'timeout'

function Invoke-Button($window, [string[]]$names) {
    foreach ($n in $names) {
        $cond = New-Object System.Windows.Automation.AndCondition(
            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::Button)),
            (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::NameProperty, $n)))
        $b = $window.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
        if ($b) {
            $b.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern).Invoke()
            return $n
        }
    }
    return $null
}

while ((Get-Date) -lt $deadline -and -not $proc.HasExited) {
    Start-Sleep -Milliseconds 1500
    $pidCond = New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ProcessIdProperty, $proc.Id)
    $windows = $root.FindAll([System.Windows.Automation.TreeScope]::Children, $pidCond)
    foreach ($w in $windows) {
        $texts = $w.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition) |
            Where-Object { $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Text } |
            ForEach-Object { $_.Current.Name }
        $text = ($texts -join ' | ')
        $title = $w.Current.Name
        $key = "$title :: $text"
        if (-not $text) { continue }
        if (-not $seen.ContainsKey($key)) { $seen[$key] = 1; Write-Output "[dialog] $key" }
        if ($text -match 'Do you want to install|overwrite|already installed') {
            # Untick "precompile caches and install shortcuts": caches get built at first boot.
            $boxes = $w.FindAll([System.Windows.Automation.TreeScope]::Descendants,
                (New-Object System.Windows.Automation.PropertyCondition([System.Windows.Automation.AutomationElement]::ControlTypeProperty, [System.Windows.Automation.ControlType]::CheckBox)))
            foreach ($box in $boxes) {
                $toggle = $box.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
                if ($toggle.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::On) {
                    $toggle.Toggle()
                    Write-Output "[untick] $($box.Current.Name)"
                }
            }
            $clicked = Invoke-Button $w @('Yes', '&Yes', 'Install', 'OK')
            if ($clicked) { Write-Output "[click] $clicked" }
        } elseif ($text -match 'Successfully installed|Success!') {
            Invoke-Button $w @('OK', '&OK') | Out-Null
            $result = 'success'
        } elseif ($text -match 'Failed|failed|Error|corrupt') {
            Invoke-Button $w @('OK', '&OK') | Out-Null
            $result = "failed: $text"
        }
    }
    # The success box isn't always visible to UI Automation; the log line is.
    $log = 'F:\basara_work\ps3\rpcs3\log\RPCS3.log'
    if ($result -eq 'timeout' -and (Test-Path $log)) {
        $hit = Select-String -Path $log -SimpleMatch -Pattern "Successfully installed $Pkg", 'Failed to install' | Select-Object -Last 1
        if ($hit) { $result = if ($hit.Line -match 'Successfully') { 'success' } else { "failed: $($hit.Line)" } }
    }
    if ($result -ne 'timeout') { break }
}
Start-Sleep -Seconds 1
if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
Write-Output "result: $result"
