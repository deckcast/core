# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeckCast authors

<#
.SYNOPSIS
Tests Set-KioskPolicy.ps1 below a test key of the registry. It does not change the policies of the computer.
#>

$ErrorActionPreference = 'Stop'
$root = "HKCU:\Software\DeckCastKioskTest$PID"
$backup = Join-Path ([IO.Path]::GetTempPath()) "deckcast-kiosk-$PID.json"
$script = "$PSScriptRoot\Set-KioskPolicy.ps1"
$common = @{ User = 'test'; UserRoot = "$root\User"; ComputerRoot = "$root\Computer"; BackupFile = $backup }
$sticky = "$root\User\Control Panel\Accessibility\StickyKeys"

<#
.SYNOPSIS
Stops the test when a value is not correct.
.PARAMETER What
The name of the value.
.PARAMETER Actual
The value that the test found.
.PARAMETER Expected
The correct value.
#>
function Assert-Equal([string]$What, $Actual, $Expected) {
    if ("$Actual" -ne "$Expected") {
        throw "${What}: found '$Actual', expected '$Expected'."
    }
}

try {
    New-Item -Path $sticky -Force | Out-Null
    New-ItemProperty -LiteralPath $sticky -Name Flags -PropertyType String -Value '510' | Out-Null
    & $script @common
    & $script @common  # A second run keeps the first backup.
    $policies = Import-Csv -LiteralPath "$PSScriptRoot\policies.csv"
    foreach ($p in $policies) {
        $key = Get-Item -LiteralPath "$root\$($p.Scope)\$($p.Key)"
        Assert-Equal $p.Name $key.GetValue($p.Name) $p.Value
        Assert-Equal "$($p.Name) type" $key.GetValueKind($p.Name) $p.Type
        $key.Close()
    }
    & $script @common -Undo
    foreach ($p in $policies) {
        $value = (Get-Item -LiteralPath "$root\$($p.Scope)\$($p.Key)").GetValue($p.Name)
        $expected = if ($p.Key -like '*StickyKeys') { '510' } else { $null }
        Assert-Equal "$($p.Name) after the undo" $value $expected
    }
    Assert-Equal 'The backup file' (Test-Path -LiteralPath $backup) $false
    Write-Output "$(@($policies).Count) values are correct."
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $backup -Force -ErrorAction SilentlyContinue
}
