# A test window that behaves like a slow or self-replacing app. Waits -Delay seconds, shows a
# window; with -FirstFor, closes it after that many seconds and shows a new one with the same
# title -Gap seconds later, which then stays until it is closed.
param(
    [string]$Title = 'ReopenerLate',
    [double]$Delay = 0,
    [double]$FirstFor = 0,
    [double]$Gap = 0
)

Add-Type -AssemblyName System.Windows.Forms

function Show-Window([double]$Seconds) {
    $form = New-Object System.Windows.Forms.Form
    $form.Text = $Title
    $form.StartPosition = 'Manual'
    $form.ShowInTaskbar = $true
    if ($Seconds -gt 0) {
        $timer = New-Object System.Windows.Forms.Timer
        $timer.Interval = [int]($Seconds * 1000)
        $timer.Add_Tick({ $timer.Stop(); $form.Close() })
        $timer.Start()
    }
    [System.Windows.Forms.Application]::Run($form)
}

if ($Delay -gt 0) { Start-Sleep -Milliseconds ([int]($Delay * 1000)) }
if ($FirstFor -gt 0) {
    Show-Window $FirstFor
    Start-Sleep -Milliseconds ([int]($Gap * 1000))
}
Show-Window 0
