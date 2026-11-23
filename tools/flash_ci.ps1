<#
.SYNOPSIS
    Flash a GitHub Actions build onto the Tab5 in one command.

.DESCRIPTION
    Downloads the firmware artifact of a "Build" workflow run and writes it to
    the Tab5 with esptool. No copying or unzipping by hand.

    Run it from the "ESP-IDF 5.4 PowerShell" (it provides Python + esptool):

        cd D:\Documents\claudeqdx\qmx-qdx-panadapter
        .\tools\flash_ci.ps1                 # newest green build of the branch you are on
        .\tools\flash_ci.ps1 -Run 43963652641  # a specific run
        .\tools\flash_ci.ps1 -Port COM5        # if auto-detect picks wrong
        .\tools\flash_ci.ps1 -DryRun           # show what it would do
        .\tools\flash_ci.ps1 -Erase            # CLEAN flash: wipe the whole chip

    Default is a NORMAL flash: settings, WiFi, callsign, memories and the QSO
    log are kept.

    -Erase wipes the ENTIRE 16 MB flash first (esptool --erase-all), so the
    Tab5 starts like new: WiFi name and password, callsign, grid, memory
    channels, the QSO log stored on the Tab5 and any LoTW certificate are
    PERMANENTLY deleted. You must type ERASE to confirm. The microSD card is
    not touched.

    Builds are cached in %TEMP%\qdx-flash\<run> so re-flashing is instant.
#>
param(
    [string]$Run    = "",
    [string]$Branch = "",      # default: the branch this folder is on
    [string]$Port   = "",
    [switch]$Erase,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"
if (-not $Branch) {
    # QDX testing: flash the build of the branch you are on - feat/qdx-iq for
    # my test builds, or your own fix branch after qdx_fix_send.ps1.
    $Branch = (git branch --show-current 2>$null)
    if (-not $Branch) { $Branch = "feat/qdx-iq" }
}
$repo = "mlhammond/qmx-qdx-panadapter"

# --- GitHub CLI (may not be on PATH in an older shell) ------------------
$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source
if (-not $gh) { $gh = "C:\Program Files\GitHub CLI\gh.exe" }
if (-not (Test-Path $gh)) {
    Write-Host "GitHub CLI not found. Install it with:  winget install GitHub.cli" -ForegroundColor Red
    exit 1
}

# --- Python + esptool (from the ESP-IDF PowerShell) ---------------------
$py = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $py) {
    Write-Host "Python not found. Open the 'ESP-IDF 5.4 PowerShell' and run this again." -ForegroundColor Red
    exit 1
}
& $py -m esptool version *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "esptool not found in $py. Open the 'ESP-IDF 5.4 PowerShell' and run this again." -ForegroundColor Red
    exit 1
}

# --- Which build -------------------------------------------------------
if (-not $Run) {
    $json = & $gh run list -R $repo --workflow Build --branch $Branch --status success --limit 1 `
                --json databaseId,headSha,displayTitle,createdAt
    $list = $json | ConvertFrom-Json
    if (-not $list -or $list.Count -eq 0) {
        Write-Host "No successful Build run found on branch '$Branch'." -ForegroundColor Red
        exit 1
    }
    $info = $list[0]
} else {
    $info = & $gh run view $Run -R $repo --json databaseId,headSha,displayTitle,createdAt,conclusion | ConvertFrom-Json
    if ($info.conclusion -ne "success") {
        Write-Host "Run $Run did not succeed (conclusion: $($info.conclusion)) - refusing to flash it." -ForegroundColor Red
        exit 1
    }
}
$runId = "$($info.databaseId)"
$short = $info.headSha.Substring(0, 8)
# QDX testing: right after qdx_fix_send.ps1 the cloud build of your newest
# change may still be running, and the newest GREEN build is an older one.
$local = (git rev-parse HEAD 2>$null)
if (-not $Run -and $local -and $info.headSha -ne $local.Trim()) {
    Write-Host ""
    Write-Host "NOTE: the newest finished build is NOT your latest change." -ForegroundColor Yellow
    Write-Host "  Its cloud build is probably still running (about 15 minutes)." -ForegroundColor Yellow
    Write-Host "  Press Ctrl+C now and try again later, or Enter at the prompt to flash the older one." -ForegroundColor Yellow
}

Write-Host ""
Write-Host "Build to flash:" -ForegroundColor Cyan
Write-Host "  run     $runId"
Write-Host "  commit  $short  $($info.displayTitle)"
Write-Host "  built   $($info.createdAt)"

# --- Download (cached) --------------------------------------------------
$cache = Join-Path $env:TEMP "qdx-flash\$runId"
$args_json = Get-ChildItem -Path $cache -Recurse -Filter flasher_args.json -ErrorAction SilentlyContinue |
             Select-Object -First 1
if (-not $args_json) {
    Write-Host "Downloading firmware..." -ForegroundColor Cyan
    if (Test-Path $cache) { Remove-Item -Recurse -Force $cache }
    & $gh run download $runId -R $repo -D $cache
    if ($LASTEXITCODE -ne 0) { Write-Host "Download failed." -ForegroundColor Red; exit 1 }
    $args_json = Get-ChildItem -Path $cache -Recurse -Filter flasher_args.json | Select-Object -First 1
}
if (-not $args_json) { Write-Host "flasher_args.json missing from the artifact." -ForegroundColor Red; exit 1 }
$dir = $args_json.DirectoryName

# --- Build the esptool command from the build's own flasher_args.json ---
$fa = Get-Content -Raw $args_json.FullName | ConvertFrom-Json
$files = @()
foreach ($p in $fa.flash_files.PSObject.Properties) {
    $f = Join-Path $dir $p.Value
    if (-not (Test-Path $f)) { Write-Host "Missing $($p.Value) in the artifact." -ForegroundColor Red; exit 1 }
    $files += $p.Name
    $files += $f
}
$esp = @("-m", "esptool", "--chip", "esp32p4", "-b", "460800",
         "--before", "default_reset", "--after", "hard_reset")
if ($Port) { $esp += @("-p", $Port) }
$esp += "write_flash"
if ($Erase) { $esp += "--erase-all" }
$esp += $fa.write_flash_args
$esp += $files

Write-Host ""
Write-Host "Before flashing:" -ForegroundColor Yellow
Write-Host "  1. UNPLUG the QDX from the Tab5 (power-cycle it before reconnecting)."
Write-Host "  2. Connect the Tab5 to this PC with a USB-C DATA cable."
Write-Host "  3. Close any serial monitor that is using the Tab5's COM port."
Write-Host ""

if ($Erase) {
    Write-Host "*** CLEAN FLASH: THE WHOLE TAB5 FLASH WILL BE ERASED FIRST ***" -ForegroundColor Red
    Write-Host "  Permanently deleted: WiFi name + password, callsign, grid, memory" -ForegroundColor Red
    Write-Host "  channels, the QSO log stored on the Tab5, any LoTW certificate." -ForegroundColor Red
    Write-Host "  (The microSD card is not touched.) This cannot be undone." -ForegroundColor Red
    Write-Host ""
}

if ($DryRun) {
    Write-Host "DRY RUN - would run:" -ForegroundColor Cyan
    Write-Host "  python $($esp -join ' ')"
    exit 0
}

if ($Erase) {
    $ok = Read-Host "Type ERASE (capitals) to wipe the Tab5 and flash, anything else cancels"
    if ($ok -cne "ERASE") { Write-Host "Cancelled - nothing was erased or flashed."; exit 1 }
} else {
    Read-Host "Press Enter to flash (Ctrl+C to cancel)" | Out-Null
}
& $py @esp
if ($LASTEXITCODE -eq 0) {
    Write-Host ""
    Write-Host "SUCCESS - the Tab5 is restarting on commit $short." -ForegroundColor Green
    Write-Host "Now power-cycle the QDX and plug it into the Tab5's USB-A port."
} else {
    Write-Host ""
    Write-Host "FLASH FAILED. Try: reboot the Tab5, use another (data) cable, close serial monitors," -ForegroundColor Red
    Write-Host "or name the port:  .\tools\flash_ci.ps1 -Port COM5" -ForegroundColor Red
    exit 1
}
