# Standing patch - SPIFFS, components/spiffs: spiffs_check.c and esp_spiffs.c.
#
# WHY (T248, 2026-12-31): a reset while a file is being deleted (the diag log
# rotation does that every 128 KB) loses its pages for ever. SPIFFS_check()
# removes the index header and the pages that header lists; the other pages
# stay allocated, belong to no file, and no later check or gc can free them.
# bench1 lost 378 KB of 934 KB that way and refused an 80 KB QSO log import.
#
# WHAT: qmx_spiffs_free_lost_pages("storage", &pages), called once at the start
# by adif_log_init(), after the check and before any file is open. It frees
# each page whose object has no live index header. An object with a header that
# cannot be judged (id mismatch) is kept, a read error stops it before the first
# delete, and an open file refuses it. A cut half way is finished at the next start.
#
# Host replay (tools/spiffs_host/orphan.c). Edits the pinned IDF tree: an IDF
# reinstall wipes it. Idempotent, marker-guarded per file.
$ErrorActionPreference = "Stop"
if (-not $env:IDF_PATH) { Write-Error "IDF_PATH not set - run this from an activated ESP-IDF environment."; exit 1 }

$core = @'
// QMX patch, see tools/patches/apply_spiffs_free_lost_pages.ps1
s32_t qmx_spiffs_free_lost(spiffs *fs, u32_t *freed) {
  s32_t res = SPIFFS_OK;
  *freed = 0;
  SPIFFS_API_CHECK_CFG(fs);
  SPIFFS_API_CHECK_MOUNT(fs);
  SPIFFS_LOCK(fs);
  spiffs_fd *fds = (spiffs_fd *)fs->fd_space;
  for (u32_t i = 0; i < fs->fd_count; i++) {
    if (fds[i].file_nbr != 0) {
      SPIFFS_UNLOCK(fs);
      return SPIFFS_ERR_CONFLICTING_NAME;   // a file is open: not now
    }
  }
  // one bit per object id: it has an index header, so it is a file
  u8_t *live = (u8_t *)calloc(1, 0x8000 / 8);
  if (!live) {
    SPIFFS_UNLOCK(fs);
    return SPIFFS_ERR_INTERNAL;
  }
  const u32_t entries = SPIFFS_PAGES_PER_BLOCK(fs) - SPIFFS_OBJ_LOOKUP_PAGES(fs);
  for (int pass = 0; pass < 2 && res == SPIFFS_OK; pass++) {
    for (u32_t bix = 0; bix < fs->block_count && res == SPIFFS_OK; bix++) {
      for (u32_t e = 0; e < entries; e++) {
        spiffs_obj_id lu;
        res = _spiffs_rd(fs, SPIFFS_OP_T_OBJ_LU | SPIFFS_OP_C_READ, 0,
            SPIFFS_BLOCK_TO_PADDR(fs, bix) + e * sizeof(spiffs_obj_id), sizeof(lu), (u8_t *)&lu);
        if (res != SPIFFS_OK) break;
        if (lu == SPIFFS_OBJ_ID_FREE) break;          // all later entries are free too
        if (lu == SPIFFS_OBJ_ID_DELETED) continue;
        const u32_t id = lu & ~SPIFFS_OBJ_ID_IX_FLAG;
        const spiffs_page_ix pix = SPIFFS_OBJ_LOOKUP_ENTRY_TO_PIX(fs, bix, e);
        if (pass == 0) {
          if ((lu & SPIFFS_OBJ_ID_IX_FLAG) == 0) continue;
          spiffs_page_header h;
          res = _spiffs_rd(fs, SPIFFS_OP_T_OBJ_IX | SPIFFS_OP_C_READ, 0,
              SPIFFS_PAGE_TO_PADDR(fs, pix), sizeof(h), (u8_t *)&h);
          if (res != SPIFFS_OK) break;
          const int removed = (h.flags & SPIFFS_PH_FLAG_DELET) == 0 || (h.flags & SPIFFS_PH_FLAG_IXDELE) == 0;
          if (h.obj_id != lu || (h.span_ix == 0 && !removed)) live[id / 8] |= 1 << (id % 8);
        } else if (!(live[id / 8] & (1 << (id % 8)))) {
          res = spiffs_page_delete(fs, pix);
          if (res != SPIFFS_OK) break;
          (*freed)++;
        }
      }
    }
  }
  free(live);
  SPIFFS_UNLOCK(fs);
  return res;
}

'@ -replace "`r`n", "`n"

$wrap = @'
// QMX patch, see tools/patches/apply_spiffs_free_lost_pages.ps1
extern s32_t qmx_spiffs_free_lost(spiffs *fs, u32_t *freed);
esp_err_t qmx_spiffs_free_lost_pages(const char* partition_label, int *pages)
{
    int index;
    *pages = 0;
    if (esp_spiffs_by_label(partition_label, &index) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    u32_t freed = 0;
    s32_t res = qmx_spiffs_free_lost(_efs[index]->fs, &freed);
    *pages = (int)freed;
    if (res != SPIFFS_OK) {
        ESP_LOGE(TAG, "free lost pages failed, %" PRId32, res);
        return ESP_FAIL;
    }
    return ESP_OK;
}


'@ -replace "`r`n", "`n"

$files = @(
  @("components/spiffs/spiffs/src/spiffs_check.c", @(
    @("#include `"spiffs_nucleus.h`"`n", "#include `"spiffs_nucleus.h`"`n#include <stdlib.h>   // QMX patch: calloc`n"),
    @("#endif // !SPIFFS_READ_ONLY`n", ($core + "#endif // !SPIFFS_READ_ONLY`n")))),
  @("components/spiffs/esp_spiffs.c", @(,
    @("esp_err_t esp_spiffs_gc(const char* partition_label, size_t size_to_gc)`n", ($wrap.TrimEnd("`n") + "`n`nesp_err_t esp_spiffs_gc(const char* partition_label, size_t size_to_gc)`n"))))
)
foreach ($f in $files) {
    $target = Join-Path $env:IDF_PATH $f[0]
    if (-not (Test-Path $target)) { Write-Error "not found: $target"; exit 1 }
    $src = (Get-Content -Raw -Encoding UTF8 $target) -replace "`r`n", "`n"
    if ($src -match "qmx_spiffs_free_lost") {
        Write-Host "spiffs free lost pages: $($f[0]) already patched." -ForegroundColor Green
        continue
    }
    foreach ($e in $f[1]) {
        if (([regex]::Matches($src, [regex]::Escape($e[0]))).Count -ne 1) { Write-Error "anchor not found once - upstream changed, re-check by hand: $($e[0])"; exit 1 }
        $src = $src.Replace($e[0], $e[1])
    }
    [System.IO.File]::WriteAllText($target, $src, (New-Object System.Text.UTF8Encoding $false))
    Write-Host "Patched $($f[0]): lost pages can be freed at the start." -ForegroundColor Green
}
