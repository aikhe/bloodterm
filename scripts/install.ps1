# Installs bloodterm for the current user: the app, a Start menu shortcut and the `bloodterm` (and optional `bmux`) commands.
#   scripts\install.ps1                                  builds first (or installs from an extracted release folder)
#   scripts\install.ps1 -Exe build\install\Bloodterm.exe installs an existing build, with bloodterm.com and optional bmux.exe beside it
#   scripts\install.ps1 -SkipBmux                        installs Bloodterm without standalone bmux.exe
#   scripts\install.ps1 -Force                           does not ask when an older version still has shells
# Task Manager shows the name the file was built with, so build it as Bloodterm.exe.
param(
    [string]$Exe,
    [string]$InstallDir = (Join-Path $env:LOCALAPPDATA "Programs\bloodterm"),
    [string]$StartMenu = [Environment]::GetFolderPath("Programs"),
    [switch]$SkipPath,
    [switch]$SkipRegistry,
    [switch]$SkipBmux,
    [switch]$Force
)
$ErrorActionPreference = "Stop"

# Loads native resource and shell P/Invoke helpers once per PowerShell session.
function Ensure-BloodtermTypes {
    if (-not ("Bloodterm.Resources" -as [type])) {
        Add-Type -Namespace Bloodterm -Name Resources -MemberDefinition @'
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr BeginUpdateResource(string file, bool deleteExisting);
[DllImport("kernel32", SetLastError = true)]
public static extern bool UpdateResource(IntPtr update, IntPtr type, IntPtr name, ushort language, byte[] data, int size);
[DllImport("kernel32", SetLastError = true)]
public static extern bool EndUpdateResource(IntPtr update, bool discard);
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr LoadLibraryEx(string file, IntPtr hFile, uint flags);
[DllImport("kernel32", SetLastError = true)]
public static extern bool FreeLibrary(IntPtr module);
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr FindResource(IntPtr module, IntPtr name, IntPtr type);
[DllImport("kernel32", SetLastError = true)]
public static extern IntPtr LoadResource(IntPtr module, IntPtr resInfo);
[DllImport("kernel32", SetLastError = true)]
public static extern IntPtr LockResource(IntPtr resData);
[DllImport("kernel32", SetLastError = true)]
public static extern uint SizeofResource(IntPtr module, IntPtr resInfo);

private static byte[] ReadResource(IntPtr mod, IntPtr type, IntPtr name) {
    IntPtr info = FindResource(mod, name, type);
    if (info == IntPtr.Zero) return null;
    uint size = SizeofResource(mod, info);
    if (size == 0) return null;
    IntPtr loaded = LoadResource(mod, info);
    if (loaded == IntPtr.Zero) return null;
    IntPtr ptr = LockResource(loaded);
    if (ptr == IntPtr.Zero) return null;
    byte[] data = new byte[size];
    System.Runtime.InteropServices.Marshal.Copy(ptr, data, 0, (int)size);
    return data;
}

public static byte[] ExtractIconBytes(string exePath) {
    IntPtr mod = LoadLibraryEx(exePath, IntPtr.Zero, 0x00000002u);
    if (mod == IntPtr.Zero) return null;
    try {
        byte[] group = ReadResource(mod, (IntPtr)14, (IntPtr)1);
        if (group == null || group.Length < 6) return null;
        ushort count = BitConverter.ToUInt16(group, 4);
        if (count == 0 || group.Length < 6 + 14 * count) return null;
        byte[][] images = new byte[count][];
        int total = 6 + 16 * count;
        for (int i = 0; i < count; i++) {
            ushort id = BitConverter.ToUInt16(group, 6 + 14 * i + 12);
            images[i] = ReadResource(mod, (IntPtr)3, (IntPtr)id);
            if (images[i] == null) return null;
            total += images[i].Length;
        }
        byte[] ico = new byte[total];
        Buffer.BlockCopy(group, 0, ico, 0, 6);
        int offset = 6 + 16 * count;
        for (int i = 0; i < count; i++) {
            Buffer.BlockCopy(group, 6 + 14 * i, ico, 6 + 16 * i, 12);
            Buffer.BlockCopy(BitConverter.GetBytes((uint)offset), 0, ico, 6 + 16 * i + 12, 4);
            Buffer.BlockCopy(images[i], 0, ico, offset, images[i].Length);
            offset += images[i].Length;
        }
        return ico;
    } finally {
        FreeLibrary(mod);
    }
}
'@
    }
    if (-not ("Bloodterm.Shell" -as [type])) {
        Add-Type -Namespace Bloodterm -Name Shell -MemberDefinition @'
[DllImport("shell32", CharSet = CharSet.Unicode)]
public static extern void SHChangeNotify(int change, uint flags, string item, string other);
[DllImport("shell32", EntryPoint = "SHChangeNotify")]
public static extern void NotifyAll(int change, uint flags, IntPtr item, IntPtr other);
'@
    }
}

# Builds release binaries for Bloodterm.exe, its bloodterm.com console wrapper, and standalone bmux.exe.
function Invoke-BloodtermBuild {
    param(
        [string]$RootDir,
        [string]$OutExe,
        [switch]$SkipBmux
    )
    New-Item -ItemType Directory -Force (Split-Path $OutExe) | Out-Null
    Push-Location $RootDir
    # As fast as the default release build, but a third smaller. Crash messages lose their source line.
    $small = "--release", "--opt", "s", "--lto", "full", "--strip-blame"
    try {
        blood pkg fetch
        if ($LASTEXITCODE -eq 0) { blood build @small bloodterm.main -o $OutExe }
        if ($LASTEXITCODE -eq 0) { blood build @small launcher.main -o (Join-Path (Split-Path $OutExe) "bloodterm.com") }
        if ($LASTEXITCODE -eq 0 -and -not $SkipBmux) { blood build @small bmux_cli.main -o (Join-Path (Split-Path $OutExe) "bmux.exe") }
    } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "The build failed." }
}

# Writes a copy of Bloodterm.exe marked as a Windows GUI app, optionally embedding its icon.
function Write-BloodtermGuiExe {
    param(
        [string]$SourceExe,
        [string]$DestExe,
        [string]$IcoPath
    )
    # Marks the app as windowed, so Windows does not open a console next to it. Blood has no option for this.
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path -LiteralPath $SourceExe).ProviderPath)
    $subsystem = [BitConverter]::ToInt32($bytes, 0x3C) + 92
    if ($bytes[$subsystem] -notin 2, 3) { throw "$SourceExe is not a Windows program." }
    $bytes[$subsystem] = 2

    New-Item -ItemType Directory -Force (Split-Path $DestExe) | Out-Null
    [IO.File]::WriteAllBytes($DestExe, $bytes)

    if (-not $IcoPath -or -not (Test-Path -LiteralPath $IcoPath)) { return }

    # Stores the icon in the app. Blood has no option for this either.
    Ensure-BloodtermTypes
    $iconType, $groupType, $language = 3, 14, 1033
    $ico = [IO.File]::ReadAllBytes($IcoPath)
    $count = [BitConverter]::ToUInt16($ico, 4)
    $update = [Bloodterm.Resources]::BeginUpdateResource($DestExe, $false)
    if ($update -eq [IntPtr]::Zero) { throw "Could not add the icon." }
    $ok = $true
    $ended = $false
    try {
        $group = [Collections.Generic.List[byte]]::new([byte[]]$ico[0..5])
        for ($i = 0; $i -lt $count; $i++) {
            $entry = 6 + 16 * $i
            $image = [byte[]]::new([BitConverter]::ToInt32($ico, $entry + 8))
            [Array]::Copy($ico, [BitConverter]::ToInt32($ico, $entry + 12), $image, 0, $image.Length)
            if (-not [Bloodterm.Resources]::UpdateResource($update, $iconType, $i + 1, $language, $image, $image.Length)) {
                $ok = $false
                break
            }
            $group.AddRange([byte[]]$ico[$entry..($entry + 11)])
            $group.AddRange([BitConverter]::GetBytes([uint16]($i + 1)))
        }
        if ($ok) {
            $ok = [Bloodterm.Resources]::UpdateResource($update, $groupType, 1, $language, $group.ToArray(), $group.Count)
        }
    } finally {
        $ended = [Bloodterm.Resources]::EndUpdateResource($update, -not $ok)
    }
    if (-not ($ok -and $ended)) {
        Remove-Item -LiteralPath $DestExe -Force -ErrorAction SilentlyContinue
        throw "Could not add the icon."
    }
}

# Swaps a staged .new file into place by moving any running target aside first.
# If the swap fails, the old file goes back.
function Complete-BloodtermStagedFile {
    param(
        [string]$StagedPath,
        [string]$Destination
    )
    $oldPath = $null
    if (Test-Path -LiteralPath $Destination) {
        if ((Get-FileHash -LiteralPath $Destination).Hash -eq (Get-FileHash -LiteralPath $StagedPath).Hash) {
            Remove-Item -LiteralPath $StagedPath -Force
            return $false
        }
        $leaf = Split-Path $Destination -Leaf
        $oldName = "$leaf.old-$([guid]::NewGuid().ToString('N'))"
        Rename-Item -LiteralPath $Destination $oldName
        $oldPath = Join-Path (Split-Path $Destination) $oldName
    }
    try {
        Rename-Item -LiteralPath $StagedPath (Split-Path $Destination -Leaf)
    } catch {
        $reason = $_.Exception.Message
        if ($oldPath) {
            try {
                Rename-Item -LiteralPath $oldPath (Split-Path $Destination -Leaf)
            } catch {
                throw "Could not update ${Destination}: $reason The previous version is still at $oldPath."
            }
        }
        Remove-Item -LiteralPath $StagedPath -Force -ErrorAction SilentlyContinue
        throw "Could not update ${Destination}: $reason"
    }
    if ($oldPath) { Remove-Item -LiteralPath $oldPath -Force -ErrorAction SilentlyContinue }
    return $true
}

# Copies a file into place via a .new staging file so open programs survive updates.
function Install-BloodtermFile {
    param(
        [string]$Source,
        [string]$Destination
    )
    $srcFull = (Resolve-Path -LiteralPath $Source).ProviderPath
    $destDir = Split-Path $Destination
    New-Item -ItemType Directory -Force $destDir | Out-Null
    $destFull = Join-Path (Resolve-Path -LiteralPath $destDir).ProviderPath (Split-Path $Destination -Leaf)
    if ($srcFull.Equals($destFull, [StringComparison]::OrdinalIgnoreCase)) { return $false }

    $staged = "$destFull.new"
    Copy-Item -LiteralPath $srcFull -Destination $staged -Force
    return (Complete-BloodtermStagedFile -StagedPath $staged -Destination $destFull)
}

# Installs Microsoft's newer ConPTY runtime from local siblings or verified NuGet download.
function Install-BloodtermConpty {
    param(
        [string]$DestDir,
        [string]$CacheDir,
        [string]$SiblingDir,
        [switch]$Required
    )
    $localDll = if ($SiblingDir) { Join-Path $SiblingDir "conpty.dll" } else { "" }
    $localConsole = if ($SiblingDir) { Join-Path $SiblingDir "OpenConsole.exe" } else { "" }
    if ($localDll -and (Test-Path -LiteralPath $localDll) -and (Test-Path -LiteralPath $localConsole)) {
        Install-BloodtermFile -Source $localDll -Destination (Join-Path $DestDir "conpty.dll") | Out-Null
        Install-BloodtermFile -Source $localConsole -Destination (Join-Path $DestDir "OpenConsole.exe") | Out-Null
        return
    }

    $consoleVersion = "1.25.261218001"
    $consoleHash = "86e2d70f26646b6d717471d31d3c66651de9c2d96fd3e893a798e1682c9054ed"
    $consoleFiles = "runtimes/win-x64/native/conpty.dll", "build/native/runtimes/x64/OpenConsole.exe"
    $package = Join-Path $CacheDir "conpty-$consoleVersion.zip"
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
                $file = Join-Path $DestDir (Split-Path $entryName -Leaf)
                $staged = "$file.new"
                [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry($entryName), $staged, $true)
                Complete-BloodtermStagedFile -StagedPath $staged -Destination $file | Out-Null
            }
        } finally { $zip.Dispose() }
    } catch {
        if ($Required) { throw }
        Write-Warning "Could not add the newer Windows console: $($_.Exception.Message) Run this again to retry."
    }
}

# Copies LICENSE and licenses\ into the destination folder.
function Copy-BloodtermLicenses {
    param(
        [string]$SourceRoot,
        [string]$DestDir
    )
    if (-not $SourceRoot) { return }
    New-Item -ItemType Directory -Force $DestDir | Out-Null
    $destFullDir = (Resolve-Path -LiteralPath $DestDir).ProviderPath
    $src = Join-Path $SourceRoot "LICENSE"
    $dst = Join-Path $destFullDir "LICENSE"
    if ((Test-Path -LiteralPath $src) -and -not $dst.Equals((Resolve-Path -LiteralPath $src).ProviderPath, [StringComparison]::OrdinalIgnoreCase)) {
        Copy-Item -LiteralPath $src -Destination $dst -Force
    }
    $srcLicenses = Join-Path $SourceRoot "licenses"
    if (Test-Path -LiteralPath $srcLicenses) {
        $dstLicenses = Join-Path $destFullDir "licenses"
        New-Item -ItemType Directory -Force $dstLicenses | Out-Null
        foreach ($item in Get-ChildItem -LiteralPath $srcLicenses -File) {
            $dstFile = Join-Path $dstLicenses $item.Name
            if (-not $item.FullName.Equals($dstFile, [StringComparison]::OrdinalIgnoreCase)) {
                Copy-Item -LiteralPath $item.FullName -Destination $dstFile -Force
            }
        }
    }
}

# Records which files install.ps1 put in licenses\, so uninstall.ps1 can remove them whatever their names are.
# Keeps the names an earlier version recorded, as its files may still be there.
function Write-BloodtermLicenseList {
    param(
        [string]$SourceRoot,
        [string]$DestDir
    )
    $list = Join-Path $DestDir "installed-licenses.txt"
    $names = @(Get-ChildItem -LiteralPath (Join-Path $SourceRoot "licenses") -File -ErrorAction SilentlyContinue | ForEach-Object Name)
    if (Test-Path -LiteralPath $list) { $names += [IO.File]::ReadAllLines($list) }
    [IO.File]::WriteAllLines($list, [string[]]@($names | Where-Object { $_ } | Sort-Object -Unique))
}

# Returns the version the installed app reports, or $null if it can't tell.
function Get-BloodtermVersion {
    param([string]$Dir)
    # bloodterm.com waits for the app and passes its output on.
    $program = "bloodterm.com", "bloodterm.exe" | ForEach-Object { Join-Path $Dir $_ } |
        Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $program) { return $null }
    try { $output = (& $program --version | Out-String).Trim() } catch { return $null }
    if ($output -match "^bloodterm (\d\S*)$") { return $Matches[1] }
    return $null
}

# Returns the first 8 lowercase hex characters of a byte array's SHA-256 hash.
function Get-BloodtermBytesHash8 {
    param([byte[]]$Bytes)
    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($Bytes)) -replace "-", "").Substring(0, 8).ToLower()
    } finally { $sha.Dispose() }
}

if ($MyInvocation.InvocationName -ne '.') {
    $portableExe = Join-Path $PSScriptRoot "bloodterm.exe"
    $isPortable = Test-Path -LiteralPath $portableExe
    $root = if ($isPortable) { $PSScriptRoot } else { Split-Path $PSScriptRoot }

    # Versions before bmux kept their shells in a program of their own, which this one can't open.
    $oldShells = @(Get-ChildItem "\\.\pipe\" -ErrorAction SilentlyContinue | Where-Object Name -like "bloodterm-*-v1").Count -gt 0
    if ($oldShells -and -not $Force) {
        Write-Warning "An older Bloodterm still has shells running. They keep working in windows that are already open, but the new version can't bring them back once you close those windows."
        if ((Read-Host "Install anyway? [y/N]") -notmatch "^y") { return "Nothing was installed." }
    }

    if (-not $Exe) {
        if ($isPortable) {
            $Exe = $portableExe
        } else {
            $Exe = Join-Path $root "build\install\Bloodterm.exe"
            Invoke-BloodtermBuild -RootDir $root -OutExe $Exe -SkipBmux:$SkipBmux
        }
    }

    $resolvedExe = (Resolve-Path -LiteralPath $Exe).ProviderPath
    $exeDir = Split-Path $resolvedExe
    $assetIco = Join-Path $root "assets\icon\bloodterm.ico"
    $hasAssetIco = Test-Path -LiteralPath $assetIco

    $InstallDir = [IO.Path]::GetFullPath($InstallDir).TrimEnd("\")
    if ($StartMenu) { $StartMenu = [IO.Path]::GetFullPath($StartMenu).TrimEnd("\") }

    $target = Join-Path $InstallDir "bloodterm.exe"
    $new = "$target.new"
    New-Item -ItemType Directory -Force $InstallDir | Out-Null

    # Clean up tombstones left behind by earlier updates.
    Get-ChildItem -LiteralPath $InstallDir -File -ErrorAction SilentlyContinue |
        Where-Object Name -match "^((bloodterm\.exe|bloodterm\.com|bmux\.exe|OpenConsole\.exe|conpty\.dll)\.old-[0-9a-f]{32}|(bloodterm|bmux)\.old-[0-9a-f]{32}\.exe)$" |
        Remove-Item -Force -ErrorAction SilentlyContinue

    $hadPreviousExe = Test-Path -LiteralPath $target
    $exeUpdated = $false
    if ($hasAssetIco) {
        Write-BloodtermGuiExe -SourceExe $resolvedExe -DestExe $new -IcoPath $assetIco
        $exeUpdated = Complete-BloodtermStagedFile -StagedPath $new -Destination $target
        $icoBytes = [IO.File]::ReadAllBytes($assetIco)
    } else {
        Write-BloodtermGuiExe -SourceExe $resolvedExe -DestExe $new
        $exeUpdated = Complete-BloodtermStagedFile -StagedPath $new -Destination $target
        Ensure-BloodtermTypes
        $icoBytes = [Bloodterm.Resources]::ExtractIconBytes($target)
    }

    $comSrc = Join-Path $exeDir "bloodterm.com"
    if (Test-Path -LiteralPath $comSrc) {
        # Shells run bloodterm.com before bloodterm.exe. It lets them wait for what Bloodterm prints.
        Install-BloodtermFile -Source $comSrc -Destination (Join-Path $InstallDir "bloodterm.com") | Out-Null
    } else {
        Write-Warning "bloodterm.com was not found next to $resolvedExe; skipping bloodterm.com."
    }

    $bmuxSrc = Join-Path $exeDir "bmux.exe"
    $installedBmux = $false
    if (-not $SkipBmux -and (Test-Path -LiteralPath $bmuxSrc)) {
        Install-BloodtermFile -Source $bmuxSrc -Destination (Join-Path $InstallDir "bmux.exe") | Out-Null
        $installedBmux = $true
    } elseif (-not $SkipBmux) {
        Write-Warning "bmux.exe was not found next to $resolvedExe; skipping bmux.exe."
    }

    # Adds Microsoft's newer console, which runs the shells. Without it bloodterm uses the one built into Windows.
    $cacheDir = if ($isPortable) { $env:TEMP } else { Join-Path $root "build" }
    Install-BloodtermConpty -DestDir $InstallDir -CacheDir $cacheDir -SiblingDir $exeDir

    # Put license files and the uninstaller in the installed folder.
    $licenseRoot = if (Test-Path -LiteralPath (Join-Path $exeDir "LICENSE")) { $exeDir } else { $root }
    Copy-BloodtermLicenses -SourceRoot $licenseRoot -DestDir $InstallDir
    Write-BloodtermLicenseList -SourceRoot $licenseRoot -DestDir $InstallDir
    $uninstallerSrc = Join-Path $PSScriptRoot "uninstall.ps1"
    $installedUninstaller = Join-Path $InstallDir "uninstall.ps1"
    if (Test-Path -LiteralPath $uninstallerSrc) {
        $uSrcFull = (Resolve-Path -LiteralPath $uninstallerSrc).ProviderPath
        $uDstFull = [IO.Path]::GetFullPath($installedUninstaller)
        if (-not $uSrcFull.Equals($uDstFull, [StringComparison]::OrdinalIgnoreCase)) {
            Copy-Item -LiteralPath $uSrcFull -Destination $uDstFull -Force
        }
    }

    # The taskbar remembers a shortcut's picture by the name of its icon file, so a new icon gets a new name.
    $icon = $null
    $iconChanged = $false
    if ($icoBytes -and $icoBytes.Length -gt 0) {
        $iconHash = Get-BloodtermBytesHash8 -Bytes $icoBytes
        $icon = Join-Path $InstallDir "bloodterm-$iconHash.ico"
        $hadSameIcon = Test-Path -LiteralPath $icon
        $oldIcons = @(Get-ChildItem $InstallDir -Filter "bloodterm-*.ico" -ErrorAction SilentlyContinue | Where-Object FullName -ne $icon)
        $iconChanged = (-not $hadSameIcon) -or ($oldIcons.Count -gt 0)
        $oldIcons | Remove-Item -Force -ErrorAction SilentlyContinue
        if (-not $hadSameIcon) { [IO.File]::WriteAllBytes($icon, $icoBytes) }
    }

    $shortcutPath = $null
    if ($StartMenu) {
        New-Item -ItemType Directory -Force $StartMenu | Out-Null
        $shortcutPath = Join-Path $StartMenu "Bloodterm.lnk"
        $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($shortcutPath)
        $shortcut.TargetPath = $target
        $shortcut.WorkingDirectory = $env:USERPROFILE
        $shortcut.IconLocation = if ($icon) { "$icon,0" } else { "$target,0" }
        $shortcut.Save()
    }

    if (-not $SkipRegistry) {
        # The icon on notifications.
        $notifications = "HKCU:\Software\Classes\AppUserModelId\Bloodterm"
        New-Item $notifications -Force | Out-Null
        Set-ItemProperty $notifications DisplayName "Bloodterm"
        if ($icon) { Set-ItemProperty $notifications IconUri $icon }

        # Register in Windows "Installed apps" for the current user.
        $uninstallReg = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Bloodterm"
        New-Item $uninstallReg -Force | Out-Null
        $uninstallCmd = "powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$installedUninstaller`" -InstallDir `"$InstallDir`""
        if ($StartMenu) { $uninstallCmd += " -StartMenu `"$StartMenu`"" }
        $sizeBytes = 0L
        Get-ChildItem -LiteralPath $InstallDir -Recurse -File -ErrorAction SilentlyContinue | Where-Object Name -notmatch "\.old-" | ForEach-Object { $sizeBytes += $_.Length }
        $sizeKb = [int][Math]::Ceiling($sizeBytes / 1024.0)
        Set-ItemProperty $uninstallReg DisplayName "Bloodterm"
        $version = Get-BloodtermVersion -Dir $InstallDir
        if ($version) {
            Set-ItemProperty $uninstallReg DisplayVersion $version
        } else {
            Write-Warning "Could not read the version of Bloodterm, so Windows will not show one in Installed apps."
        }
        Set-ItemProperty $uninstallReg Publisher "Bloodterm"
        Set-ItemProperty $uninstallReg DisplayIcon "$target,0"
        Set-ItemProperty $uninstallReg InstallLocation $InstallDir
        Set-ItemProperty $uninstallReg UninstallString $uninstallCmd
        New-ItemProperty -Path $uninstallReg -Name NoModify -Value 1 -PropertyType DWord -Force | Out-Null
        New-ItemProperty -Path $uninstallReg -Name NoRepair -Value 1 -PropertyType DWord -Force | Out-Null
        New-ItemProperty -Path $uninstallReg -Name EstimatedSize -Value $sizeKb -PropertyType DWord -Force | Out-Null

        Ensure-BloodtermTypes
        $itemChanged, $byPath = 0x2000, 0x0005
        $notifyItems = @($target)
        if ($shortcutPath) { $notifyItems += $shortcutPath }
        foreach ($item in $notifyItems) { [Bloodterm.Shell]::SHChangeNotify($itemChanged, $byPath, $item, $null) }

        # Refresh Windows' global icon cache only when the icon actually changed.
        if ($iconChanged) {
            $searchIcons = Join-Path $env:LOCALAPPDATA "Packages\Microsoft.Windows.Search_cw5n1h2txyewy\LocalState\AppIconCache"
            $iconName = $target -replace "[^A-Za-z0-9]", "_"
            Get-ChildItem $searchIcons -Recurse -File -Filter $iconName -ErrorAction SilentlyContinue |
                Remove-Item -Force -ErrorAction SilentlyContinue
            $iconsChanged, $flush = 0x08000000, 0x1000
            [Bloodterm.Shell]::NotifyAll($iconsChanged, $flush, [IntPtr]::Zero, [IntPtr]::Zero)
        }
    }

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

    $activeHost = @(Get-ChildItem "\\.\pipe\" -ErrorAction SilentlyContinue | Where-Object Name -like "bmux-*-v2").Count -gt 0
    if ($hadPreviousExe -and $exeUpdated -and $activeHost) {
        "Existing sessions keep running on the previous version until they close."
    }

    "Installed $target"
    if ($installedBmux) {
        "Open Bloodterm from the Start menu, or run bloodterm or bmux in a new terminal."
    } else {
        "Open Bloodterm from the Start menu, or run bloodterm in a new terminal."
    }
}
