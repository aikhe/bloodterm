# Installs bloodterm for the current user: the app, a Start menu shortcut and the `bloodterm` command.
#   scripts\install.ps1                          builds first
#   scripts\install.ps1 -Exe build\bloodterm.exe installs an existing build
param(
    [string]$Exe,
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\bloodterm"),
    [string]$StartMenu = [Environment]::GetFolderPath("Programs"),
    [switch]$SkipPath
)
$ErrorActionPreference = "Stop"

if (-not $Exe) {
    $root = Split-Path $PSScriptRoot
    $Exe = Join-Path $root "build\bloodterm-install.exe"
    Push-Location $root
    try { blood build --dev bloodterm.main -o $Exe } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "The build failed." }
}

# Marks the app as windowed, so Windows does not open a console next to it. Blood has no option for this.
$bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Exe).ProviderPath)
$subsystem = [BitConverter]::ToInt32($bytes, 0x3C) + 92
if ($bytes[$subsystem] -notin 2, 3) { throw "$Exe is not a Windows program." }
$bytes[$subsystem] = 2

# A running bloodterm keeps its file open. Windows allows renaming it, so open shells survive an update.
$target = Join-Path $InstallDir "bloodterm.exe"
New-Item -ItemType Directory -Force $InstallDir | Out-Null
Get-ChildItem $InstallDir -Filter "bloodterm.old-*.exe" | Remove-Item -Force -ErrorAction SilentlyContinue
if (Test-Path -LiteralPath $target) {
    Rename-Item -LiteralPath $target "bloodterm.old-$([guid]::NewGuid().ToString('N')).exe"
}
[IO.File]::WriteAllBytes($target, $bytes)

$shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $StartMenu "Bloodterm.lnk"))
$shortcut.TargetPath = $target
$shortcut.WorkingDirectory = $env:USERPROFILE
$shortcut.Save()

if (-not $SkipPath) {
    # Read unexpanded, so entries such as %LOCALAPPDATA%\... stay as they are.
    $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Environment", $true)
    $path = [string]$key.GetValue("Path", "", "DoNotExpandEnvironmentNames")
    $entries = $path -split ";" | ForEach-Object { [Environment]::ExpandEnvironmentVariables($_).TrimEnd("\") }
    if ($entries -notcontains $InstallDir.TrimEnd("\")) {
        $key.SetValue("Path", (($path.TrimEnd(";"), $InstallDir) -ne "" -join ";"), "ExpandString")
        # Setting any variable this way tells open programs that the environment changed.
        [Environment]::SetEnvironmentVariable("BLOODTERM_INSTALL", $null, "User")
    }
    $key.Close()
}

"Installed $target"
"Open Bloodterm from the Start menu, or run bloodterm in a new terminal."
