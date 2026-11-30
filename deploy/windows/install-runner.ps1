# Organic Synthesis Planner - install a native compute runner as a Windows
# startup task (OSP-COMPUTE-05). Docker hosts can use docker/runner instead.
# SPDX-License-Identifier: Apache-2.0
#
# Elevated PowerShell on the runner computer:
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1                 (Accept in the Servers tab)
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1 -Pin 482913     (PIN from "Add runner")
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1 -TokenFile .\worker-token
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1 -Uninstall
#
# The runner's token lives in %ProgramData%\OrganicSynthesisPlanner\runner\
# worker-token (folder: Administrators/SYSTEM only): copied from -TokenFile, or
# written by the runner when it pairs. Without -Server the runner finds the
# coordinator through its discovery beacon.
param(
    [string]$TokenFile,
    [string]$Pin = '',
    [string]$Server = '',
    [string]$Id = $env:COMPUTERNAME.ToLower(),
    [string]$OspCli = "$env:ProgramFiles\OrganicSynthesisPlanner\bin\osp_cli.exe",
    [string]$Xtb = '',
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
$task = 'OSP Compute Runner'
$dir = Join-Path $env:ProgramData 'OrganicSynthesisPlanner\runner'
$token = Join-Path $dir 'worker-token'
$log = Join-Path $dir 'runner.log'
if ($Uninstall) {
    Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
    Remove-NetFirewallRule -DisplayName 'OSP Discovery (UDP)' -ErrorAction SilentlyContinue
    Write-Output 'removed the runner task'
    return
}
if ($TokenFile -and -not (Test-Path $TokenFile)) { throw "token file not found: $TokenFile" }
if (-not (Test-Path $OspCli)) { throw "osp_cli not found at $OspCli" }
New-Item -ItemType Directory -Force -Path $dir | Out-Null
# Folder (and the token the runner writes into it): Administrators/SYSTEM only.
$dacl = New-Object Security.AccessControl.DirectorySecurity
$dacl.SetAccessRuleProtection($true, $false)
foreach ($who in 'BUILTIN\Administrators', 'NT AUTHORITY\SYSTEM') {
    $dacl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($who, 'FullControl',
        'ContainerInherit,ObjectInherit', 'None', 'Allow')))
}
Set-Acl -Path $dir -AclObject $dacl
if ($TokenFile) { Copy-Item $TokenFile $token -Force }
$extra = ''
if ($Server) { $extra += " --server $Server" }
if ($Pin -and -not $TokenFile) { $extra += " --pair $Pin" }
$envset = ''
if ($Xtb) { $envset = "set OSP_XTB=$Xtb&& " }
$taskArgs = "/c `"$envset`"$OspCli`" --runner --id $Id --token-file `"$token`"$extra >> `"$log`" 2>&1`""
$action = New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\cmd.exe" -Argument $taskArgs
$trigger = New-ScheduledTaskTrigger -AtStartup
$principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit ([TimeSpan]::Zero) -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable
Register-ScheduledTask -TaskName $task -Action $action -Trigger $trigger -Principal $principal `
    -Settings $settings -Description 'Organic Synthesis Planner compute runner' -Force | Out-Null
Remove-NetFirewallRule -DisplayName 'OSP Discovery (UDP)' -ErrorAction SilentlyContinue
New-NetFirewallRule -DisplayName 'OSP Discovery (UDP)' -Direction Inbound -Action Allow -Protocol UDP `
    -LocalPort 47811 -RemoteAddress LocalSubnet -Profile Domain, Private | Out-Null
Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
Start-ScheduledTask -TaskName $task
Write-Output "OSP Compute Runner '$Id' started; log: $log"
if (-not $TokenFile -and -not $Pin) {
    Write-Output "It asks the coordinator to join: accept its code in OSP > Servers > Computation server > Join requests."
}
