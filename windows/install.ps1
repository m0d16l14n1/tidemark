#Requires -Version 5.1
# SPDX-License-Identifier: GPL-2.0-or-later
<#
.SYNOPSIS
    Installs tidemark in Windows (Glass drivers): one battery charge limit for macOS, Linux and Windows.
.DESCRIPTION
    Run it in a terminal "as administrator":

        powershell -ExecutionPolicy Bypass -File windows\install.ps1             install or update
        powershell -ExecutionPolicy Bypass -File windows\install.ps1 -NoTray     without the icon next to the clock
        powershell -ExecutionPolicy Bypass -File windows\install.ps1 -Uninstall  remove (add -Purge: the saved value too)

    It copies tidemark.exe and tidemark-tray.exe to "C:\Program Files\tidemark", adds that folder to the PATH, and
    sets up the service "tidemark". Neither the service nor the icon opens a terminal window.
.PARAMETER Esp
    Only when Windows starts from another EFI system partition than Linux: the drive or folder of Linux' one, for
    example S:. "auto" goes back to the automatic choice.
#>
[CmdletBinding()]
param(
    [switch]$Uninstall,
    [switch]$Purge,
    [switch]$NoTray,
    [string]$Esp = ''
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$Name = 'tidemark'
$Dir = Join-Path $env:ProgramFiles 'tidemark'
$RunKey = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run'
$Settings = 'HKLM:\SOFTWARE\tidemark'
$PathKey = 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
$Shortcut = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\tidemark.lnk'

$me = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Please run this in a terminal that was opened with "Run as administrator".'
    exit 1
}

function Set-ToolPath([bool]$Add) {
    # The raw text, so that %SystemRoot% and friends in it stay as they are.
    $key = [Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($PathKey, $true)
    try {
        $old = [string]$key.GetValue('Path', '', [Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        $parts = @($old -split ';' | Where-Object { $_ -ne '' -and $_.TrimEnd('\') -ne $Dir })
        if ($Add) { $parts += $Dir }
        $new = $parts -join ';'
        if ($new -ne $old.TrimEnd(';')) { $key.SetValue('Path', $new, [Microsoft.Win32.RegistryValueKind]::ExpandString) }
    } finally { $key.Close() }
    # Tells running programs (Explorer) about the new PATH.
    [Environment]::SetEnvironmentVariable('TIDEMARK_PATH_CHANGED', $null, 'Machine')
}

function Stop-Tidemark {
    $service = Get-Service -Name $Name -ErrorAction SilentlyContinue
    if ($service -and $service.Status -ne 'Stopped') { Stop-Service -Name $Name -Force }
    Get-Process -Name 'tidemark-tray', 'tidemark' -ErrorAction SilentlyContinue | Stop-Process -Force
}

if ($Uninstall) {
    Stop-Tidemark
    if (Get-Service -Name $Name -ErrorAction SilentlyContinue) { & "$env:SystemRoot\System32\sc.exe" delete $Name | Out-Null }
    Remove-ItemProperty -Path $RunKey -Name $Name -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $Shortcut -ErrorAction SilentlyContinue
    Set-ToolPath $false
    Start-Sleep -Milliseconds 500
    if (Test-Path -LiteralPath $Dir) { Remove-Item -LiteralPath $Dir -Recurse -Force }
    if ($Purge -and (Test-Path -LiteralPath $Settings)) { Remove-Item -LiteralPath $Settings -Recurse -Force }
    Write-Host 'tidemark is removed. The current limit stays; the shared record is left for macOS and Linux.'
    exit 0
}

$files = 'tidemark.exe', 'tidemark-tray.exe'
foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot $file))) {
        Write-Host "$file is missing next to this script. Build it first: make -C windows"
        exit 1
    }
}

Stop-Tidemark
Start-Sleep -Milliseconds 500
New-Item -ItemType Directory -Force -Path $Dir | Out-Null
foreach ($file in $files) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination (Join-Path $Dir $file) -Force
}
Set-ToolPath $true

if ($Esp -eq 'auto') {
    Remove-ItemProperty -Path $Settings -Name 'Esp' -ErrorAction SilentlyContinue
} elseif ($Esp -ne '') {
    if (-not (Test-Path -LiteralPath $Settings)) { New-Item -Path $Settings -Force | Out-Null }
    Set-ItemProperty -Path $Settings -Name 'Esp' -Value $Esp -Type String
}

if (-not (Get-Service -Name $Name -ErrorAction SilentlyContinue)) {
    New-Service -Name $Name -DisplayName 'tidemark (battery charge limit)' -StartupType Automatic `
        -Description 'Keeps the battery charge limit the same in macOS, Linux and Windows.' `
        -BinaryPathName "`"$Dir\tidemark.exe`" service" | Out-Null
}
& "$env:SystemRoot\System32\sc.exe" failure $Name reset= 86400 actions= restart/60000/restart/60000/restart/60000 | Out-Null
Start-Service -Name $Name

if ($NoTray) {
    Remove-ItemProperty -Path $RunKey -Name $Name -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $Shortcut -ErrorAction SilentlyContinue
} else {
    # The entry in the Start menu also brings back an icon that was hidden.
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($Shortcut)
    $link.TargetPath = "$Dir\tidemark-tray.exe"
    $link.Arguments = '--show'
    $link.Description = 'Battery charge limit'
    $link.Save()
    Set-ItemProperty -Path $RunKey -Name $Name -Value "`"$Dir\tidemark-tray.exe`"" -Type String
    # Through Explorer, so that the icon does not run with administrator rights.
    if ([Diagnostics.Process]::GetCurrentProcess().SessionId -ne 0) {
        Start-Process -FilePath "$env:SystemRoot\explorer.exe" -ArgumentList "`"$Dir\tidemark-tray.exe`""
    }
}

Start-Sleep -Seconds 1
& "$Dir\tidemark.exe" status
Write-Host ''
Write-Host 'Done. Change the limit with the icon next to the clock, or in any new terminal:  tidemark set 80'
