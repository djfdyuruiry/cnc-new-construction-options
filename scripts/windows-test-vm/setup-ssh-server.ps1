# Set up the OpenSSH Server on the Windows test VM:
#   - set the default shell to PowerShell 7 (pwsh)
#   - enable the sshd service (start on boot) and ensure it is running
#
# Run from an elevated PowerShell on the Windows VM, e.g. from the Z:
# shared folder mapping the host repo:
#   powershell -NoProfile -ExecutionPolicy Bypass -File Z:\cpp\cnc-new-construction-options\scripts\windows-test-vm\setup-ssh-server.ps1
#
# Per https://learn.microsoft.com/en-us/windows-server/administration/openssh/openssh-server-configuration
# the default shell is the string value "DefaultShell" under
# HKLM:\SOFTWARE\OpenSSH. The sshd service must be restarted for the
# change to take effect.
param(
    [string]$PwshPath = "C:\Program Files\PowerShell\7\pwsh.exe"
)

$ErrorActionPreference = "Stop"

function Main {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw "This script must be run from an elevated PowerShell."
    }

    if (-not (Test-Path -Path $PwshPath -PathType Leaf)) {
        throw "pwsh not found at $PwshPath"
    }

    $NewItemPropertyParams = @{
        Path         = "HKLM:\SOFTWARE\OpenSSH"
        Name         = "DefaultShell"
        Value        = $PwshPath
        PropertyType = "String"
        Force        = $true
    }
    New-ItemProperty @NewItemPropertyParams

    # Enable sshd (start on boot) and ensure it is running.
    $sshd = Get-Service -Name sshd -ErrorAction Stop
    if ($sshd.StartType -ne "Automatic") {
        Set-Service -Name sshd -StartupType Automatic
    }
    if ($sshd.Status -ne "Running") {
        Start-Service -Name sshd
    } else {
        Restart-Service -Name sshd
    }

    $current = (Get-ItemProperty -Path "HKLM:\SOFTWARE\OpenSSH").DefaultShell
    if ($current -ne $PwshPath) {
        throw "DefaultShell is '$current', expected '$PwshPath'"
    }

    $sshd = Get-Service -Name sshd -ErrorAction Stop
    if ($sshd.StartType -ne "Automatic" -or $sshd.Status -ne "Running") {
        throw "sshd is not enabled and running (StartType=$($sshd.StartType), Status=$($sshd.Status))"
    }

    Write-Host "OpenSSH default shell set to $PwshPath"
    Write-Host "pwsh version: $(& $PwshPath --version)"
}

Main
