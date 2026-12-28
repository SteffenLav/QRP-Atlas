<#
.SYNOPSIS
    esp_hosted SDIO RX: put the network stack's copy of each frame in PSRAM.

.DESCRIPTION
    sdio_process_rx_task() copies every WiFi frame with malloc() before it goes
    to lwIP. Blocks below 16 KB come from internal RAM, of which 16-25 KB is
    free on this board. lwIP can hold 32 frames (TCPIP_RECVMBOX_SIZE).

    apply_esp_hosted_sdio_split_frames.ps1 keeps the frames that used to be
    lost, so a burst now reaches this copy. bench1 2026-12-28, flooded with
    tools/sdio_flood.py: internal RAM fell to 811 B. A burst of 17 full frames
    also occurs on a normal network (N0LUF's log).

    The copy is only read by the CPU, and it is released with free(), which
    accepts PSRAM. Falls back to the original malloc if PSRAM is not available.

    Idempotent. Runs after apply_esp_hosted_sdio_copypayload_tolerant.ps1,
    which matches the same line in its stock form (alphabetical order does it).

.HOW TO USE
    powershell -ExecutionPolicy Bypass -File tools/patches/apply_esp_hosted_sdio_rxcopy_psram.ps1
#>

$ErrorActionPreference = "Stop"

$repo   = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$target = Join-Path $repo "managed_components/espressif__esp_hosted/host/drivers/transport/sdio/sdio_drv.c"
if (-not (Test-Path $target)) {
    Write-Host "sdio_drv.c not found at: $target" -ForegroundColor Red
    Write-Host "(managed_components/ not fetched yet - run a build first, then re-run this.)"
    exit 1
}
$utf8 = New-Object System.Text.UTF8Encoding $false
$content = [System.IO.File]::ReadAllText($target, $utf8) -replace "`r`n", "`n"
if ($content.Contains("QMX_SDIO_RXCOPY_PSRAM")) {
    Write-Host "Already patched (SDIO RX copy in PSRAM) - nothing to do." -ForegroundColor Green
    exit 0
}
if (-not $content.Contains("QMX_PANADAPTER_SDIO_COPYPAYLOAD_TOLERANT")) {
    Write-Host "Run apply_esp_hosted_sdio_copypayload_tolerant.ps1 first. Nothing written." -ForegroundColor Red
    exit 1
}
$old = "`t`t`t`tuint8_t * copy_payload = (uint8_t *)g_h.funcs->_h_malloc(buf_handle->payload_len);`n"
$new = @'
				/* QMX_SDIO_RXCOPY_PSRAM - see tools/patches/: a burst of frames
				 * must not empty the internal RAM. free() accepts PSRAM. */
				uint8_t * copy_payload = heap_caps_malloc(buf_handle->payload_len,
						MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
				if (!copy_payload)
					copy_payload = (uint8_t *)g_h.funcs->_h_malloc(buf_handle->payload_len);

'@ -replace "`r`n", "`n"
$at = $content.IndexOf($old, [StringComparison]::Ordinal)
if ($at -lt 0 -or $content.IndexOf($old, $at + 1, [StringComparison]::Ordinal) -ge 0) {
    Write-Host "The copy_payload line does not match exactly once. Nothing written." -ForegroundColor Red
    exit 1
}
$content = $content.Substring(0, $at) + $new + $content.Substring($at + $old.Length)
[System.IO.File]::WriteAllText($target, $content, $utf8)
Write-Host "Patched sdio_drv.c: the RX copy for lwIP is in PSRAM." -ForegroundColor Green
Write-Host "  $target"
