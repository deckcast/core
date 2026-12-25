# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors

<#
.SYNOPSIS
Locks down one Windows account for guests, or takes the lockdown away.
.DESCRIPTION
Writes the registry values of policies.csv: the User values for one account, and the Computer values for the computer.
The first run keeps the old values in a file, and -Undo puts them back. Run the script as an administrator, while the
guest account is signed out. See docs/kiosk.md.
.PARAMETER User
The name of the local guest account. The account must have signed in one time before. Do not use an administrator.
.PARAMETER Undo
Puts the old values back.
.PARAMETER BackupFile
The file with the old values. The default is in ProgramData, one file for each account.
.PARAMETER UserRoot
For tests: a registry path to use in place of the account.
.PARAMETER ComputerRoot
For tests: a registry path to use in place of HKEY_LOCAL_MACHINE.
.EXAMPLE
.\Set-KioskPolicy.ps1 -User guest
.EXAMPLE
.\Set-KioskPolicy.ps1 -User guest -Undo
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$User,
    [switch]$Undo,
    [string]$BackupFile = "$env:ProgramData\DeckCast\kiosk-$User.json",
    [string]$UserRoot = '',
    [string]$ComputerRoot = ''
)

$ErrorActionPreference = 'Stop'
$testing = $UserRoot -ne '' -and $ComputerRoot -ne ''

<#
.SYNOPSIS
Gives the value and the type of a registry value, or $null when it does not exist.
.PARAMETER Path
The registry path.
.PARAMETER Name
The name of the value.
#>
function Get-OldValue([string]$Path, [string]$Name) {
    $key = Get-Item -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($null -eq $key -or $key.GetValueNames() -notcontains $Name) {
        return $null
    }
    return @{ Type = $key.GetValueKind($Name).ToString(); Value = $key.GetValue($Name) }
}

<#
.SYNOPSIS
Writes a registry value, and makes its key when necessary.
.PARAMETER Path
The registry path.
.PARAMETER Name
The name of the value.
.PARAMETER Type
The type, for example DWord.
.PARAMETER Value
The data.
#>
function Set-Value([string]$Path, [string]$Name, [string]$Type, $Value) {
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -Path $Path -Force | Out-Null
    }
    New-ItemProperty -LiteralPath $Path -Name $Name -PropertyType $Type -Value $Value -Force | Out-Null
}

$hive = ''
if (-not $testing) {
    $me = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if (-not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Run this script as an administrator.'
    }
    $account = Get-LocalUser -Name $User
    $sid = $account.SID.Value
    if (-not $Undo -and (Get-LocalGroupMember -SID 'S-1-5-32-544').SID.Value -contains $sid) {
        throw "$User is an administrator. Use a standard account, so that one account can undo the lockdown."
    }
    $ComputerRoot = 'Registry::HKEY_LOCAL_MACHINE'
    $UserRoot = "Registry::HKEY_USERS\$sid"
    if (-not (Test-Path -LiteralPath $UserRoot)) {
        # The account is signed out, so its part of the registry is in a file.
        $list = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList'
        $folder = (Get-ItemProperty -LiteralPath "$list\$sid" -ErrorAction SilentlyContinue).ProfileImagePath
        if (-not $folder) {
            throw "$User has no files yet. Sign in to the account one time, sign out, and run this script again."
        }
        $hive = "HKU\$sid"
        reg.exe load $hive "$folder\NTUSER.DAT" | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "Cannot open the registry file of $User."
        }
    }
}

try {
    $roots = @{ User = $UserRoot; Computer = $ComputerRoot }
    if ($Undo) {
        foreach ($old in (Get-Content -LiteralPath $BackupFile -Raw | ConvertFrom-Json)) {
            $path = "$($roots[$old.Scope])\$($old.Key)"
            if ($old.Existed) {
                Set-Value $path $old.Name $old.Type $old.Value
            } elseif (Test-Path -LiteralPath $path) {
                Remove-ItemProperty -LiteralPath $path -Name $old.Name -ErrorAction SilentlyContinue
            }
        }
        Remove-Item -LiteralPath $BackupFile
        Write-Output "The lockdown of $User is gone. Restart the computer."
    } else {
        $policies = Import-Csv -LiteralPath "$PSScriptRoot\policies.csv"
        # A second run must not replace the old values with the values of the first run.
        if (-not (Test-Path -LiteralPath $BackupFile)) {
            $backup = foreach ($p in $policies) {
                $old = Get-OldValue "$($roots[$p.Scope])\$($p.Key)" $p.Name
                [pscustomobject]@{
                    Scope = $p.Scope; Key = $p.Key; Name = $p.Name; Existed = $null -ne $old
                    Type = $(if ($old) { $old.Type }); Value = $(if ($old) { $old.Value })
                }
            }
            New-Item -ItemType Directory -Path (Split-Path -Parent $BackupFile) -Force | Out-Null
            ConvertTo-Json -InputObject @($backup) | Set-Content -LiteralPath $BackupFile -Encoding UTF8
        }
        foreach ($p in $policies) {
            Set-Value "$($roots[$p.Scope])\$($p.Key)" $p.Name $p.Type $p.Value
        }
        Write-Output "The account $User is locked down. Restart the computer."
    }
} finally {
    if ($hive -ne '') {
        # PowerShell keeps keys open until the garbage collection, and an open key stops the unload.
        [gc]::Collect()
        [gc]::WaitForPendingFinalizers()
        reg.exe unload $hive | Out-Null
        if ($LASTEXITCODE -ne 0) {
            Write-Warning "Cannot close the registry file of $User. Restart the computer before $User signs in."
        }
    }
}
