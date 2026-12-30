# Tests install.ps1 and uninstall.ps1 in a temporary folder with stand-in programs.
# Registry writes go to a scratch key, and PATH and the real Start menu are never touched.
#   powershell -ExecutionPolicy Bypass -File scripts\tests\windows-installers.ps1
$ErrorActionPreference = "Stop"

$repo = Split-Path (Split-Path $PSScriptRoot)
$install = Join-Path $repo "scripts\install.ps1"
$uninstall = Join-Path $repo "scripts\uninstall.ps1"
$id = [guid]::NewGuid().ToString("N")
$temp = Join-Path ([IO.Path]::GetTempPath()) "bloodterm-test-$id"
$scratchKey = "Software\BloodtermInstallerTest-$id"
$appKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\Bloodterm"

function Assert { param($Condition, [string]$Message) if (-not $Condition) { throw "FAIL: $Message" } }

# Reads the real registry through .NET, which the scratch drive below does not affect.
function Get-RealState {
    $out = foreach ($path in "Software\Microsoft\Windows\CurrentVersion\Uninstall\Bloodterm", "Software\Classes\AppUserModelId\Bloodterm", "Environment") {
        $key = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey($path)
        if ($key) {
            foreach ($name in $key.GetValueNames() | Sort-Object) { "$path|$name|$($key.GetValue($name, '', 'DoNotExpandEnvironmentNames'))" }
            $key.Close()
        } else { "$path|missing" }
    }
    return $out -join "`n"
}

# Builds a program that prints a version, as bloodterm.exe, bmux.exe and bloodterm.com do.
function New-FakeBuild {
    param([string]$Dir, [string]$Output)
    New-Item -ItemType Directory -Force $Dir | Out-Null
    $source = Join-Path $Dir "fake.cs"
    [IO.File]::WriteAllText($source, "class P { static void Main() { System.Console.WriteLine(`"$Output`"); } }")
    $csc = Join-Path $env:WINDIR "Microsoft.NET\Framework64\v4.0.30319\csc.exe"
    & $csc /nologo "/out:$Dir\Bloodterm.exe" $source | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "csc failed" }
    Remove-Item -LiteralPath $source
    Copy-Item "$Dir\Bloodterm.exe" "$Dir\bmux.exe"
    Copy-Item "$Dir\Bloodterm.exe" "$Dir\bloodterm.com"
    # Beside the build, so install.ps1 does not download them.
    [IO.File]::WriteAllText("$Dir\conpty.dll", "dll")
    [IO.File]::WriteAllText("$Dir\OpenConsole.exe", "exe")
}

$before = Get-RealState
New-Item -ItemType Directory -Force $temp | Out-Null
[Microsoft.Win32.Registry]::CurrentUser.CreateSubKey($scratchKey).Close()
try {
    foreach ($script in Get-ChildItem (Join-Path $repo "scripts") -Recurse -Filter *.ps1) {
        $errors = $null
        [Management.Automation.Language.Parser]::ParseFile($script.FullName, [ref]$null, [ref]$errors) | Out-Null
        Assert ($errors.Count -eq 0) "$($script.Name): $errors"
    }
    "ok: scripts parse"

    # Scripts called from here see this drive instead of the real HKCU:.
    # With -File this scope already has the built-in drive, so take that away first. It only affects this process.
    Remove-PSDrive HKCU -Scope Script -ErrorAction SilentlyContinue
    New-PSDrive -Name HKCU -PSProvider Registry -Root "HKEY_CURRENT_USER\$scratchKey" -Scope Script | Out-Null
    New-Item "HKCU:\Canary" | Out-Null
    $canary = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("$scratchKey\Canary")
    Assert $canary "HKCU: is not redirected, stopping before anything real is written"
    $canary.Close()

    $dir = Join-Path $temp "app dir"
    $menu = Join-Path $temp "menu"
    New-FakeBuild "$temp\v1" "bloodterm 9.8.7"
    New-FakeBuild "$temp\v2" "bloodterm 9.8.8-beta.1"
    New-FakeBuild "$temp\bad" "something else"
    $target = @{ InstallDir = $dir; StartMenu = $menu; SkipPath = $true; Force = $true }

    & $install -Exe "$temp\v1\Bloodterm.exe" @target | Out-Null
    Assert (Test-Path "$dir\licenses\WGPU.md") "WGPU.md was not installed"
    Assert ((Get-ItemProperty $appKey).DisplayVersion -eq "9.8.7") "DisplayVersion after install"
    & $install -Exe "$temp\v2\Bloodterm.exe" @target | Out-Null
    Assert ((Get-ItemProperty $appKey).DisplayVersion -eq "9.8.8-beta.1") "DisplayVersion after upgrade"
    Assert (-not (Get-ChildItem $dir | Where-Object Name -match "\.new$|\.old-")) "upgrade left staging files"
    "ok: install and upgrade report the version of the app"

    $output = & $uninstall @target 3>&1 | Out-String
    Assert (-not (Test-Path $dir)) "uninstall left $((Get-ChildItem $dir -Recurse -ErrorAction SilentlyContinue).FullName)"
    Assert ($output -notmatch "were left there") "uninstall warned: $output"
    Assert (-not (Test-Path "$menu\Bloodterm.lnk")) "uninstall left the shortcut"
    Assert (-not (Test-Path $appKey)) "uninstall left the registry key"
    "ok: uninstall removes everything"

    # As Windows and people run it: its own process, started in the folder it deletes.
    & $install -Exe "$temp\v1\Bloodterm.exe" @target | Out-Null
    $shell = (Get-Process -Id $PID).Path
    $process = Start-Process $shell -WorkingDirectory $dir -WindowStyle Hidden -Wait -PassThru -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$dir\uninstall.ps1`" -InstallDir `"$dir`" -StartMenu `"$menu`" -SkipPath -SkipRegistry -Force"
    Assert ($process.ExitCode -eq 0) "installed uninstall.ps1 exited with $($process.ExitCode)"
    Assert (-not (Test-Path $dir)) "the installed uninstall.ps1 left the folder"
    "ok: the installed uninstall.ps1 removes its own folder"

    # An older version without the list, then one with a license this uninstaller has never heard of.
    & $install -Exe "$temp\v1\Bloodterm.exe" @target | Out-Null
    Remove-Item "$dir\installed-licenses.txt"
    & $uninstall @target 3>&1 | Out-Null
    Assert (-not (Test-Path $dir)) "uninstall without a list left files"
    & $install -Exe "$temp\v1\Bloodterm.exe" @target | Out-Null
    [IO.File]::WriteAllText("$dir\licenses\FUTURE.md", "x")
    [IO.File]::WriteAllText("$dir\mine.txt", "x")
    [IO.File]::WriteAllText("$temp\outside.txt", "x")
    [IO.File]::AppendAllText("$dir\installed-licenses.txt", "FUTURE.md`r`n..\mine.txt`r`n..\..\outside.txt`r`n")
    & $install -Exe "$temp\v2\Bloodterm.exe" @target | Out-Null
    & $uninstall @target 3>&1 | Out-Null
    Assert ((@(Get-ChildItem $dir -Recurse -Force).Name -join ",") -eq "mine.txt") "expected only mine.txt to stay"
    Assert (Test-Path "$temp\outside.txt") "the list reached outside licenses\"
    Remove-Item $dir -Recurse
    "ok: the license list is followed, and the user's files are kept"

    & $install -Exe "$temp\bad\Bloodterm.exe" @target 3>&1 | Out-Null
    Assert ($null -eq (Get-ItemProperty $appKey).DisplayVersion) "DisplayVersion of an unknown version"
    & $uninstall @target 3>&1 | Out-Null
    "ok: an unreadable version does not stop the install"

    # Dot-sourcing loads the functions without installing. Rename-Item is replaced to fail like a locked file.
    . $install
    $file = Join-Path $temp "swap.exe"
    $script:failOld = $false
    function Rename-Item {
        param([string]$LiteralPath, [string]$NewName)
        if ($LiteralPath -like "*.new") { throw "locked by a test." }
        if ($script:failOld -and $LiteralPath -like "*.old-*") { throw "locked too." }
        Microsoft.PowerShell.Management\Rename-Item -LiteralPath $LiteralPath $NewName
    }
    function Invoke-FailingSwap {
        [IO.File]::WriteAllText($file, "old")
        [IO.File]::WriteAllText("$file.new", "new")
        try { Complete-BloodtermStagedFile -StagedPath "$file.new" -Destination $file | Out-Null } catch { return "$_" }
        throw "FAIL: the swap did not report an error"
    }
    $message = Invoke-FailingSwap
    Assert ($message -like "*locked by a test.*") "message was $message"
    Assert ([IO.File]::ReadAllText($file) -eq "old") "the old file is not back"
    Assert (@(Get-ChildItem $temp -Filter "swap.exe*").Count -eq 1) "the swap left files"
    $script:failOld = $true
    $message = Invoke-FailingSwap
    Assert ($message -match "still at (.+)\.$" -and [IO.File]::ReadAllText($Matches[1]) -eq "old") "message was $message"
    "ok: a failed swap puts the old file back"
} finally {
    Remove-PSDrive HKCU -Scope Script -ErrorAction SilentlyContinue
    [Microsoft.Win32.Registry]::CurrentUser.DeleteSubKeyTree($scratchKey, $false)
    Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue
}
Assert ((Get-RealState) -eq $before) "the real registry changed"
"All Windows installer tests passed."
