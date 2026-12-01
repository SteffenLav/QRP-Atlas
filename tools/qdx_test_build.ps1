# Build a QDX test build of this branch and, with -Publish, put it in front of
# the tester as a pre-release in his repository.
#
#   .\tools\qdx_test_build.ps1            # gates + build + flasher zip, no network writes
#   .\tools\qdx_test_build.ps1 -Publish   # the same, then push + pre-release + verify
#
# What the tester gets is the ordinary flasher (flash.bat / flash.command):
# Enter keeps settings, memories, the QSO log and the LoTW key. That holds when
# he swaps between this build, our releases and his own fork, because all three
# share one partition table (checked 2026-11-23: partitions.csv identical).
#
# ⛔ -Publish is an outward action. Run it only after the operator said so for
#    THIS build. A pre-release is created, never a full release, so the
#    tester's own "Latest" release is not displaced.
#
# ⛔ The leak gate reads its word list from a file OUTSIDE the repository
#    (%USERPROFILE%\.qdx-leak-words.txt, one regex per line). The list must not
#    live in this branch: it is pushed to the tester's repository.
param(
    [switch]$Publish,
    [string]$Notes = ""          # optional text file: what to test in this build
)
$ErrorActionPreference = "Stop"
$TesterRepo = "mlhammond/qmx-qdx-panadapter"
$Branch     = "feat/qdx-iq"
$Base       = "origin/main"
$root       = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Fail($m) { Write-Host "REFUSED: $m" -ForegroundColor Red; exit 1 }

# --- 1. Branch and tree -----------------------------------------------------
$cur = (git rev-parse --abbrev-ref HEAD).Trim()
if ($cur -ne $Branch) { Fail "on '$cur', not $Branch" }
if (git status --porcelain --untracked-files=no) { Fail "uncommitted changes - commit first, the build must match a commit" }
git fetch origin -q
if ($Publish) {
    # A fix PR merged on GitHub lands on the tester's feat/qdx-iq first. Take it
    # in here before building, or the push below would undo nothing but fail,
    # and the build would not contain the fix the mail announces.
    # ⚠ The branch does not exist there before the first publish; git then
    # writes to stderr, which "Stop" turns into a fatal error (first publish,
    # 2026-11-23). Ask with ls-remote first, under "Continue".
    $ErrorActionPreference = "Continue"
    $there = git ls-remote --heads "https://github.com/$TesterRepo.git" $Branch
    if ($LASTEXITCODE) { Fail "cannot reach $TesterRepo" }
    if ($there) {
        git fetch -q "https://github.com/$TesterRepo.git" "+refs/heads/${Branch}:refs/remotes/tester/$Branch"
        if ($LASTEXITCODE) { Fail "fetch of the tester's $Branch failed" }
    }
    $ErrorActionPreference = "Stop"
    if ($there) {
        $behind = (git rev-list --count "HEAD..refs/remotes/tester/$Branch").Trim()
        if ($behind -ne "0") { Fail "the tester's $Branch has $behind commit(s) not here (merged fix PRs?). Merge refs/remotes/tester/$Branch first." }
    }
}

# --- 2. Leak gate: commit messages and added lines since the public base -----
$wordsFile = Join-Path $env:USERPROFILE ".qdx-leak-words.txt"
if (-not (Test-Path $wordsFile)) { Fail "no leak word list at $wordsFile" }
$words = Get-Content $wordsFile | Where-Object { $_ -and -not $_.StartsWith("#") }
if (-not $words) { Fail "leak word list is empty" }
# Commits the operator cleared by hand (full SHA, one per line), in a file
# outside the repository like the word list. Only their MESSAGES are skipped;
# their added lines are still checked. First use 2026-12-01: four messages
# naming the firmware's FT8 practice mode, already public in the user guide.
$allowFile = Join-Path $env:USERPROFILE ".qdx-leak-allow.txt"
$allow = @(); if (Test-Path $allowFile) { $allow = Get-Content $allowFile | Where-Object { $_ -match '^[0-9a-f]{40}$' } }
$msgs = foreach ($c in (git rev-list "$Base..HEAD")) { if ($allow -notcontains $c) { git log -1 --format=%B $c } }
$added = git diff "$Base..HEAD" | Where-Object { $_ -match '^\+' -and $_ -notmatch '^\+\+\+' }
$hits = @()
foreach ($w in $words) {
    $hits += $msgs  | Select-String -Pattern $w | ForEach-Object { "commit msg: $($_.Line)" }
    $hits += $added | Select-String -Pattern $w | ForEach-Object { "diff: $($_.Line)" }
}
if ($hits) { $hits | Select-Object -First 20 | ForEach-Object { Write-Host "  $_" }; Fail "leak gate hit" }
Write-Host "Leak gate: clean ($((git rev-list --count "$Base..HEAD")) commits since $Base)" -ForegroundColor Green

# From here native tools write harmless lines to stderr (export.ps1's
# "Activating ESP-IDF", CMake's "info: Choice ..."). Under "Stop", Windows
# PowerShell 5.1 turns those into a terminating error - bench.ps1 records the
# same trap. Exit codes are the verdict; cmdlets that matter use -ErrorAction Stop.
$ErrorActionPreference = "Continue"

# --- 3. ESP-IDF, then reconfigure: it fetches managed_components (the patch
#        targets) and makes the embedded version follow THIS commit, which
#        CMakeLists' git-describe dependency cannot do in a worktree.
if (-not $env:IDF_PATH) {
    $exp = "C:\esp\v5.4.4\esp-idf\export.ps1"
    if (-not (Test-Path $exp)) { Fail "no ESP-IDF at $exp" }
    . $exp 2>&1 | Out-Null
    Set-Location $root
    if (-not $env:IDF_PATH) { Fail "ESP-IDF activation did not set IDF_PATH" }
}
# ⛔ Version from v* tags only, written to version.txt (which IDF prefers over
# its own git describe) - exactly as .github/workflows/build.yml does. The
# tester's release tags (qdx-iq-test.N) reach this repo by tag auto-follow on
# the fetch above, and IDF's describe then picked one: build 2 was refused
# with "binary says qdx-iq-test.1-5-g..." (2026-11-23). The update check reads
# such a string as 0.0.0 and would offer an OTA to a build without QDX support.
$ver_txt = (git describe --tags --match "v[0-9]*" --always --dirty).Trim()
[IO.File]::WriteAllText((Join-Path $root "version.txt"), $ver_txt)
idf.py reconfigure 2>&1 | Out-Null; if ($LASTEXITCODE) { Fail "idf.py reconfigure" }

# --- 4. Standing patches and the transmit checkers --------------------------
Get-ChildItem tools/patches/apply_*.ps1 | ForEach-Object { powershell -NoProfile -ExecutionPolicy Bypass -File $_.FullName 2>&1 | Out-Null }
python tools/check_patches.py;       if ($LASTEXITCODE) { Fail "check_patches" }
python tools/check_tx_guard.py;      if ($LASTEXITCODE) { Fail "check_tx_guard" }
python tools/check_unattended_tx.py; if ($LASTEXITCODE) { Fail "check_unattended_tx" }

idf.py build 2>&1 | ForEach-Object { "$_" } | Select-Object -Last 15
$rcBuild = $LASTEXITCODE
# version.txt must not outlive this run: a later plain build here (bench flash)
# would carry this commit's version. It is in .git/info/exclude, never committed.
Remove-Item (Join-Path $root "version.txt") -ErrorAction SilentlyContinue
if ($rcBuild) { Fail "idf.py build - read build/log/idf_py_stdout_output_*" }

$bin   = "build/qmx_panadapter.bin"
$bytes = [IO.File]::ReadAllBytes((Resolve-Path $bin))
if ([BitConverter]::ToUInt32($bytes, 32) -ne 2882360370) { Fail "no app descriptor in $bin" }
$ver  = [Text.Encoding]::ASCII.GetString($bytes, 48, 32).Split([char]0)[0]
$want = (git describe --tags --match "v[0-9]*" --always --dirty).Trim()   # same rule as the cloud build
if ($ver -ne $want) { Fail "binary says '$ver', git describe says '$want'" }
if ($ver -match 'dirty') { Fail "dirty build '$ver'" }
$sha = (git rev-parse HEAD).Trim()

# --- 5. Flasher zip. Explicit file list, never a wildcard (see make_flasher_zip.ps1)
$n = 1
if ($Publish) {
    $tags = gh release list -R $TesterRepo --limit 100 --json tagName --jq '.[].tagName' | Where-Object { $_ -like 'qdx-iq-test.*' }
    foreach ($t in $tags) { $k = [int]($t -replace '^qdx-iq-test\.', ''); if ($k -ge $n) { $n = $k + 1 } }
}
$tag   = "qdx-iq-test.$n"
$name  = "QMX-Panadapter-QDX-test-$n-flasher"
$stage = Join-Path $env:TEMP "qdx_test_stage\$name"
Remove-Item -Recurse -Force (Split-Path $stage) -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force $stage | Out-Null
$fl = "tools/QMX-Panadapter flasher"
foreach ($f in "README.txt","flash.bat","flash.command","flash-recovery.bat","flash-recovery.command") {
    Copy-Item (Join-Path $fl $f) $stage -ErrorAction Stop
}
Copy-Item (Join-Path $fl "recovery-files") $stage -Recurse -ErrorAction Stop
Copy-Item build/bootloader/bootloader.bin          $stage -ErrorAction Stop
Copy-Item build/partition_table/partition-table.bin $stage -ErrorAction Stop
Copy-Item build/qmx_panadapter.bin                  $stage -ErrorAction Stop
Copy-Item build/ota_data_initial.bin                $stage -ErrorAction Stop
Get-ChildItem $stage -Recurse -Filter *.command | ForEach-Object {
    $b = [IO.File]::ReadAllBytes($_.FullName); [IO.File]::WriteAllBytes($_.FullName, [byte[]]($b | Where-Object { $_ -ne 13 }))
}
@"
QDX TEST BUILD $n - not a release
Firmware version : $ver
Commit           : $sha

Flash it exactly like a release: flash.bat (Windows) or flash.command
(Mac/Linux), Tab5 on a USB data cable, press ENTER at the prompt. ENTER keeps
settings, memory channels, the QSO log and the LoTW certificate.

To go back to a release, run the flasher from that release's zip the same way.
"@ | Set-Content -Encoding ascii (Join-Path $stage "TEST-BUILD.txt")
$zip = Join-Path $env:TEMP "qdx_test_stage\$name.zip"
Compress-Archive -Path $stage -DestinationPath $zip -Force -ErrorAction Stop
$hash = (Get-FileHash $zip -Algorithm SHA256).Hash
Write-Host "Built $ver -> $zip ($([math]::Round((Get-Item $zip).Length/1MB,1)) MB)" -ForegroundColor Green

if (-not $Publish) { Write-Host "Dry run: nothing pushed. Re-run with -Publish after the operator's OK."; exit 0 }

# --- 6. Push, pre-release, then verify the SERVED bytes ----------------------
git push "https://github.com/$TesterRepo.git" "HEAD:refs/heads/$Branch"
if ($LASTEXITCODE) { Fail "push to $TesterRepo" }
$body = "QDX receive test build $n. Not a release.`n`nFirmware ``$ver``, commit ``$($sha.Substring(0,8))`` on ``$Branch``.`n`nDownload **$name.zip**, unzip, run ``flash.bat`` (or ``flash.command``), press **Enter** to keep settings and the log. To go back, run the flasher of the release you want the same way."
if ($Notes) { $body += "`n`n### What to test`n`n" + (Get-Content -Raw $Notes) }
# --notes-file, never --notes: Windows PowerShell 5.1 splits a native argument
# that contains '"', and the notes quote toast text ("QDX did not accept").
# The first publish died on exactly that (2026-11-23).
$notesFile = Join-Path $env:TEMP "qdx_test_stage\notes.md"
[IO.File]::WriteAllText($notesFile, $body)
gh release create $tag $zip -R $TesterRepo --prerelease --target $sha --title "QDX test build $n" --notes-file $notesFile
if ($LASTEXITCODE) { Fail "gh release create" }

$chk = Join-Path $env:TEMP "qdx_test_stage\served"
Remove-Item -Recurse -Force $chk -ErrorAction SilentlyContinue
gh release download $tag -R $TesterRepo -p "$name.zip" -D $chk
if ((Get-FileHash (Join-Path $chk "$name.zip") -Algorithm SHA256).Hash -ne $hash) { Fail "served zip differs from the built zip" }

$url = "https://github.com/$TesterRepo/releases/tag/$tag"
Write-Host "Published and verified: $url" -ForegroundColor Green
Set-Content -Encoding utf8 (Join-Path $env:TEMP "qdx_test_stage\last_url.txt") $url
