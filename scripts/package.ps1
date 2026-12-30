# Makes the Windows release downloads: a portable zip and (when Inno Setup is available) a Setup .exe,
# each with a .sha256 file.
#   scripts\package.ps1                                   builds first
#   scripts\package.ps1 -Exe build\install\Bloodterm.exe  packs an existing build, with bloodterm.com and bmux.exe beside it
#   scripts\package.ps1 -RequireInstaller                 fails if Inno Setup (ISCC.exe) is not found
#   scripts\package.ps1 -SkipInstaller                    skips building the Setup .exe
param(
    [string]$Exe,
    [string]$OutDir,
    [string]$Version,
    [switch]$RequireInstaller,
    [switch]$SkipInstaller
)
$ErrorActionPreference = "Stop"
$build = $Exe  # Loading install.ps1 resets the parameters it also has.
$ver = $Version
$needInstaller = $RequireInstaller.IsPresent
$noInstaller = $SkipInstaller.IsPresent
. (Join-Path $PSScriptRoot "install.ps1")

$root = Split-Path $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "build" }
if (-not $ver) {
    $argsText = Get-Content -LiteralPath (Join-Path $root "src\cli\args.blood") -Raw
    if ($argsText -match '(?m)^priv const dm_VERSION: str = "([^"]+)"\r?$') {
        $ver = $Matches[1]
    } else {
        throw "Could not read dm_VERSION from src\cli\args.blood"
    }
}
if (-not $build) {
    $build = Join-Path $root "build\install\Bloodterm.exe"
    Invoke-BloodtermBuild -RootDir $root -OutExe $build
}
$buildDir = Split-Path (Resolve-Path -LiteralPath $build).ProviderPath
$comLauncher = Join-Path $buildDir "bloodterm.com"
$bmuxExe = Join-Path $buildDir "bmux.exe"

$name = "bloodterm-$ver-windows-x64"
$folder = Join-Path $OutDir $name
if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
New-Item -ItemType Directory -Force $folder | Out-Null

$icoPath = Join-Path $root "assets\icon\bloodterm.ico"
Write-BloodtermGuiExe -SourceExe $build -DestExe (Join-Path $folder "bloodterm.exe") -IcoPath $icoPath
Copy-Item -LiteralPath $comLauncher (Join-Path $folder "bloodterm.com")
Copy-Item -LiteralPath $bmuxExe (Join-Path $folder "bmux.exe")
Install-BloodtermConpty -DestDir $folder -CacheDir (Join-Path $root "build") -SiblingDir $buildDir -Required
Copy-BloodtermLicenses -SourceRoot $root -DestDir $folder
Copy-Item (Join-Path $PSScriptRoot "install.ps1"), (Join-Path $PSScriptRoot "uninstall.ps1") $folder

$utf8NoBom = [Text.UTF8Encoding]::new($false)

$zip = "$folder.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($folder, $zip, "Optimal", $true)
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLower()
[IO.File]::WriteAllText("$zip.sha256", "$hash  $name.zip`n", $utf8NoBom)
"$zip"
"SHA-256 $hash"

$installerName = ""
if (-not $noInstaller) {
    $iscc = $null
    $isccCmd = Get-Command "ISCC.exe" -ErrorAction SilentlyContinue
    if ($isccCmd) {
        $iscc = $isccCmd.Source
    } else {
        foreach ($cand in @(
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
        )) {
            if ($cand -and (Test-Path -LiteralPath $cand)) {
                $iscc = $cand
                break
            }
        }
    }

    if ($iscc) {
        $issFile = Join-Path $PSScriptRoot "bloodterm.iss"
        $installerBase = "$name-setup"
        $installerPath = Join-Path $OutDir "$installerBase.exe"
        if (Test-Path -LiteralPath $installerPath) { Remove-Item -LiteralPath $installerPath -Force }
        & $iscc `
            "/DAppVersion=$ver" `
            "/DSourceDir=$folder" `
            "/DOutputDir=$OutDir" `
            "/DOutputBaseFilename=$installerBase" `
            "/DIconFile=$icoPath" `
            "/DLicenseFile=$(Join-Path $root 'LICENSE')" `
            $issFile
        if ($LASTEXITCODE -ne 0) { throw "ISCC.exe failed ($LASTEXITCODE)" }
        $installerName = "$installerBase.exe"
        $installerHash = (Get-FileHash -LiteralPath $installerPath -Algorithm SHA256).Hash.ToLower()
        [IO.File]::WriteAllText("$installerPath.sha256", "$installerHash  $installerName`n", $utf8NoBom)
        "$installerPath"
        "SHA-256 $installerHash"
    } elseif ($needInstaller) {
        throw "Inno Setup compiler (ISCC.exe) not found."
    } else {
        Write-Warning "ISCC.exe not found; skipping Windows Setup .exe (install Inno Setup 6 to build it)."
    }
}

if ($env:GITHUB_OUTPUT) {
    $lines = "name=$name`narchive=$name.zip`n"
    if ($installerName) { $lines += "installer=$installerName`n" }
    [IO.File]::AppendAllText($env:GITHUB_OUTPUT, $lines, $utf8NoBom)
}
