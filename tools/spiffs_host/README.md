# SPIFFS host replay

Runs the real IDF v5.4.4 SPIFFS sources on the PC, with the Tab5 `storage`
partition's configuration (1 MB, 4 KB blocks, 256 B pages, write cache on,
`CONFIG_SPIFFS_GC_MAX_RUNS=32`), under the firmware's write pattern: the diag
persist task, QSO appends, reboots (mount, gc 64 KB, check).

It is the evidence behind `main/util/spiffs_guard.h` and the "never truncate"
rule in `main/adif/adif_log.c`. Re-run it before changing how anything writes
to SPIFFS.

## Build

```bash
S=/c/esp/v5.4.4/esp-idf/components/spiffs/spiffs/src
gcc -O2 -w -Iinc -I/c/esp/v5.4.4/esp-idf/components/spiffs/include -I$S -o sim.exe sim.c $S/*.c
gcc -O2 -w -Iinc -I/c/esp/v5.4.4/esp-idf/components/spiffs/include -I$S -o trunc.exe trunc.c $S/*.c
```

## Run

`sim.exe MODE ticks_per_qso boot_every_ticks attempts diag_bytes_per_tick compact yield_at`

- MODE 0: v1.26.2 append (fsync result ignored)
- MODE 4: checked commit only
- MODE 6: reserve check (`SPIFFS_gc(len)`) before every append
- MODE 7: the firmware rule as built, incl. the fragment cut (FRAG_AT=n injects one)

Env: `REC` record bytes, `STEP=1` integrity check after every operation.
`matrix6.sh` / `matrix7.sh` run the scenario matrices.

`trunc.exe` isolates `SPIFFS_ftruncate` vs an admitted copy + rename
(`COPYCUT=1`), with (`1`) or without (`0`) a remount in between.

## rot.exe - QSO log rotation under power cuts (2026-11-13)

Compiles the real `main/adif/adif_rotate.c`. The SD archive is a RAM file
with FAT semantics. Cuts power at every flash program/erase and archive write
(stride = first arg), then cold-boots: mount, gc 64 KB, check, qso.tmp
recovery, exactly as `adif_log_init()` does.

```bash
gcc -O2 -w -Iinc -I../../main/adif -I/c/esp/v5.4.4/esp-idf/components/spiffs/include -I$S \
    -o rot.exe rot.c ../../main/adif/adif_rotate.c $S/*.c
./rot.exe 7            # rotation scenarios
BASE=1 ./rot.exe 3     # baseline: the same sweep, no rotation
```

Env: `NOHALF=1` clean cut (default: the cut page is half programmed),
`NOCHECK=1` skip SPIFFS_check at boot, `START=k` first cut, `DBGB=1` print
file sizes at each boot step.

⛔ After a cut, never `SPIFFS_unmount()`: it flushes the write cache, i.e.
writes flash after the power died. The first version did, and counted its
own writes as losses.

| What (stride 7 / 3) | Result |
|---|---|
| rotation: 9 scenarios, 1,956 cuts | archive + device log exact after recovery in all cases where SPIFFS kept qso.adi; 0 writes failing after a passed reserve |
| rotation: qso.adi deleted by boot check | 9 cuts (torn page) / 17 (clean), 0.5-0.9 % |
| full partition at the rewrite | ROT_FULL, nothing lost, move finished when space returned |
| foreign archive / archive missing | MISMATCH, nothing touched |
| upload cursor 50 / 0 | 89 / 139 records held, not moved |
| **BASELINE, no rotation, 1,930 cuts** | **qso.adi missing after boot in 168 (torn) / 193 (clean), ~9-10 %** |
| baseline without boot check | 0 missing, 332 UNREADABLE |

⛔ The baseline is the finding: a power cut during ANY SPIFFS write (diag
tick, QSO append, their gc) leaves qso.adi unreadable in ~17 % of cuts; boot
`SPIFFS_check` repairs about half and DELETES the file in the rest. This is
the shipped firmware's behaviour, not the rotation's. Not yet seen in the
field; the model (writes stop at the cut, RAM state lost) is the standard one.

### Baseline by cause (`BASE=1`, stride 3, torn page; env RECS, DIAG, DUAL)

| Write in progress at the cut | cuts | qso.adi missing after boot |
|---|---|---|
| diag log write (gc moves qso.adi pages) | 1,172 | 96 |
| QSO reserve gc | 220 | 53 |
| QSO append | 182 | 18 |
| diag rotate | 356 | 1 |

| Variant | cuts | log lost (missing) |
|---|---|---|
| as shipped | 1,930 | 168 |
| no diag log on the partition (`DIAG=0`) | 183 | 8 (4 %) |
| two copies, qso.adi + qso.bak (`DUAL=1`) | 2,163 | 0 |
| two copies, no diag (`DUAL=1 DIAG=0`) | 366 | 6 - both copies gone together |

Two copies on one SPIFFS can die together: not a guarantee.

## Results (2026-11-13)

| What | Result |
|---|---|
| v1.26.2, 300 B records, full partition | file index corrupted in 8 of 8 scenarios |
| reserve check before every append (MODE 6) | 0 corrupt in 32 scenarios, 150-600 B records |
| `SPIFFS_ftruncate` then one append | file broken for 16-43 of 109 sizes, all >= ~330 KB |
| admitted copy + rename | 0 broken in 418 cuts |
| clear at the wall | full capacity again (3,276 more QSOs) |
| firmware rule as built (MODE 7), 72 scenarios incl. injected fragments | 0 corrupt, 0 writes failing after a passed check; 55 reached refusal |
| MODE 7 with the first, `truncate`-based fragment cut | 15 of 72 broke - all of them the cut |

## orphan.exe - space lost when a reset lands in a file delete (2026-12-28)

Build like sim.exe with `-O0` (setjmp keeps its loop variables in memory).
`./orphan.exe 7` cuts the delete of a 128 KB file at every 7th flash write.

- SPIFFS deletes a file from its end and marks the index header first. After
  the cut, SPIFFS_check removes that header and the pages it lists (~104
  DELETE PAGE lines). The other index pages and their data stay allocated,
  belong to no file, and no later boot can free them: spiffs_delete_obj_lazy()
  looks for the header that is gone and returns OK. The boot log then prints
  DELETE BAD FILE for the same ids for ever.
- 109 of 151 cuts lost space, up to 106 KB each. qso.adi was never damaged.
- `qmx_spiffs_free_lost()` (tools/patches/apply_spiffs_free_lost_pages.ps1) frees
  every page of an object without a header: 151 of 151 clean, all files intact.
  In the firmware since 2026-12-31, once per start, from adif_log_init().

`lost.exe IMAGE [stride]` runs the same code on a real `storage` image
(esptool read_flash 0x820000 0x100000). bench1, 2026-12-31: 1507 pages (377 KB)
freed, six files unchanged. 232 cuts during the clean-up: nothing changed, nothing
left. 211 cuts during normal writes: the clean-up changed no file. An open file
makes it refuse.

## edit.exe - a log edit on a used partition (2026-12-30)

Gyula HA3HZ: every log edit refused with 500 KB free. One `SPIFFS_gc()` cleans
32 blocks at most. `LOOP=0` is v2.5.1, `LOOP=1` is `spiffs_guard_reserve()` now.
Env: `NQ` QSOs in the log, `PER` diag bytes per QSO, `HIST` QSOs per boot, `SEED`.

```bash
gcc -O2 -w -Iinc -I/c/esp/v5.4.4/esp-idf/components/spiffs/include -I$S -o edit.exe edit.c $S/*.c
SEED=1 PER=7000 NQ=1335 LOOP=1 ./edit.exe
```

40 seeds x 6 edits, refused of 240:

| QSOs (log) | LOOP=0 | LOOP=1 |
|---|---|---|
| 700 (130 KB) | 140 | 0 |
| 1335 (248 KB) | 236 | 0 |
| 1600 (298 KB) | 240 | 38, and 13 copies ran out part way |

A copy that runs out: the firmware checks it and keeps the old log. The harness does not.

⚠ Those numbers copied the log in 2048 B writes. The firmware wrote 128 B at a
time (newlib `BUFSIZ`), so the replay looked better than the device. Since
2026-12-31 the copy uses `CH` bytes per write: 128 = v2.5.1, 4096 = the firmware
now (`log_stream_bufs()`). LOOP=1, 40 seeds x 6 edits, 0 refused in every row:

| QSOs | CH | copies that ran out | page writes per edit | erases per edit |
|---|---|---|---|---|
| 700 | 128 | 0 | 5582 | 40 |
| 700 | 4096 | 0 | 1803 | 0.1 |
| 1335 | 128 | 1 | 20501 | 228 |
| 1335 | 4096 | 0 | 3461 | 1.2 |
| 1600 | 128 | 61 | 38136 | 490 |
| 1600 | 4096 | 0 | 4260 | 3.4 |

bench1 with 128 B: 5-27 s for one edit of a 40 KB log; a 124 KB import ran out
of space after its check had passed.

With the write fixed, an edit of a 40 KB log on bench1 still took 7-45 s, 6.5-44 s of it
in the space check. The stock gc picks blocks by erase age, so it moved live data and
gained little. `tools/patches/apply_spiffs_gc_prefer_dirty.ps1` cleans the block with the
most deleted pages, in the space check only. `AGE=1` = stock. `LOST` = bytes lost to
resets (T248). 20 seeds x 6 edits; erases and moved pages are those of the space check:

| QSOs | LOST | gc | refused of 120 | erases mean/max | pages moved mean/max |
|---|---|---|---|---|---|
| 220 | 330000 | stock | 0 | 18/112 | 500/6370 |
| 220 | 330000 | patch | 0 | 10/13 | 21/26 |
| 800 | 330000 | stock | 22 | 140/256 | 6706/16531 |
| 800 | 330000 | patch | 21 | 52/128 | 1126/6215 |
| 1335 | 1 | stock | 0 | 91/132 | 1594/4087 |
| 1335 | 1 | patch | 0 | 69/78 | 208/708 |
| 1600 | 1 | stock | 0 | 110/179 | 2014/6224 |
| 1600 | 1 | patch | 0 | 88/131 | 577/3387 |

The refusals left (150 KB log on a partition that lost 330 KB) are T248, not the gc:
the deleted pages are spread 3 to a block, and moving the rest costs as many index pages.
