# Makes the download: a folder that runs without installing, zipped, with its SHA-256.
#   scripts\package.ps1                                   builds first
#   scripts\package.ps1 -Exe build\install\Bloodterm.exe  packs an existing build, with the bmux.exe beside it
param(
    [string]$Exe,
    [string]$OutDir
)
$ErrorActionPreference = "Stop"
$build = $Exe  # Loading install.ps1 resets the parameters it also has.
. (Join-Path $PSScriptRoot "install.ps1")

$root = Split-Path $PSScriptRoot
if (-not $OutDir) { $OutDir = Join-Path $root "build" }
if (-not $build) {
    $build = Join-Path $root "build\install\Bloodterm.exe"
    Invoke-BloodtermBuild -RootDir $root -OutExe $build
}
$buildDir = Split-Path (Resolve-Path -LiteralPath $build).ProviderPath
$launcher = Join-Path $buildDir "bmux.exe"

$name = "Bloodterm-win-x64"
$folder = Join-Path $OutDir $name
if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
New-Item -ItemType Directory -Force $folder | Out-Null

Write-BloodtermGuiExe -SourceExe $build -DestExe (Join-Path $folder "bloodterm.exe") -IcoPath (Join-Path $root "assets\bloodterm.ico")
Copy-Item -LiteralPath $launcher (Join-Path $folder "bmux.exe")
Copy-Item -LiteralPath $launcher (Join-Path $folder "bloodterm.com")
Install-BloodtermConpty -DestDir $folder -CacheDir (Join-Path $root "build") -SiblingDir $buildDir -Required
Copy-BloodtermLicenses -SourceRoot $root -DestDir $folder
Copy-Item (Join-Path $PSScriptRoot "install.ps1"), (Join-Path $PSScriptRoot "uninstall.ps1"), (Join-Path $PSScriptRoot "agent-hook.mjs"), (Join-Path $PSScriptRoot "bmux-mcp.mjs") $folder

$zip = "$folder.zip"
if (Test-Path -LiteralPath $zip) { Remove-Item -LiteralPath $zip -Force }
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($folder, $zip, "Optimal", $true)
$hash = (Get-FileHash -LiteralPath $zip).Hash.ToLower()
[IO.File]::WriteAllText("$zip.sha256", "$hash  $name.zip`n")
"$zip"
"SHA-256 $hash"
