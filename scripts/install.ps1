# Installs bloodterm for the current user: the app, a Start menu shortcut and the `bloodterm` and `bmux` commands.
#   scripts\install.ps1                                  builds first
#   scripts\install.ps1 -Exe build\install\Bloodterm.exe installs an existing build, with the bmux.exe beside it if any
#   scripts\install.ps1 -Force                           does not ask when an older version still has shells
# Task Manager shows the name the file was built with, so build it as Bloodterm.exe.
param(
    [string]$Exe,
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\bloodterm"),
    [string]$StartMenu = [Environment]::GetFolderPath("Programs"),
    [switch]$SkipPath,
    [switch]$Force
)
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot

# Versions before bmux kept their shells in a program of their own, which this one can't open.
$oldShells = @(Get-ChildItem "\\.\pipe\" | Where-Object Name -like "bloodterm-*-v1").Count -gt 0
if ($oldShells -and -not $Force) {
    Write-Warning "An older Bloodterm still has shells running. They keep working in windows that are already open, but the new version can't bring them back once you close those windows."
    if ((Read-Host "Install anyway? [y/N]") -notmatch "^y") { return "Nothing was installed." }
}

if (-not $Exe) {
    $Exe = Join-Path $root "build\install\Bloodterm.exe"
    New-Item -ItemType Directory -Force (Split-Path $Exe) | Out-Null
    Push-Location $root
    # As fast as the default release build, but a third smaller. Crash messages lose their source line.
    $small = "--release", "--opt", "s", "--lto", "full", "--strip-blame"
    try {
        blood pkg fetch
        if ($LASTEXITCODE -eq 0) { blood build @small bloodterm.main -o $Exe }
        if ($LASTEXITCODE -eq 0) { blood build @small launcher.main -o (Join-Path (Split-Path $Exe) "bmux.exe") }
    } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "The build failed." }
}

# Marks the app as windowed, so Windows does not open a console next to it. Blood has no option for this.
$bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $Exe).ProviderPath)
$subsystem = [BitConverter]::ToInt32($bytes, 0x3C) + 92
if ($bytes[$subsystem] -notin 2, 3) { throw "$Exe is not a Windows program." }
$bytes[$subsystem] = 2

$target = Join-Path $InstallDir "bloodterm.exe"
$new = Join-Path $InstallDir "bloodterm.new.exe"
New-Item -ItemType Directory -Force $InstallDir | Out-Null
[IO.File]::WriteAllBytes($new, $bytes)

# Stores the icon in the app. Blood has no option for this either.
Add-Type -Namespace Bloodterm -Name Resources -MemberDefinition @'
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr BeginUpdateResource(string file, bool deleteExisting);
[DllImport("kernel32", SetLastError = true)]
public static extern bool UpdateResource(IntPtr update, IntPtr type, IntPtr name, ushort language, byte[] data, int size);
[DllImport("kernel32", SetLastError = true)]
public static extern bool EndUpdateResource(IntPtr update, bool discard);
'@
$iconType, $groupType, $language = 3, 14, 1033
$ico = [IO.File]::ReadAllBytes((Join-Path $root "assets\bloodterm.ico"))
$count = [BitConverter]::ToUInt16($ico, 4)
$update = [Bloodterm.Resources]::BeginUpdateResource($new, $false)
$ok = $update -ne [IntPtr]::Zero
$group = [Collections.Generic.List[byte]]::new([byte[]]$ico[0..5])
for ($i = 0; $i -lt $count; $i++) {
    $entry = 6 + 16 * $i
    $image = [byte[]]::new([BitConverter]::ToInt32($ico, $entry + 8))
    [Array]::Copy($ico, [BitConverter]::ToInt32($ico, $entry + 12), $image, 0, $image.Length)
    $ok = $ok -and [Bloodterm.Resources]::UpdateResource($update, $iconType, $i + 1, $language, $image, $image.Length)
    $group.AddRange([byte[]]$ico[$entry..($entry + 11)])
    $group.AddRange([BitConverter]::GetBytes([uint16]($i + 1)))
}
$ok = $ok -and [Bloodterm.Resources]::UpdateResource($update, $groupType, 1, $language, $group.ToArray(), $group.Count)
if (-not ($ok -and [Bloodterm.Resources]::EndUpdateResource($update, $false))) { throw "Could not add the icon." }

# A running program keeps its file open. Windows allows renaming it, so open shells survive an update.
Get-ChildItem $InstallDir -Filter "*.old-*" | Remove-Item -Force -ErrorAction SilentlyContinue
function Move-Aside($path) {
    if (Test-Path -LiteralPath $path) {
        Rename-Item -LiteralPath $path "$([IO.Path]::GetFileNameWithoutExtension($path)).old-$([guid]::NewGuid().ToString('N')).exe"
    }
}
Move-Aside $target
Rename-Item -LiteralPath $new "bloodterm.exe"
$bmux = Join-Path (Split-Path (Resolve-Path -LiteralPath $Exe).ProviderPath) "bmux.exe"
if (Test-Path -LiteralPath $bmux) {
    # Shells run bloodterm.com before bloodterm.exe. It lets them wait for what Bloodterm prints.
    foreach ($command in "bmux.exe", "bloodterm.com") {
        Move-Aside (Join-Path $InstallDir $command)
        Copy-Item -LiteralPath $bmux (Join-Path $InstallDir $command)
    }
}

# Adds Microsoft's newer console, which runs the shells. Without it bloodterm uses the one built into Windows.
$consoleVersion = "1.25.261218001"
$consoleHash = "86e2d70f26646b6d717471d31d3c66651de9c2d96fd3e893a798e1682c9054ed"
$consoleFiles = "runtimes/win-x64/native/conpty.dll", "build/native/runtimes/x64/OpenConsole.exe"
$package = Join-Path $root "build\conpty-$consoleVersion.zip"
try {
    if (-not (Test-Path -LiteralPath $package) -or (Get-FileHash -LiteralPath $package).Hash -ne $consoleHash) {
        New-Item -ItemType Directory -Force (Split-Path $package) | Out-Null
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        $name = "microsoft.windows.console.conpty"
        (New-Object Net.WebClient).DownloadFile("https://api.nuget.org/v3-flatcontainer/$name/$consoleVersion/$name.$consoleVersion.nupkg", $package)
        if ((Get-FileHash -LiteralPath $package).Hash -ne $consoleHash) { throw "The download is not the expected file." }
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    try {
        foreach ($entryName in $consoleFiles) {
            $file = Join-Path $InstallDir (Split-Path $entryName -Leaf)
            [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry($entryName), "$file.new", $true)
            if (Test-Path -LiteralPath $file) {
                if ((Get-FileHash -LiteralPath $file).Hash -eq (Get-FileHash -LiteralPath "$file.new").Hash) {
                    Remove-Item -LiteralPath "$file.new"
                    continue
                }
                Rename-Item -LiteralPath $file "$(Split-Path $file -Leaf).old-$([guid]::NewGuid().ToString('N'))"
            }
            Rename-Item -LiteralPath "$file.new" (Split-Path $file -Leaf)
        }
    } finally { $zip.Dispose() }
} catch {
    Write-Warning "Could not add the newer Windows console: $($_.Exception.Message) Run this again to retry."
}

# The taskbar remembers a shortcut's picture by the name of its icon file, so a new icon gets a new name.
$iconHash = (Get-FileHash (Join-Path $root "assets\bloodterm.ico")).Hash.Substring(0, 8).ToLower()
$icon = Join-Path $InstallDir "bloodterm-$iconHash.ico"
Get-ChildItem $InstallDir -Filter "bloodterm-*.ico" | Where-Object FullName -ne $icon | Remove-Item -Force -ErrorAction SilentlyContinue
[IO.File]::WriteAllBytes($icon, $ico)

$shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $StartMenu "Bloodterm.lnk"))
$shortcut.TargetPath = $target
$shortcut.WorkingDirectory = $env:USERPROFILE
$shortcut.IconLocation = "$icon,0"
$shortcut.Save()

# The icon on notifications.
$notifications = "HKCU:\Software\Classes\AppUserModelId\Bloodterm"
New-Item $notifications -Force | Out-Null
Set-ItemProperty $notifications DisplayName "Bloodterm"
Set-ItemProperty $notifications IconUri $icon

# Windows search keeps its own picture of each app and never renews it, so an update would show the old icon.
$searchIcons = Join-Path $env:LOCALAPPDATA "Packages\Microsoft.Windows.Search_cw5n1h2txyewy\LocalState\AppIconCache"
$iconName = $target -replace "[^A-Za-z0-9]", "_"
Get-ChildItem $searchIcons -Recurse -File -Filter $iconName -ErrorAction SilentlyContinue |
    Remove-Item -Force -ErrorAction SilentlyContinue
Add-Type -Namespace Bloodterm -Name Shell -MemberDefinition @'
[DllImport("shell32", CharSet = CharSet.Unicode)]
public static extern void SHChangeNotify(int change, uint flags, string item, string other);
[DllImport("shell32", EntryPoint = "SHChangeNotify")]
public static extern void NotifyAll(int change, uint flags, IntPtr item, IntPtr other);
'@
$itemChanged, $byPath = 0x2000, 0x0005
foreach ($item in $target, $shortcut.FullName) { [Bloodterm.Shell]::SHChangeNotify($itemChanged, $byPath, $item, $null) }
# Also renews the taskbar button of an open window.
$iconsChanged, $flush = 0x08000000, 0x1000
[Bloodterm.Shell]::NotifyAll($iconsChanged, $flush, [IntPtr]::Zero, [IntPtr]::Zero)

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
"Open Bloodterm from the Start menu, or run bloodterm or bmux in a new terminal."
