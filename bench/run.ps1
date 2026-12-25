<#
.SYNOPSIS
    Interleaved A/B (and A/A) benchmark gate comparing two terminal executables.
.DESCRIPTION
    Measures startup to first shell prompt frame, 20 MB mixed-corpus output throughput,
    typing latency (idle and while a second split pane floods output), and terminal process
    memory (after 5 s idle and after the throughput corpus).

    Each run uses an isolated temporary --config file and a per-run Win32 Job Object so
    user configs and unrelated processes are never touched.
.EXAMPLE
    .\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate .\build\bloodterm.exe -Runs 10
.EXAMPLE
    .\bench\run.ps1 -Baseline C:\path\to\bterm.exe -Candidate C:\path\to\bterm.exe -Runs 5 -Only startup,typing
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Baseline,

    [Parameter(Mandatory = $true)]
    [string]$Candidate,

    [ValidateRange(1, 100)]
    [int]$Runs = 10,

    [string[]]$Only = @(),

    [int]$Seed = 20261224,

    [ValidateRange(1, 200)]
    [int]$CorpusMB = 20,

    [ValidateRange(5, 100)]
    [int]$TypingKeys = 25,

    [ValidateRange(1000, 30000)]
    [int]$IdleWaitMs = 5000,

    [string]$NoiseFile = "",

    [string]$Out = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$benchDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$resultsDir = Join-Path $benchDir "results"
if (-not (Test-Path $resultsDir)) {
    New-Item -ItemType Directory -Path $resultsDir -Force | Out-Null
}

# Resolve and validate executable paths
if (-not (Test-Path -LiteralPath $Baseline)) {
    throw "Baseline executable not found: $Baseline"
}
if (-not (Test-Path -LiteralPath $Candidate)) {
    throw "Candidate executable not found: $Candidate"
}
$basePath = (Resolve-Path -LiteralPath $Baseline).Path
$candPath = (Resolve-Path -LiteralPath $Candidate).Path

# Parse -Only selection
$validGroups = @("startup", "throughput", "typing", "memory")
$selectedGroups = New-Object System.Collections.Generic.HashSet[string]
if ($Only.Count -eq 0) {
    foreach ($g in $validGroups) { [void]$selectedGroups.Add($g) }
} else {
    foreach ($entry in $Only) {
        foreach ($tok in ($entry -split ",")) {
            $t = $tok.Trim().ToLowerInvariant()
            if ($t -eq "" -or $t -eq "all") {
                if ($t -eq "all") {
                    foreach ($g in $validGroups) { [void]$selectedGroups.Add($g) }
                }
                continue
            }
            if ($validGroups -notcontains $t) {
                throw "Unknown -Only metric group '$t'. Valid values: $($validGroups -join ', ')"
            }
            [void]$selectedGroups.Add($t)
        }
    }
}
if ($selectedGroups.Count -eq 0) {
    throw "No metric groups selected."
}

$runStartup = $selectedGroups.Contains("startup")
$runThroughput = $selectedGroups.Contains("throughput")
$runTyping = $selectedGroups.Contains("typing")
$runMemory = $selectedGroups.Contains("memory")

# Default empirical noise floors (%) calibrated from A/A runs of bterm on Windows 10 x64.
# Effective noise per run is max(floor, observed MAD%), and -NoiseFile overrides floors from any A/A JSON.
$noiseFloors = @{
    "startup_prompt_ms"     = 10.0
    "startup_visible_ms"    = 10.0
    "throughput_ms"         = 6.0
    "throughput_mb_s"       = 6.0
    "typing_idle_p50_ms"    = 10.0
    "typing_idle_p95_ms"    = 10.0
    "typing_loaded_p50_ms"  = 12.0
    "typing_loaded_p95_ms"  = 12.0
    "mem_idle_private_mb"   = 2.0
    "mem_idle_ws_mb"        = 3.0
    "mem_corpus_private_mb" = 2.0
    "mem_corpus_ws_mb"      = 3.0
}

if (-not [string]::IsNullOrWhiteSpace($NoiseFile)) {
    if (-not (Test-Path -LiteralPath $NoiseFile)) {
        throw "NoiseFile not found: $NoiseFile"
    }
    $nfJson = Get-Content -LiteralPath $NoiseFile -Raw | ConvertFrom-Json
    if ($null -ne $nfJson.suggested_noise_floors_pct) {
        foreach ($prop in $nfJson.suggested_noise_floors_pct.PSObject.Properties) {
            $noiseFloors[$prop.Name] = [double]$prop.Value
        }
    }
}

# File hashes and sizes
$baseHash = (Get-FileHash -LiteralPath $basePath -Algorithm SHA256).Hash.ToLowerInvariant()
$candHash = (Get-FileHash -LiteralPath $candPath -Algorithm SHA256).Hash.ToLowerInvariant()
$baseSize = (Get-Item -LiteralPath $basePath).Length
$candSize = (Get-Item -LiteralPath $candPath).Length
$isAA = ($basePath.Equals($candPath, [System.StringComparison]::OrdinalIgnoreCase)) -or ($baseHash -eq $candHash)

# Machine details
$osInfo = Get-CimInstance Win32_OperatingSystem
$cpuInfo = Get-CimInstance Win32_Processor | Select-Object -First 1
$gpuInfo = @(Get-CimInstance Win32_VideoController | ForEach-Object {
    [ordered]@{
        name               = $_.Name
        driver_version     = $_.DriverVersion
        current_refresh_hz = $_.CurrentRefreshRate
        resolution         = if ($_.CurrentHorizontalResolution) { "$($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution)" } else { "unknown" }
    }
})

$machineInfo = [ordered]@{
    os_caption      = $osInfo.Caption
    os_version      = $osInfo.Version
    os_build        = $osInfo.BuildNumber
    total_ram_mb    = [math]::Round($osInfo.TotalVisibleMemorySize / 1024.0, 1)
    cpu_name        = $cpuInfo.Name.Trim()
    cpu_cores       = [int]$cpuInfo.NumberOfCores
    cpu_logical     = [int]$cpuInfo.NumberOfLogicalProcessors
    gpus            = $gpuInfo
    powershell      = $PSVersionTable.PSVersion.ToString()
    qpc_frequency   = [System.Diagnostics.Stopwatch]::Frequency
    timestamp_utc   = [DateTime]::UtcNow.ToString("o")
}

# Compile BenchNative.cs in-memory if not already loaded in this session
if (-not ([System.Management.Automation.PSTypeName]"BloodtermBench.Runner").Type) {
    $nativeCs = Join-Path $benchDir "BenchNative.cs"
    if (-not (Test-Path -LiteralPath $nativeCs)) {
        throw "Missing $nativeCs"
    }
    Add-Type -Path $nativeCs
}

# Isolated temporary workspace for this benchmark session
$runId = [DateTime]::Now.ToString("yyyyMMdd-HHmmss") + "-" + ([guid]::NewGuid().ToString("N").Substring(0, 6))
$tmpDir = Join-Path $env:TEMP ("bloodterm_bench_" + $runId)
New-Item -ItemType Directory -Path $tmpDir -Force | Out-Null

# Isolated temporary terminal config (never touches %APPDATA%)
$tmpConfig = Join-Path $tmpDir "bench_config.toml"
$cfgContent = @"
theme = "Blood Dark"
cursor_blink = false
confirm_close = false
shell_integration = false
persist_sessions = false
scrollback_lines = 10000
"@
Set-Content -LiteralPath $tmpConfig -Value $cfgContent -Encoding ASCII

# The same settings for WezTerm. Its tab bar is hidden because the prompt check reads the top rows.
$wezContent = @'
local wezterm = require 'wezterm'
return {
  check_for_updates = false,
  initial_cols = 100,
  initial_rows = 30,
  scrollback_lines = 10000,
  cursor_blink_rate = 0,
  hide_tab_bar_if_only_one_tab = true,
  window_close_confirmation = 'NeverPrompt',
  default_prog = { 'C:\\Windows\\System32\\cmd.exe' },
  keys = {
    { key = 'O', mods = 'CTRL|SHIFT', action = wezterm.action.SplitHorizontal { domain = 'CurrentPaneDomain' } },
  },
}
'@
Set-Content -LiteralPath ([System.IO.Path]::ChangeExtension($tmpConfig, ".lua")) -Value $wezContent -Encoding ASCII

# The same settings for Windows Terminal. Only a portable copy keeps them away from the real ones.
$wtContent = @'
{
  "defaultProfile": "{b3c1f0de-0000-4000-8000-000000000001}",
  "initialCols": 100,
  "initialRows": 30,
  "alwaysShowTabs": false,
  "showTabsInTitlebar": false,
  "compatibility.reloadEnvironmentVariables": false,
  "disabledProfileSources": ["Windows.Terminal.Wsl", "Windows.Terminal.Azure", "Windows.Terminal.PowershellCore", "Windows.Terminal.SSH", "Windows.Terminal.VisualStudio"],
  "profiles": {
    "defaults": { "historySize": 10000 },
    "list": [
      { "guid": "{b3c1f0de-0000-4000-8000-000000000001}", "name": "bench", "commandline": "C:\\Windows\\System32\\cmd.exe" }
    ]
  },
  "actions": [
    { "command": { "action": "splitPane", "split": "right" }, "keys": "ctrl+shift+o" }
  ]
}
'@
foreach ($exe in @($Baseline, $Candidate)) {
    if ([System.IO.Path]::GetFileName($exe) -ne "WindowsTerminal.exe") { continue }
    $wtDir = Split-Path -Parent $exe
    if (-not (Test-Path -LiteralPath (Join-Path $wtDir ".portable"))) {
        throw "Use the portable Windows Terminal: unpack its .zip release and add an empty file named .portable beside WindowsTerminal.exe."
    }
    New-Item -ItemType Directory -Path (Join-Path $wtDir "settings") -Force | Out-Null
    Set-Content -LiteralPath (Join-Path $wtDir "settings\settings.json") -Value $wtContent -Encoding ASCII
}

$helperExe = Join-Path $tmpDir "BenchHelper.exe"
$corpusPath = Join-Path $tmpDir "corpus.bin"
$corpusInfo = $null

function Get-Percentile {
    param([double[]]$Values, [double]$P)
    $arr = @($Values | Sort-Object)
    if ($arr.Count -eq 0) { return [double]::NaN }
    if ($arr.Count -eq 1) { return [double]$arr[0] }
    $rank = ($P / 100.0) * ($arr.Count - 1)
    $lo = [int][math]::Floor($rank)
    $hi = [int][math]::Ceiling($rank)
    if ($lo -eq $hi) { return [double]$arr[$lo] }
    $frac = $rank - $lo
    return [double]($arr[$lo] + ($arr[$hi] - $arr[$lo]) * $frac)
}

function Get-Stats {
    param([double[]]$Values)
    $arr = @($Values | Where-Object { -not [double]::IsNaN($_) -and -not [double]::IsInfinity($_) } | Sort-Object)
    $n = $arr.Count
    if ($n -eq 0) {
        return [ordered]@{
            n = 0; median = $null; p95 = $null; mean = $null; min = $null; max = $null
            iqr = $null; mad_pct = $null; cv_pct = $null
        }
    }
    $med = Get-Percentile -Values $arr -P 50
    $p25 = Get-Percentile -Values $arr -P 25
    $p75 = Get-Percentile -Values $arr -P 75
    $p95 = Get-Percentile -Values $arr -P 95
    $sum = 0.0
    foreach ($v in $arr) { $sum += $v }
    $mean = $sum / $n
    $varSum = 0.0
    $absDevs = New-Object System.Collections.Generic.List[double]
    foreach ($v in $arr) {
        $d = $v - $mean
        $varSum += ($d * $d)
        $absDevs.Add([math]::Abs($v - $med))
    }
    $stddev = if ($n -gt 1) { [math]::Sqrt($varSum / ($n - 1)) } else { 0.0 }
    $mad = Get-Percentile -Values $absDevs.ToArray() -P 50
    $madPct = if ($med -ne 0.0) { (1.4826 * $mad / [math]::Abs($med)) * 100.0 } else { 0.0 }
    $cvPct = if ($mean -ne 0.0) { ($stddev / [math]::Abs($mean)) * 100.0 } else { 0.0 }

    return [ordered]@{
        n       = $n
        median  = [math]::Round($med, 3)
        p95     = [math]::Round($p95, 3)
        mean    = [math]::Round($mean, 3)
        min     = [math]::Round($arr[0], 3)
        max     = [math]::Round($arr[$n - 1], 3)
        iqr     = [math]::Round(($p75 - $p25), 3)
        mad_pct = [math]::Round($madPct, 2)
        cv_pct  = [math]::Round($cvPct, 2)
    }
}

function Get-MannWhitneyPValue {
    param([double[]]$A, [double[]]$B)
    $n1 = $A.Count
    $n2 = $B.Count
    if ($n1 -lt 3 -or $n2 -lt 3) { return 1.0 }

    $all = New-Object System.Collections.Generic.List[object]
    foreach ($v in $A) { $all.Add([pscustomobject]@{ Val = [double]$v; Grp = 0 }) }
    foreach ($v in $B) { $all.Add([pscustomobject]@{ Val = [double]$v; Grp = 1 }) }
    $sorted = @($all | Sort-Object Val)

    $n = $sorted.Count
    $rankSumA = 0.0
    $tieCorr = 0.0
    $i = 0
    while ($i -lt $n) {
        $j = $i
        while (($j + 1) -lt $n -and $sorted[$j + 1].Val -eq $sorted[$i].Val) { $j++ }
        $avgRank = ($i + 1 + $j + 1) / 2.0
        $tieCount = $j - $i + 1
        if ($tieCount -gt 1) {
            $tieCorr += ([double]$tieCount * ($tieCount * $tieCount - 1))
        }
        for ($k = $i; $k -le $j; $k++) {
            if ($sorted[$k].Grp -eq 0) { $rankSumA += $avgRank }
        }
        $i = $j + 1
    }

    $u1 = $rankSumA - ($n1 * ($n1 + 1) / 2.0)
    $meanU = ($n1 * $n2) / 2.0
    $varU = ($n1 * $n2 / 12.0) * (($n + 1.0) - ($tieCorr / ($n * ($n - 1.0))))
    if ($varU -le 0.0) { return 1.0 }
    $z = ([math]::Abs($u1 - $meanU) - 0.5) / [math]::Sqrt($varU)
    if ($z -lt 0.0) { $z = 0.0 }
    # Abramowitz & Stegun 7.1.26 approximation for erfc(z / sqrt(2))
    $x = $z / [math]::Sqrt(2.0)
    $t = 1.0 / (1.0 + 0.3275911 * $x)
    $poly = $t * (0.254829592 + $t * (-0.284496736 + $t * (1.421413741 + $t * (-1.453152027 + $t * 1.061405429))))
    $erfc = $poly * [math]::Exp(-$x * $x)
    return [math]::Min(1.0, [math]::Max(0.0, $erfc))
}

function Compare-Metric {
    param(
        [string]$Key,
        [string]$Label,
        [string]$Unit,
        [double[]]$BaseVals,
        [double[]]$CandVals,
        [bool]$HigherIsBetter = $false
    )
    $sb = Get-Stats -Values $BaseVals
    $sc = Get-Stats -Values $CandVals
    $floorPct = if ($noiseFloors.ContainsKey($Key)) { [double]$noiseFloors[$Key] } else { 8.0 }

    $pctDiff = $null
    $pVal = $null
    $effNoise = $floorPct
    $verdict = "insufficient data"

    if ($sb.n -gt 0 -and $sc.n -gt 0 -and $sb.median -ne 0) {
        $pctDiff = [math]::Round((($sc.median - $sb.median) / $sb.median) * 100.0, 2)
        $sampleSpread = [math]::Max([double]$sb.mad_pct, [double]$sc.mad_pct)
        $effNoise = [math]::Round([math]::Max($floorPct, $sampleSpread), 2)
        $pVal = [math]::Round((Get-MannWhitneyPValue -A $BaseVals -B $CandVals), 4)

        $absDiff = [math]::Abs($pctDiff)
        $sigEnough = ($sb.n -lt 5 -or $sc.n -lt 5 -or $pVal -le 0.05)
        if ($absDiff -le $effNoise -or -not $sigEnough) {
            $verdict = "no difference"
        } elseif ($sb.n -lt 3 -or $sc.n -lt 3) {
            $verdict = "too few runs"
        } elseif (($HigherIsBetter -and $pctDiff -gt 0) -or ((-not $HigherIsBetter) -and $pctDiff -lt 0)) {
            $verdict = "better"
        } else {
            $verdict = "WORSE"
        }
    }

    $suggestedNoise = $floorPct
    if ($null -ne $pctDiff) {
        $spread = [math]::Max([double]$sb.mad_pct, [double]$sc.mad_pct)
        $suggestedNoise = [math]::Round([math]::Max(2.0, [math]::Max([math]::Abs($pctDiff) * 2.0, $spread * 1.5)), 1)
    }

    return [ordered]@{
        key                 = $Key
        label               = $Label
        unit                = $Unit
        higher_is_better    = $HigherIsBetter
        baseline            = $sb
        candidate           = $sc
        pct_diff            = $pctDiff
        mann_whitney_p      = $pVal
        noise_floor_pct     = $floorPct
        effective_noise_pct = $effNoise
        suggested_noise_pct = $suggestedNoise
        verdict             = $verdict
    }
}

# Storage for raw per-run samples
$samples = @{
    baseline = @{
        startup_prompt_ms     = New-Object System.Collections.Generic.List[double]
        startup_visible_ms    = New-Object System.Collections.Generic.List[double]
        throughput_ms         = New-Object System.Collections.Generic.List[double]
        throughput_mb_s       = New-Object System.Collections.Generic.List[double]
        throughput_detail     = New-Object System.Collections.Generic.List[object]
        typing_idle_ms        = New-Object System.Collections.Generic.List[double]
        typing_idle_p50_ms    = New-Object System.Collections.Generic.List[double]
        typing_idle_p95_ms    = New-Object System.Collections.Generic.List[double]
        typing_loaded_ms      = New-Object System.Collections.Generic.List[double]
        typing_loaded_p50_ms  = New-Object System.Collections.Generic.List[double]
        typing_loaded_p95_ms  = New-Object System.Collections.Generic.List[double]
        typing_detail         = New-Object System.Collections.Generic.List[object]
        mem_idle_private_mb   = New-Object System.Collections.Generic.List[double]
        mem_idle_ws_mb        = New-Object System.Collections.Generic.List[double]
        mem_corpus_private_mb = New-Object System.Collections.Generic.List[double]
        mem_corpus_ws_mb      = New-Object System.Collections.Generic.List[double]
        errors                = New-Object System.Collections.Generic.List[string]
    }
    candidate = @{
        startup_prompt_ms     = New-Object System.Collections.Generic.List[double]
        startup_visible_ms    = New-Object System.Collections.Generic.List[double]
        throughput_ms         = New-Object System.Collections.Generic.List[double]
        throughput_mb_s       = New-Object System.Collections.Generic.List[double]
        throughput_detail     = New-Object System.Collections.Generic.List[object]
        typing_idle_ms        = New-Object System.Collections.Generic.List[double]
        typing_idle_p50_ms    = New-Object System.Collections.Generic.List[double]
        typing_idle_p95_ms    = New-Object System.Collections.Generic.List[double]
        typing_loaded_ms      = New-Object System.Collections.Generic.List[double]
        typing_loaded_p50_ms  = New-Object System.Collections.Generic.List[double]
        typing_loaded_p95_ms  = New-Object System.Collections.Generic.List[double]
        typing_detail         = New-Object System.Collections.Generic.List[object]
        mem_idle_private_mb   = New-Object System.Collections.Generic.List[double]
        mem_idle_ws_mb        = New-Object System.Collections.Generic.List[double]
        mem_corpus_private_mb = New-Object System.Collections.Generic.List[double]
        mem_corpus_ws_mb      = New-Object System.Collections.Generic.List[double]
        errors                = New-Object System.Collections.Generic.List[string]
    }
}

$captureBackend = ""

try {
    $needHelper = $runThroughput -or $runTyping -or $runMemory
    if ($needHelper) {
        $helperCs = Join-Path $benchDir "BenchHelper.cs"
        if (-not (Test-Path -LiteralPath $helperCs)) {
            throw "Missing $helperCs"
        }
        $helperSrc = Get-Content -LiteralPath $helperCs -Raw
        Add-Type -TypeDefinition $helperSrc -OutputAssembly $helperExe -OutputType ConsoleApplication
    }

    if ($runThroughput -or $runMemory) {
        $targetBytes = [int64]$CorpusMB * 1024L * 1024L
        Write-Host ("Generating {0} MB deterministic corpus (seed={1})..." -f $CorpusMB, $Seed)
        $genOut = & $helperExe generate $Seed $targetBytes $corpusPath
        if ($LASTEXITCODE -ne 0) {
            throw "Corpus generation failed with exit code $LASTEXITCODE"
        }
        $genKv = @{}
        foreach ($pair in ($genOut -split ";")) {
            $eq = $pair.IndexOf("=")
            if ($eq -gt 0) { $genKv[$pair.Substring(0, $eq)] = $pair.Substring($eq + 1) }
        }
        $corpusInfo = [ordered]@{
            seed          = $Seed
            target_mb     = $CorpusMB
            bytes         = [int64]$genKv["bytes"]
            lines         = [int64]$genKv["lines"]
            sha256        = $genKv["sha256"]
            ascii_bytes   = [int64]$genKv["ascii"]
            sgr_bytes     = [int64]$genKv["sgr"]
            unicode_bytes = [int64]$genKv["unicode"]
        }
    }

    $modeLabel = if ($isAA) { "A/A (noise calibration)" } else { "A/B (comparison)" }
    Write-Host ""
    Write-Host ("=== Bloodterm Benchmark Harness [{0}] ===" -f $modeLabel)
    Write-Host ("Baseline : {0} ({1:N2} MB, sha256:{2})" -f $basePath, ($baseSize / 1MB), $baseHash.Substring(0, 12))
    Write-Host ("Candidate: {0} ({1:N2} MB, sha256:{2})" -f $candPath, ($candSize / 1MB), $candHash.Substring(0, 12))
    Write-Host ("Runs     : {0} interleaved pairs | Metrics: {1}" -f $Runs, (($selectedGroups | Sort-Object) -join ", "))
    Write-Host ("Machine  : {0} ({1}C/{2}T) | {3} | Windows Build {4}" -f $machineInfo.cpu_name, $machineInfo.cpu_cores, $machineInfo.cpu_logical, $gpuInfo[0].name, $machineInfo.os_build)
    Write-Host ""

    function Invoke-SlotRun {
        param([string]$Side, [string]$ExePath, [int]$RunIdx)
        $bucket = $samples[$Side]
        $tag = if ($Side -eq "baseline") { "A" } else { "B" }

        if ($runStartup) {
            $sr = [BloodtermBench.Runner]::MeasureStartup($ExePath, $tmpConfig, $tmpDir)
            if ($sr.CaptureBackend) { $script:captureBackend = $sr.CaptureBackend }
            if ($sr.Ok) {
                $bucket.startup_prompt_ms.Add([double]$sr.PromptMs)
                $bucket.startup_visible_ms.Add([double]$sr.VisibleMs)
                Write-Host ("  [run {0}/{1} {2}] startup: prompt={3:F1}ms visible={4:F1}ms" -f $RunIdx, $Runs, $tag, $sr.PromptMs, $sr.VisibleMs)
            } else {
                $bucket.errors.Add("run $RunIdx startup: $($sr.Error)")
                Write-Warning ("  [run {0}/{1} {2}] startup FAILED: {3}" -f $RunIdx, $Runs, $tag, $sr.Error)
            }
            Start-Sleep -Milliseconds 150
        }

        if ($runThroughput -or $runMemory) {
            $tr = [BloodtermBench.Runner]::MeasureThroughputAndMemory($ExePath, $tmpConfig, $tmpDir, $helperExe, $corpusPath, $tmpDir, 240000)
            if ($tr.CaptureBackend) { $script:captureBackend = $tr.CaptureBackend }
            if ($tr.Ok) {
                if ($runThroughput) {
                    $bucket.throughput_ms.Add([double]$tr.TitleConsumedMs)
                    $bucket.throughput_mb_s.Add([double]$tr.ThroughputMBs)
                    $bucket.throughput_detail.Add([ordered]@{
                        run               = $RunIdx
                        bytes             = $tr.Bytes
                        write_ms          = [math]::Round($tr.WriteMs, 2)
                        cpr_6n_ms         = [math]::Round($tr.Cpr6nMs, 2)
                        cpr_reply         = $tr.CprReply
                        title_consumed_ms = [math]::Round($tr.TitleConsumedMs, 2)
                        frame_rendered_ms = [math]::Round($tr.FrameRenderedMs, 2)
                        throughput_mb_s   = [math]::Round($tr.ThroughputMBs, 3)
                    })
                }
                if ($runMemory -and $tr.PostCorpusPrivateBytes -gt 0) {
                    $bucket.mem_corpus_private_mb.Add($tr.PostCorpusPrivateBytes / 1048576.0)
                    $bucket.mem_corpus_ws_mb.Add($tr.PostCorpusWorkingSetBytes / 1048576.0)
                }
                Write-Host ("  [run {0}/{1} {2}] throughput: consumed={3:F0}ms ({4:F2} MB/s) write={5:F0}ms 6n={6:F0}ms frame={7:F0}ms | post-mem priv={8:F1}MB ws={9:F1}MB" -f `
                    $RunIdx, $Runs, $tag, $tr.TitleConsumedMs, $tr.ThroughputMBs, $tr.WriteMs, $tr.Cpr6nMs, $tr.FrameRenderedMs, `
                    ($tr.PostCorpusPrivateBytes / 1048576.0), ($tr.PostCorpusWorkingSetBytes / 1048576.0))
            } else {
                $bucket.errors.Add("run $RunIdx throughput: $($tr.Error)")
                Write-Warning ("  [run {0}/{1} {2}] throughput FAILED: {3}" -f $RunIdx, $Runs, $tag, $tr.Error)
            }
            Start-Sleep -Milliseconds 150
        }

        if ($runMemory) {
            $mr = [BloodtermBench.Runner]::MeasureIdleMemory($ExePath, $tmpConfig, $tmpDir, $IdleWaitMs)
            if ($mr.Ok) {
                $privMb = $mr.PrivateBytes / 1048576.0
                $wsMb = $mr.WorkingSetBytes / 1048576.0
                $bucket.mem_idle_private_mb.Add($privMb)
                $bucket.mem_idle_ws_mb.Add($wsMb)
                Write-Host ("  [run {0}/{1} {2}] mem_idle({3}ms): priv={4:F1}MB ws={5:F1}MB" -f $RunIdx, $Runs, $tag, $IdleWaitMs, $privMb, $wsMb)
            } else {
                $bucket.errors.Add("run $RunIdx mem_idle: $($mr.Error)")
                Write-Warning ("  [run {0}/{1} {2}] mem_idle FAILED: {3}" -f $RunIdx, $Runs, $tag, $mr.Error)
            }
            Start-Sleep -Milliseconds 150
        }

        if ($runTyping) {
            $ty = [BloodtermBench.Runner]::MeasureTypingLatency($ExePath, $tmpConfig, $tmpDir, $helperExe, $TypingKeys)
            if ($ty.CaptureBackend) { $script:captureBackend = $ty.CaptureBackend }
            if ($ty.Ok) {
                foreach ($v in $ty.IdleSamplesMs) { $bucket.typing_idle_ms.Add([double]$v) }
                $bucket.typing_idle_p50_ms.Add([double]$ty.IdleP50Ms)
                $bucket.typing_idle_p95_ms.Add([double]$ty.IdleP95Ms)
                foreach ($v in $ty.LoadedSamplesMs) { $bucket.typing_loaded_ms.Add([double]$v) }
                $bucket.typing_loaded_p50_ms.Add([double]$ty.LoadedP50Ms)
                $bucket.typing_loaded_p95_ms.Add([double]$ty.LoadedP95Ms)
                $bucket.typing_detail.Add([ordered]@{
                    run                     = $RunIdx
                    loaded_mode             = $ty.LoadedMode
                    left_flood_diff_pixels  = $ty.LeftFloodDiffPixels
                    right_quiet_diff_pixels = $ty.RightQuietDiffPixels
                    idle_p50_ms             = [math]::Round($ty.IdleP50Ms, 2)
                    idle_p95_ms             = [math]::Round($ty.IdleP95Ms, 2)
                    loaded_p50_ms           = [math]::Round($ty.LoadedP50Ms, 2)
                    loaded_p95_ms           = [math]::Round($ty.LoadedP95Ms, 2)
                    idle_samples_ms         = @($ty.IdleSamplesMs | ForEach-Object { [math]::Round($_, 2) })
                    loaded_samples_ms       = @($ty.LoadedSamplesMs | ForEach-Object { [math]::Round($_, 2) })
                })
                Write-Host ("  [run {0}/{1} {2}] typing: idle p50={3:F1}ms p95={4:F1}ms | loaded({5}) p50={6:F1}ms p95={7:F1}ms (flood={8}px quiet={9}px)" -f `
                    $RunIdx, $Runs, $tag, $ty.IdleP50Ms, $ty.IdleP95Ms, $ty.LoadedMode, $ty.LoadedP50Ms, $ty.LoadedP95Ms, $ty.LeftFloodDiffPixels, $ty.RightQuietDiffPixels)
            } else {
                $prefix = if ($ty.Aborted) { "ABORTED" } else { "FAILED" }
                $bucket.errors.Add("run $RunIdx typing ($prefix): $($ty.Error)")
                Write-Warning ("  [run {0}/{1} {2}] typing {3}: {4}" -f $RunIdx, $Runs, $tag, $prefix, $ty.Error)
            }
            Start-Sleep -Milliseconds 150
        }
    }

    for ($r = 1; $r -le $Runs; $r++) {
        if (($r % 2) -eq 1) {
            Invoke-SlotRun -Side "baseline"  -ExePath $basePath -RunIdx $r
            Invoke-SlotRun -Side "candidate" -ExePath $candPath -RunIdx $r
        } else {
            Invoke-SlotRun -Side "candidate" -ExePath $candPath -RunIdx $r
            Invoke-SlotRun -Side "baseline"  -ExePath $basePath -RunIdx $r
        }
    }

    # Build metric comparisons
    $metricDefs = @()
    if ($runStartup) {
        $metricDefs += @{ key = "startup_prompt_ms";     label = "Startup (to shell prompt)"; unit = "ms";   hib = $false }
        $metricDefs += @{ key = "startup_visible_ms";    label = "Startup (window visible)";  unit = "ms";   hib = $false }
    }
    if ($runThroughput) {
        $metricDefs += @{ key = "throughput_ms";         label = "Throughput ($($CorpusMB)MB consumed)"; unit = "ms";   hib = $false }
    }
    if ($runTyping) {
        $metricDefs += @{ key = "typing_idle_p50_ms";    label = "Typing idle p50";           unit = "ms";   hib = $false }
        $metricDefs += @{ key = "typing_idle_p95_ms";    label = "Typing idle p95";           unit = "ms";   hib = $false }
        $metricDefs += @{ key = "typing_loaded_p50_ms";  label = "Typing loaded p50";         unit = "ms";   hib = $false }
        $metricDefs += @{ key = "typing_loaded_p95_ms";  label = "Typing loaded p95";         unit = "ms";   hib = $false }
    }
    if ($runMemory) {
        $metricDefs += @{ key = "mem_idle_private_mb";   label = "Memory idle 5s (private)";  unit = "MB";   hib = $false }
        $metricDefs += @{ key = "mem_idle_ws_mb";        label = "Memory idle 5s (working)";  unit = "MB";   hib = $false }
        $metricDefs += @{ key = "mem_corpus_private_mb"; label = "Memory post-corpus (priv)"; unit = "MB";   hib = $false }
        $metricDefs += @{ key = "mem_corpus_ws_mb";      label = "Memory post-corpus (ws)";   unit = "MB";   hib = $false }
    }

    $comparisons = New-Object System.Collections.Generic.List[object]
    $suggestedFloors = [ordered]@{}
    foreach ($m in $metricDefs) {
        $k = $m.key
        $cmp = Compare-Metric -Key $k -Label $m.label -Unit $m.unit `
            -BaseVals ($samples.baseline[$k].ToArray()) `
            -CandVals ($samples.candidate[$k].ToArray()) `
            -HigherIsBetter $m.hib
        $comparisons.Add($cmp)
        $suggestedFloors[$k] = $cmp.suggested_noise_pct
    }

    # Print readable comparison table
    Write-Host ""
    Write-Host ("Capture backend: {0}" -f $(if ($captureBackend) { $captureBackend } else { "n/a" }))
    Write-Host ""
    $hdr = "{0,-35} | {1,10} {2,10} | {3,10} {4,10} | {5,8} | {6,7} | {7}" -f `
        "Metric", "Base Med", "Base p95", "Cand Med", "Cand p95", "Diff %", "Noise%", "Verdict"
    $sep = ("-" * $hdr.Length)
    Write-Host $hdr
    Write-Host $sep
    foreach ($c in $comparisons) {
        $bm = if ($null -ne $c.baseline.median) { "{0:F2}" -f $c.baseline.median } else { "n/a" }
        $bp = if ($null -ne $c.baseline.p95)    { "{0:F2}" -f $c.baseline.p95 }    else { "n/a" }
        $cm = if ($null -ne $c.candidate.median){ "{0:F2}" -f $c.candidate.median } else { "n/a" }
        $cp = if ($null -ne $c.candidate.p95)   { "{0:F2}" -f $c.candidate.p95 }    else { "n/a" }
        $df = if ($null -ne $c.pct_diff)        { "{0:+0.0;-0.0;0.0}%" -f $c.pct_diff } else { "n/a" }
        $nf = "{0:F1}%" -f $c.effective_noise_pct
        $nameWithUnit = "$($c.label) ($($c.unit))"
        if ($nameWithUnit.Length -gt 35) { $nameWithUnit = $nameWithUnit.Substring(0, 35) }
        Write-Host ("{0,-35} | {1,10} {2,10} | {3,10} {4,10} | {5,8} | {6,7} | {7}" -f `
            $nameWithUnit, $bm, $bp, $cm, $cp, $df, $nf, $c.verdict)
    }

    if ($isAA) {
        Write-Host ""
        Write-Host "--- A/A Noise Summary (Baseline == Candidate) ---"
        $nhdr = "{0,-30} | {1,9} | {2,8} | {3,8} | {4,15}" -f "Metric", "|A/A %|", "BaseMAD%", "CandMAD%", "SuggestedFloor%"
        Write-Host $nhdr
        Write-Host ("-" * $nhdr.Length)
        foreach ($c in $comparisons) {
            $ad = if ($null -ne $c.pct_diff) { "{0:F2}%" -f [math]::Abs($c.pct_diff) } else { "n/a" }
            $bmad = if ($null -ne $c.baseline.mad_pct) { "{0:F2}%" -f $c.baseline.mad_pct } else { "n/a" }
            $cmad = if ($null -ne $c.candidate.mad_pct) { "{0:F2}%" -f $c.candidate.mad_pct } else { "n/a" }
            $sf = "{0:F1}%" -f $c.suggested_noise_pct
            Write-Host ("{0,-30} | {1,9} | {2,8} | {3,8} | {4,15}" -f $c.key, $ad, $bmad, $cmad, $sf)
        }
    }

    # Save JSON report
    if ([string]::IsNullOrWhiteSpace($Out)) {
        $prefix = if ($isAA) { "aa" } else { "ab" }
        $Out = Join-Path $resultsDir ("bench-{0}-{1}.json" -f $prefix, $runId)
    }
    $outParent = Split-Path -Parent $Out
    if (-not [string]::IsNullOrWhiteSpace($outParent) -and -not (Test-Path -LiteralPath $outParent)) {
        New-Item -ItemType Directory -Path $outParent -Force | Out-Null
    }

    $report = [ordered]@{
        schema_version = 1
        mode           = if ($isAA) { "A/A" } else { "A/B" }
        runs           = $Runs
        selected       = @($selectedGroups | Sort-Object)
        capture_backend = $captureBackend
        idle_wait_ms   = $IdleWaitMs
        typing_keys    = $TypingKeys
        corpus         = $corpusInfo
        machine        = $machineInfo
        executables    = [ordered]@{
            baseline  = [ordered]@{ path = $basePath; size_bytes = $baseSize; sha256 = $baseHash }
            candidate = [ordered]@{ path = $candPath; size_bytes = $candSize; sha256 = $candHash }
        }
        summary                    = $comparisons.ToArray()
        suggested_noise_floors_pct = $suggestedFloors
        raw = [ordered]@{
            baseline = [ordered]@{
                startup_prompt_ms     = $samples.baseline.startup_prompt_ms.ToArray()
                startup_visible_ms    = $samples.baseline.startup_visible_ms.ToArray()
                throughput_ms         = $samples.baseline.throughput_ms.ToArray()
                throughput_mb_s       = $samples.baseline.throughput_mb_s.ToArray()
                throughput_detail     = $samples.baseline.throughput_detail.ToArray()
                typing_idle_p50_ms    = $samples.baseline.typing_idle_p50_ms.ToArray()
                typing_idle_p95_ms    = $samples.baseline.typing_idle_p95_ms.ToArray()
                typing_loaded_p50_ms  = $samples.baseline.typing_loaded_p50_ms.ToArray()
                typing_loaded_p95_ms  = $samples.baseline.typing_loaded_p95_ms.ToArray()
                typing_detail         = $samples.baseline.typing_detail.ToArray()
                mem_idle_private_mb   = $samples.baseline.mem_idle_private_mb.ToArray()
                mem_idle_ws_mb        = $samples.baseline.mem_idle_ws_mb.ToArray()
                mem_corpus_private_mb = $samples.baseline.mem_corpus_private_mb.ToArray()
                mem_corpus_ws_mb      = $samples.baseline.mem_corpus_ws_mb.ToArray()
                errors                = $samples.baseline.errors.ToArray()
            }
            candidate = [ordered]@{
                startup_prompt_ms     = $samples.candidate.startup_prompt_ms.ToArray()
                startup_visible_ms    = $samples.candidate.startup_visible_ms.ToArray()
                throughput_ms         = $samples.candidate.throughput_ms.ToArray()
                throughput_mb_s       = $samples.candidate.throughput_mb_s.ToArray()
                throughput_detail     = $samples.candidate.throughput_detail.ToArray()
                typing_idle_p50_ms    = $samples.candidate.typing_idle_p50_ms.ToArray()
                typing_idle_p95_ms    = $samples.candidate.typing_idle_p95_ms.ToArray()
                typing_loaded_p50_ms  = $samples.candidate.typing_loaded_p50_ms.ToArray()
                typing_loaded_p95_ms  = $samples.candidate.typing_loaded_p95_ms.ToArray()
                typing_detail         = $samples.candidate.typing_detail.ToArray()
                mem_idle_private_mb   = $samples.candidate.mem_idle_private_mb.ToArray()
                mem_idle_ws_mb        = $samples.candidate.mem_idle_ws_mb.ToArray()
                mem_corpus_private_mb = $samples.candidate.mem_corpus_private_mb.ToArray()
                mem_corpus_ws_mb      = $samples.candidate.mem_corpus_ws_mb.ToArray()
                errors                = $samples.candidate.errors.ToArray()
            }
        }
    }

    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $Out -Encoding UTF8
    Write-Host ""
    Write-Host ("Saved JSON results to: {0}" -f $Out)
} finally {
    if (Test-Path -LiteralPath $tmpDir) {
        Remove-Item -LiteralPath $tmpDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
