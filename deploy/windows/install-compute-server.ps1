# Organic Synthesis Planner - install the compute coordinator as a Windows
# startup task (OSP-COMPUTE-05).
# SPDX-License-Identifier: Apache-2.0
#
# Run in an elevated PowerShell on the computer that hosts the coordinator:
#   powershell -ExecutionPolicy Bypass -File install-compute-server.ps1
#   powershell -ExecutionPolicy Bypass -File install-compute-server.ps1 -Uninstall
#
# What it does:
#  * creates a random join token in %ProgramData%\OrganicSynthesisPlanner\compute\
#    worker-token (only Administrators and SYSTEM can read it, plus any
#    -AllowUser accounts - e.g. yours, so the app can load it to connect)
#    unless one exists - the token never appears on a command line or in this repo;
#  * registers the scheduled task "OSP Compute Server" (SYSTEM, at startup,
#    restarts on failure) running
#      osp_cli --worker-serve 0.0.0.0 <Port> --payload-transfer --announce
#              --name <Name> --token-file <token file>
#    with output appended to compute\server.log;
#  * opens TCP <Port> and UDP 47811 (discovery) for the local subnet only,
#    on the Domain and Private firewall profiles.
param(
    [int]$Port = 7411,
    [string]$Name = $env:COMPUTERNAME.ToLower(),
    [string]$OspCli = "$env:ProgramFiles\OrganicSynthesisPlanner\bin\osp_cli.exe",
    [string[]]$AllowUser = @(),
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
$task = 'OSP Compute Server'
$dir = Join-Path $env:ProgramData 'OrganicSynthesisPlanner\compute'
$tokenFile = Join-Path $dir 'worker-token'
$log = Join-Path $dir 'server.log'

if (-not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
        [Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw 'Run this script in an elevated (administrator) PowerShell.'
}

if ($Uninstall) {
    Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName $task -Confirm:$false -ErrorAction SilentlyContinue
    Get-Process osp_cli -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $OspCli } | Stop-Process -Force -ErrorAction SilentlyContinue
    Remove-NetFirewallRule -DisplayName 'OSP Compute Server (TCP)', 'OSP Discovery (UDP)' -ErrorAction SilentlyContinue
    Write-Output "removed task and firewall rules (token kept in $tokenFile)"
    return
}

if (-not (Test-Path $OspCli)) { throw "osp_cli not found at $OspCli (install the app first or pass -OspCli)" }
New-Item -ItemType Directory -Force -Path $dir | Out-Null

if (-not (Test-Path $tokenFile)) {
    $bytes = New-Object byte[] 24
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    $token = [Convert]::ToBase64String($bytes).TrimEnd('=').Replace('+', '-').Replace('/', '_')
    Set-Content -Path $tokenFile -Value $token -NoNewline -Encoding ascii
    Write-Output "created a new join token in $tokenFile"
}
# Administrators and SYSTEM only.
$acl = New-Object Security.AccessControl.FileSecurity
$acl.SetAccessRuleProtection($true, $false)
foreach ($who in 'BUILTIN\Administrators', 'NT AUTHORITY\SYSTEM') {
    $acl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($who, 'FullControl', 'Allow')))
}
foreach ($who in $AllowUser) {
    $acl.AddAccessRule((New-Object Security.AccessControl.FileSystemAccessRule($who, 'Read', 'Allow')))
    Write-Output "token readable by $who (the app loads it automatically for that account)"
}
Set-Acl -Path $tokenFile -AclObject $acl

$taskArgs = "/c `"`"$OspCli`" --worker-serve 0.0.0.0 $Port --payload-transfer --announce --name $Name " +
        "--token-file `"$tokenFile`" >> `"$log`" 2>&1`""
$action = New-ScheduledTaskAction -Execute "$env:SystemRoot\System32\cmd.exe" -Argument $taskArgs
$trigger = New-ScheduledTaskTrigger -AtStartup
$principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1) `
    -ExecutionTimeLimit ([TimeSpan]::Zero) -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable
Register-ScheduledTask -TaskName $task -Action $action -Trigger $trigger -Principal $principal `
    -Settings $settings -Description 'Organic Synthesis Planner compute coordinator' -Force | Out-Null

foreach ($rule in @(@{N = 'OSP Compute Server (TCP)'; P = 'TCP'; L = $Port},
                    @{N = 'OSP Discovery (UDP)'; P = 'UDP'; L = 47811})) {
    Remove-NetFirewallRule -DisplayName $rule.N -ErrorAction SilentlyContinue
    New-NetFirewallRule -DisplayName $rule.N -Direction Inbound -Action Allow -Protocol $rule.P `
        -LocalPort $rule.L -RemoteAddress LocalSubnet -Profile Domain, Private | Out-Null
}

Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
Start-ScheduledTask -TaskName $task
Start-Sleep -Seconds 3
Write-Output "OSP Compute Server '$Name' started on TCP $Port (discovery UDP 47811); log: $log"
Write-Output "Runners need the token in $tokenFile (copy it to each runner as a secret)."
