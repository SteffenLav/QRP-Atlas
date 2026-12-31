# Standing patch - SPIFFS garbage collector, components/spiffs/spiffs/src/spiffs_gc.c.
#
# WHY (T265, 2026-12-31): stock picks the block to clean mostly by ERASE AGE
# (weight 50, against 5 per deleted page and -1 per live page). So the space
# check before a QSO log edit cleaned old blocks full of live data, moved the
# data and gained nothing. Measured on bench1: 6.5-44 s of space check for an
# edit that then writes for 0.6-1.2 s.
#
# WHAT: a flag, set only by spiffs_guard_reserve(). While it is set, the block
# with the most to gain is cleaned, age is ignored, and a block with nothing
# deleted is never a candidate. All other collecting keeps the stock wear
# levelling. qmx_spiffs_gc_gained = free pages the last check gained, so the
# caller can stop when more cleaning gives nothing.
#
# Host replay (tools/spiffs_host/README.md). Edits the pinned IDF tree: an IDF
# reinstall wipes it. Idempotent, marker-guarded.
$ErrorActionPreference = "Stop"
if (-not $env:IDF_PATH) { Write-Error "IDF_PATH not set - run this from an activated ESP-IDF environment."; exit 1 }
$target = Join-Path $env:IDF_PATH "components/spiffs/spiffs/src/spiffs_gc.c"
if (-not (Test-Path $target)) { Write-Error "not found: $target"; exit 1 }
$src = (Get-Content -Raw -Encoding UTF8 $target) -replace "`r`n", "`n"
if ($src -match "qmx_spiffs_gc_prefer_dirty") {
    Write-Host "spiffs gc prefer-dirty: already patched." -ForegroundColor Green
    exit 0
}
$edits = @(
  @("#include `"spiffs_nucleus.h`"`n",
    "#include `"spiffs_nucleus.h`"`n`n// QMX patch, see tools/patches/apply_spiffs_gc_prefer_dirty.ps1`nvolatile int qmx_spiffs_gc_prefer_dirty;`nvolatile int qmx_spiffs_gc_gained;`n"),
  @('spiffs_gc_find_candidate(fs, &cands, &count, free_pages <= 0);',
    'spiffs_gc_find_candidate(fs, &cands, &count, free_pages <= 0 || qmx_spiffs_gc_prefer_dirty);'),
  @('if (res == SPIFFS_OK /*&& deleted_pages_in_block > 0*/) {',
    'if (res == SPIFFS_OK && !(qmx_spiffs_gc_prefer_dirty && deleted_pages_in_block == 0)) {'),
  @("  int tries = 0;`n`n  if (fs->free_blocks > 3 &&",
    "  int tries = 0;`n  const s32_t qmx_free0 = free_pages;`n  qmx_spiffs_gc_gained = 0;`n`n  if (fs->free_blocks > 3 &&"),
  @("  if ((s32_t)len > free_pages*(s32_t)SPIFFS_DATA_PAGE_SIZE(fs)) {`n    res = SPIFFS_ERR_FULL;",
    "  qmx_spiffs_gc_gained = free_pages - qmx_free0;`n  if ((s32_t)len > free_pages*(s32_t)SPIFFS_DATA_PAGE_SIZE(fs)) {`n    res = SPIFFS_ERR_FULL;")
)
foreach ($e in $edits) {
    if (([regex]::Matches($src, [regex]::Escape($e[0]))).Count -ne 1) { Write-Error "anchor not found once - upstream changed, re-check by hand: $($e[0])"; exit 1 }
    $src = $src.Replace($e[0], $e[1])
}
[System.IO.File]::WriteAllText($target, $src, (New-Object System.Text.UTF8Encoding $false))
Write-Host "Patched spiffs_gc.c: a space check cleans the dirtiest blocks." -ForegroundColor Green
Write-Host "  $target"
