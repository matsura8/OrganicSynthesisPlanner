# Organic Synthesis Planner - install a native compute runner as a Windows
# startup task (OSP-COMPUTE-05). Docker hosts can use docker/runner instead.
# SPDX-License-Identifier: Apache-2.0
#
# Elevated PowerShell on the runner computer:
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1 -TokenFile .\worker-token
#   powershell -ExecutionPolicy Bypass -File install-runner.ps1 -Uninstall
#
# The token file is copied to %ProgramData%\OrganicSynthesisPlanner\runner\
# worker-token (Administrators/SYSTEM only). Without -Server the runner finds
# the coordinator through its discovery beacon.
param(
    [string]$TokenFile,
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
if (-not $TokenFile -or -not (Test-Path $TokenFile)) { throw 'pass -TokenFile with the coordinator join token' }
if (-not (Test-Path $OspCli)) { throw "osp_cli not found at $OspCli" }
New-Item -ItemType Directory -Force -Path $dir | Out-Null
Copy-Item $TokenFile $token -Force
$acl = New-Object Security.AccessControl.FileSecurity
$acl.SetAccessRuleProtection($true, $false)
foreach ($who in 'BUILTIN\Administrators', 'NT AUTHORITY\SYSTEM') {
    $acl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($who, 'FullControl', 'Allow')))
}
Set-Acl -Path $token -AclObject $acl
$extra = ''
if ($Server) { $extra += " --server $Server" }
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
