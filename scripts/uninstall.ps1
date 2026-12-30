# Uninstalls bloodterm for the current user: program folder, Start menu shortcut, PATH entry and registry keys.
# Keeps your config files and never stops running shells.
#   scripts\uninstall.ps1         asks when shells are running
#   scripts\uninstall.ps1 -Force  does not ask
param(
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\bloodterm"),
    [string]$StartMenu = [Environment]::GetFolderPath("Programs"),
    [switch]$SkipPath,
    [switch]$SkipRegistry,
    [switch]$Force
)
$ErrorActionPreference = "Stop"

$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Bloodterm"
$notificationsKey = "HKCU:\Software\Classes\AppUserModelId\Bloodterm"

if (-not $PSBoundParameters.ContainsKey("InstallDir") -and -not $SkipRegistry -and (Test-Path -LiteralPath $uninstallKey)) {
    $recorded = (Get-ItemProperty -LiteralPath $uninstallKey -Name InstallLocation -ErrorAction SilentlyContinue).InstallLocation
    if ($recorded) { $InstallDir = $recorded }
}

$InstallDir = [IO.Path]::GetFullPath($InstallDir).TrimEnd("\")
if ($StartMenu) { $StartMenu = [IO.Path]::GetFullPath($StartMenu).TrimEnd("\") }

# Checks whether Bloodterm or bmux shells are still running without stopping anything.
function Test-BloodtermRunning {
    param([string]$Dir)
    $prefix = $Dir.TrimEnd("\") + "\"
    $procs = @(Get-Process -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)
    })
    if ($procs.Count -gt 0) { return $true }
    $pipes = @(Get-ChildItem "\\.\pipe\" -ErrorAction SilentlyContinue | Where-Object {
        $_.Name -like "bmux-*-v2" -or $_.Name -like "bloodterm-*-v1"
    })
    return ($pipes.Count -gt 0)
}

if ((Test-BloodtermRunning -Dir $InstallDir) -and -not $Force) {
    Write-Warning "Bloodterm or bmux shells are still running. Uninstalling stops nothing, and files still in use will stay until those shells close."
    if ((Read-Host "Uninstall anyway? [y/N]") -notmatch "^y") { return "Nothing was uninstalled." }
}

if ($StartMenu) {
    $shortcut = Join-Path $StartMenu "Bloodterm.lnk"
    if (Test-Path -LiteralPath $shortcut) {
        Remove-Item -LiteralPath $shortcut -Force
    }
}

if (-not $SkipPath) {
    # Read unexpanded so entries such as %LOCALAPPDATA%\... stay as they are.
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Environment", $true)
    try {
        $rawPath = [string]$key.GetValue("Path", "", "DoNotExpandEnvironmentNames")
        $targetNorm = $InstallDir.TrimEnd("\")
        $kept = New-Object Collections.Generic.List[string]
        $removed = $false
        foreach ($entry in ($rawPath -split ";")) {
            if ($entry -eq "") { continue }
            $expanded = [Environment]::ExpandEnvironmentVariables($entry).Trim().Trim('"').TrimEnd("\")
            if ($expanded.Equals($targetNorm, [StringComparison]::OrdinalIgnoreCase)) {
                $removed = $true
            } else {
                $kept.Add($entry)
            }
        }
        if ($removed) {
            $key.SetValue("Path", ($kept -join ";"), "ExpandString")
            [Environment]::SetEnvironmentVariable("BLOODTERM_INSTALL", $null, "User")
        }
    } finally {
        $key.Close()
    }
}

if (-not $SkipRegistry) {
    foreach ($regPath in $notificationsKey, $uninstallKey) {
        if (Test-Path -LiteralPath $regPath) {
            Remove-Item -LiteralPath $regPath -Recurse -Force
        }
    }
}

if (Test-Path -LiteralPath $InstallDir) {
    # Leave the folder first if this shell's working directory is inside it.
    $cwd = (Get-Location).ProviderPath.TrimEnd("\")
    $dirNorm = $InstallDir.TrimEnd("\")
    if ($cwd.Equals($dirNorm, [StringComparison]::OrdinalIgnoreCase) -or
        $cwd.StartsWith($dirNorm + "\", [StringComparison]::OrdinalIgnoreCase)) {
        Set-Location $env:TEMP
    }
    # Windows also keeps the folder this process started in from being deleted.
    [Environment]::CurrentDirectory = $env:TEMP

    # Only what the installer put there, in case the folder holds anything else.
    $programs = "^(bloodterm\.exe|bloodterm\.com|bmux\.exe|OpenConsole\.exe|conpty\.dll)(\.new|\.old-[0-9a-f]{32})?$"
    $others = "^((bloodterm|bmux)\.old-[0-9a-f]{32}\.exe|bloodterm-[0-9a-f]{8}\.ico|LICENSE|NOTICE\.md|uninstall\.ps1)$"
    Get-ChildItem -LiteralPath $InstallDir -File -Force |
        Where-Object { $_.Name -match $programs -or $_.Name -match $others } |
        Remove-Item -Force -ErrorAction SilentlyContinue
    $licenses = Join-Path $InstallDir "licenses"
    # The files of versions that did not write a list, then those on the list.
    $licenseNames = @("README.md", "BLOOD.md", "CONPTY.md", "WGPU.md", "NOTICE.md", "UNICODE-LICENSE.txt", "blood-LICENSE.txt", "blood-THIRD-PARTY-NOTICES.md", "microsoft-terminal-LICENSE.txt")
    $licenseList = Join-Path $InstallDir "installed-licenses.txt"
    if (Test-Path -LiteralPath $licenseList) {
        # Plain file names only, so a changed list can't reach outside licenses\.
        $licenseNames += [IO.File]::ReadAllLines($licenseList) | Where-Object { $_ -match '^[^\\/:*?"<>|]+$' -and $_ -notin ".", ".." }
    }
    foreach ($name in $licenseNames) {
        Remove-Item -LiteralPath (Join-Path $licenses $name) -Force -ErrorAction SilentlyContinue
    }
    Remove-Item -LiteralPath $licenseList -Force -ErrorAction SilentlyContinue
    foreach ($dir in $licenses, $InstallDir) {
        if ((Test-Path -LiteralPath $dir) -and -not (Get-ChildItem -LiteralPath $dir -Force)) {
            Remove-Item -LiteralPath $dir -Force -ErrorAction SilentlyContinue
        }
    }

    if (Test-Path -LiteralPath $InstallDir) {
        Write-Warning "Some files in $InstallDir are still in use or are not from Bloodterm, and were left there. Close Bloodterm and bmux, then delete the folder if you no longer need it."
    } else {
        "Removed $InstallDir"
    }
} else {
    "No program folder found at $InstallDir."
}

$btConfig = Join-Path $env:APPDATA "bloodterm\config.toml"
$bmuxConfig = Join-Path $env:APPDATA "bmux\config.toml"
"Your settings were kept at $btConfig (and $bmuxConfig if used)."
