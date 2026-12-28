<#
.SYNOPSIS
    esp_hosted SDIO RX: keep EVERY frame of a packed read, not only the first.

.DESCRIPTION
    The Tab5's C6 runs the factory slave firmware, which sends in STREAMING
    mode (the slave's default): frames that are queued together arrive as one
    contiguous block. Our host is built in packet mode (RX_NONE), which takes
    one frame per read. The result, measured on bench1 2026-12-28:

      - block <= 1536 bytes: the host queued the first frame and dropped the
        others WITHOUT a log line (400 pairs of small pings: only the second
        lost 43 times, only the first 3 times, 3 log lines);
      - block > 1536 bytes: the recovery patch drained and discarded ALL
        frames ("SDIO RX oversize", 21946 lines in one capture; 1400 B ping
        pairs gave len=2908 = 2 x 1454).

    Up to 10 % of pings were lost, and TCP connects took 1 s or 3 s (the
    peer's retry times). Eleven other devices on the same network lost 1 of 440.

    Why not simply select RX_STREAMING_MODE: that path reallocates its read
    buffers to the size of the stream (up to 26 KB) and asserts on failure.

    THE FIX: split the block. The trailing frames are copied to PSRAM. They
    are only read by the CPU after this point, so they need no DMA memory,
    and the internal DMA pool on this board is down to 1-3 KB at times.
    An oversize block is collected in PSRAM while it is drained, then split
    the same way. If PSRAM is not available the old behaviour remains.

    The totals are logged at most once a minute ("SDIO RX split").

    Idempotent. Needs apply_esp_hosted_sdio_recovery.ps1 first (that script
    runs this one too, because the name matches its glob).

.HOW TO USE
    powershell -ExecutionPolicy Bypass -File tools/patches/apply_esp_hosted_sdio_split_frames.ps1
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
if ($content.Contains("QMX_SDIO_SPLIT_FRAMES")) {
    Write-Host "Already patched (SDIO RX frame split) - nothing to do." -ForegroundColor Green
    exit 0
}

$hunks = @(
# 1. The queue push takes the free function of the buffer it is given.
@(@'
static esp_err_t sdio_push_pkt_to_queue(uint8_t * rxbuff, uint16_t len, uint16_t offset)
{
'@, @'
static esp_err_t sdio_push_pkt_to_queue_ff(uint8_t * rxbuff, uint16_t len, uint16_t offset,
		void (*free_fn)(void *))
{
'@),
@(@'
	buf_handle.free_buf_handle    = sdio_buffer_free;
	buf_handle.payload_len        = len;
'@, @'
	buf_handle.free_buf_handle    = free_fn;
	buf_handle.payload_len        = len;
'@),
# 2. The splitter, and the small-block case.
@(@'
/**
 * These function definitions depend on whether we are in SDIO
 * streaming mode or not.
 */
#if H_SDIO_HOST_RX_MODE != H_SDIO_HOST_STREAMING_MODE
'@, @'
static esp_err_t sdio_push_pkt_to_queue(uint8_t * rxbuff, uint16_t len, uint16_t offset)
{
	return sdio_push_pkt_to_queue_ff(rxbuff, len, offset, sdio_buffer_free);
}

/**
 * These function definitions depend on whether we are in SDIO
 * streaming mode or not.
 */
#if H_SDIO_HOST_RX_MODE != H_SDIO_HOST_STREAMING_MODE
/* QMX_SDIO_SPLIT_FRAMES - see tools/patches/. The slave streams: one read can
 * hold several frames. Copies go to PSRAM; nothing below here needs DMA. */
#define QMX_SPLIT_MAX_STREAM   (64u * (uint32_t)ESP_RX_BUFFER_SIZE)
static uint8_t *qmx_stream_buf = NULL;   /* oversize block, read task only */
static uint8_t *qmx_tail_buf   = NULL;   /* small block's tail, copy task only */

static void qmx_split_free(void *p)
{
	heap_caps_free(p);
}

/* Queue every whole frame in p[0..left). Stops at the first bad header: the
 * position of the next frame is unknown after that. Zero length is padding. */
static void qmx_sdio_push_frames(const uint8_t *p, uint32_t left)
{
	static uint32_t n_frames, n_blocks, n_lost;
	static int64_t  last_log_us;

	n_blocks++;
	while (left >= sizeof(struct esp_payload_header)) {
		struct esp_payload_header hd;
		memcpy(&hd, p, sizeof(hd));      /* p may be unaligned */
		uint32_t len = le16toh(hd.len), offset = le16toh(hd.offset);
		if (!len)
			break;
		if (offset != sizeof(hd) || len > MAX_PAYLOAD_SIZE || len + offset > left) {
			ESP_LOGW(TAG, "SDIO RX split: bad header (len=%lu offset=%lu left=%lu)",
					(unsigned long)len, (unsigned long)offset, (unsigned long)left);
			n_lost++;
			break;
		}
		uint32_t total = len + offset;
		uint16_t vlen = 0, voff = 0;
		uint8_t *f = heap_caps_malloc(total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
		if (f) {
			memcpy(f, p, total);
			if (is_valid_sdio_rx_packet(f, &vlen, &voff)) {
				sdio_push_pkt_to_queue_ff(f, vlen, voff, qmx_split_free);
				n_frames++;
			} else {
				heap_caps_free(f);
				n_lost++;
			}
		} else {
			n_lost++;
		}
		p    += total;
		left -= total;
	}

	int64_t now = esp_timer_get_time();
	if (now - last_log_us > 60000000LL) {
		last_log_us = now;
		ESP_LOGI(TAG, "SDIO RX split: %lu frames kept from %lu packed reads, %lu lost",
				(unsigned long)n_frames, (unsigned long)n_blocks, (unsigned long)n_lost);
	}
}

'@),
@(@'
		ESP_LOGE(TAG, "Dropping packet");
		HOSTED_FREE(buf);
		return ESP_FAIL;
	}

	if (sdio_push_pkt_to_queue(buf, len, offset)) {
		ESP_LOGE(TAG, "Failed to push Rx packet to queue");
		return ESP_FAIL;
	}

	return ESP_OK;
}
'@, @'
		ESP_LOGE(TAG, "Dropping packet");
		HOSTED_FREE(buf);
		return ESP_FAIL;
	}

	/* QMX_SDIO_SPLIT_FRAMES: save what follows the first frame BEFORE the push.
	 * The consumer owns buf after it and may recycle it at once. */
	uint32_t first = (uint32_t)len + offset;
	uint32_t tail  = 0;
	if (buf_len >= first + sizeof(struct esp_payload_header) &&
	    buf_len <= ESP_RX_BUFFER_SIZE) {
		if (!qmx_tail_buf)
			qmx_tail_buf = heap_caps_malloc(ESP_RX_BUFFER_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
		if (qmx_tail_buf) {
			tail = buf_len - first;
			memcpy(qmx_tail_buf, buf + first, tail);
		}
	}

	if (sdio_push_pkt_to_queue(buf, len, offset)) {
		ESP_LOGE(TAG, "Failed to push Rx packet to queue");
		return ESP_FAIL;
	}
	if (tail)
		qmx_sdio_push_frames(qmx_tail_buf, tail);

	return ESP_OK;
}
'@),
# 3. The oversize block: collect while draining, then split.
@(@'
			ESP_LOGW(TAG, "SDIO RX oversize: len=%lu host_cnt=%lu slave_reg=%lu - draining to recover",
					(unsigned long)len_from_slave, (unsigned long)sdio_rx_byte_count,
					(unsigned long)slave_reg);
'@, @'
			/* QMX_SDIO_SPLIT_FRAMES: normally several whole frames, not a fault.
			 * Collected below and split; the warning is only for a real loss. */
			if (!qmx_stream_buf)
				qmx_stream_buf = heap_caps_malloc(QMX_SPLIT_MAX_STREAM,
						MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
			uint32_t host_cnt = sdio_rx_byte_count;
'@),
@(@'
							ESP_LOGE(TAG, "SDIO oversize drain read failed");
							break;
						}
						d_left -= chunk;
'@, @'
							ESP_LOGE(TAG, "SDIO oversize drain read failed");
							break;
						}
						if (qmx_stream_buf)
							memcpy(qmx_stream_buf + drained, sdio_oversize_drain_buf, chunk);
						d_left -= chunk;
'@),
@(@'
			SDIO_DRV_UNLOCK();
			if (!drained)
				g_h.funcs->_h_msleep(1);
			continue;
		}
#endif
'@, @'
			SDIO_DRV_UNLOCK();
			if (qmx_stream_buf && drained == len_from_slave) {
				/* Let the copy task finish the previous read first, so the
				 * frames stay in order. Bounded: order is only a preference. */
				for (int w = 0; w < 50 && double_buf.read_index >= 0; w++)
					g_h.funcs->_h_msleep(1);
				qmx_sdio_push_frames(qmx_stream_buf, drained);
			} else {
				ESP_LOGW(TAG, "SDIO RX oversize: len=%lu host_cnt=%lu slave_reg=%lu - draining to recover",
						(unsigned long)len_from_slave, (unsigned long)host_cnt,
						(unsigned long)slave_reg);
			}
			if (!drained)
				g_h.funcs->_h_msleep(1);
			continue;
		}
#endif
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
Write-Host "Patched sdio_drv.c: every frame of a packed SDIO read is kept." -ForegroundColor Green
Write-Host "  $target"
