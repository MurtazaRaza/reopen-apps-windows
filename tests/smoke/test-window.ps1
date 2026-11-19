# Shows one empty window with the given title until it is closed. Used by the smoke tests as a
# harmless window to move around.
param([string]$Title = 'ReopenerSmoke')

Add-Type -AssemblyName System.Windows.Forms
$form = New-Object System.Windows.Forms.Form
$form.Text = $Title
$form.StartPosition = 'Manual'
$form.ShowInTaskbar = $true
[System.Windows.Forms.Application]::Run($form)
