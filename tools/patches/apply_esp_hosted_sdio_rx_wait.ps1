<#
.SYNOPSIS
    esp_hosted SDIO RX: the read task waits for the copy task, it does not drop.

.DESCRIPTION
    sdio_read_task() reads a block, then hands it to sdio_data_to_rx_buf_task()
    ("copy task"). If the copy task was still busy with the previous block, the
    stock code logged "task still writing Rx data to queue!" and

      - threw the block away, though the bytes were already taken off the slave;
      - did not free its buffer: the next sdio_rx_get_buffer() overwrites the
        only pointer. 1536 B lost per event until reboot; the pool is in PSRAM
        (apply_esp_hosted_psram.ps1), so this alone is harmless.

    bench1: 0 events in 1424 h before apply_esp_hosted_sdio_split_frames.ps1,
    6 in about 6.5 h after it. With the split the copy task does more per block. Why
    it is sometimes slow is not measured; the wait time is logged for that.

    THE FIX: wait up to QMX_RX_WAIT_MS for the copy task. The SDIO lock is not
    held here, so transmit goes on, and the slave keeps new data in its queue.
    The wait is bounded because an endless one could turn a stalled consumer
    into a dead link. After the limit the block is dropped AND freed.

    Waits are counted; the totals are logged at most once a minute.

    Idempotent. Runs from apply_esp_hosted_sdio_recovery.ps1 too (name glob).

.HOW TO USE
    powershell -ExecutionPolicy Bypass -File tools/patches/apply_esp_hosted_sdio_rx_wait.ps1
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
if ($content.Contains("QMX_SDIO_RX_WAIT")) {
    Write-Host "Already patched (SDIO RX wait) - nothing to do." -ForegroundColor Green
    exit 0
}

$hunks = @(
@(@'
		if (double_buf.read_index < 0) {
			double_buf.read_index = double_buf.write_index;
'@, @'
		/* QMX_SDIO_RX_WAIT - see tools/patches/: the bytes are already off the
		 * slave, so a drop here is a real loss. Wait for the copy task. */
		{
			static uint32_t n_waits, n_drops, max_ms;
			static int64_t  last_log_us;
			if (double_buf.read_index >= 0) {
				int64_t t0 = esp_timer_get_time();
				uint32_t ms = 0;
				while (double_buf.read_index >= 0 && ms < QMX_RX_WAIT_MS) {
					g_h.funcs->_h_msleep(1);
					ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
				}
				n_waits++;
				if (ms > max_ms) max_ms = ms;
				if (double_buf.read_index >= 0) n_drops++;
				if (!last_log_us || t0 - last_log_us > 60000000LL) {
					last_log_us = t0;
					ESP_LOGI(TAG, "SDIO RX wait: %lu waits for the copy task, longest %lu ms, %lu dropped",
							(unsigned long)n_waits, (unsigned long)max_ms, (unsigned long)n_drops);
				}
			}
		}

		if (double_buf.read_index < 0) {
			double_buf.read_index = double_buf.write_index;
'@),
@(@'
			ESP_LOGE(TAG, "task still writing Rx data to queue!");
			// don't send data to task, or update write_index
'@, @'
			ESP_LOGE(TAG, "task still writing Rx data to queue!");
			// don't send data to task, or update write_index
			sdio_rx_free_buffer(rxbuff);   /* QMX_SDIO_RX_WAIT: stock leaked it */
'@),
@(@'
static double_buf_t double_buf;

'@, @'
static double_buf_t double_buf;
#define QMX_RX_WAIT_MS 1000   /* QMX_SDIO_RX_WAIT */

'@)
)

$i = 0
foreach ($h in $hunks) {
    $i++
    $old = $h[0] -replace "`r`n", "`n"
    $new = $h[1] -replace "`r`n", "`n"
    $at = $content.IndexOf($old, [StringComparison]::Ordinal)
    if ($at -lt 0 -or $content.IndexOf($old, $at + 1, [StringComparison]::Ordinal) -ge 0) {
        Write-Host "Hunk $i does not match exactly once - sdio_drv.c may have changed. Nothing written." -ForegroundColor Red
        exit 1
    }
    $content = $content.Substring(0, $at) + $new + $content.Substring($at + $old.Length)
}
[System.IO.File]::WriteAllText($target, $content, $utf8)
Write-Host "Patched sdio_drv.c: the SDIO read task waits for the copy task." -ForegroundColor Green
Write-Host "  $target"
