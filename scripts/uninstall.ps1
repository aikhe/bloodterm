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

$InstallDir = [IO.Path]::GetFullPath($InstallDir)
if ($StartMenu) { $StartMenu = [IO.Path]::GetFullPath($StartMenu) }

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

    # Only what the installer put there, in case the folder holds anything else.
    $installed = "bloodterm.exe", "bloodterm.com", "bmux.exe", "OpenConsole.exe", "conpty.dll", "bloodterm-*.ico",
        "*.old-*", "bloodterm.*.new", "bmux.exe.new", "OpenConsole.exe.new", "conpty.dll.new",
        "LICENSE", "NOTICE.md", "licenses", "uninstall.ps1"
    foreach ($name in $installed) {
        Remove-Item (Join-Path ([WildcardPattern]::Escape($InstallDir)) $name) -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (-not (Get-ChildItem -LiteralPath $InstallDir -Force)) { Remove-Item -LiteralPath $InstallDir -Force -ErrorAction SilentlyContinue }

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
