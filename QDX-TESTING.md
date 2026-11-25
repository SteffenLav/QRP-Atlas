# QDX testing - how to test, and how to send a fix

For Mark N8MH. This file lives on the `feat/qdx-iq` branch only.

## What you cannot break

- `feat/qdx-iq` is the code of the test builds. **Only Steffen changes it**,
  after he has reviewed a fix. The scripts below refuse to send from it.
- Your fixes live on branches of your own, `fix/<name>`. Whatever happens
  there, the test builds and the review are not affected.
- If a folder gets into a state you do not understand: stop, and mail Steffen
  what the screen says. Do not try to repair git by hand. Deleting the folder
  and doing the one-time setup again is always safe - everything you have sent
  is kept on GitHub.

## 1. Test a build (no git needed)

Each test build is a pre-release "QDX test build N" in your repository. The
mail from Steffen has the link.

1. Download the zip, unzip it, run `flash.bat`, press **Enter**.
   Enter keeps settings, memories, the QSO log and the LoTW key.
2. Power-cycle the QDX, then plug it into the Tab5.
3. Report: QDX firmware version, the Tab5 version string, what you saw.

To go back to a release, run that release's `flash.bat` the same way.

## 2. One-time setup for sending fixes

Use a **separate folder**, so your own work in your normal folder is never
touched. In the ESP-IDF 5.4 PowerShell:

    cd D:\Documents\claudeqdx
    git clone -b feat/qdx-iq https://github.com/mlhammond/qmx-qdx-panadapter.git qdx-testing
    cd qdx-testing

Do every step below in this `qdx-testing` folder.

## 3. Send a fix - three commands

1. **Start** (once per fix, give it a short name):

        .\tools\qdx_fix_start.ps1 dial-offset

   This makes the branch `fix/dial-offset` from the newest test-build code.

2. **Change the code.** One problem per fix. Keep it small.

3. **Send** (as often as you like):

        .\tools\qdx_fix_send.ps1 "dial is 12 kHz off after a re-plug"

   It lists the files and asks you to type YES. Then it uploads the fix and
   opens a pull request to Steffen. Sending again adds to the same pull
   request.

**Try your fix on the Tab5:** about 15 minutes after a send, the cloud build
is green. Then:

    .\tools\flash_ci.ps1

It flashes the build of the fix branch you are on and keeps your settings.
It warns you if the newest finished build is not your latest change.

**After review:** Steffen comments on the pull request or merges it. A merged
fix is in the next "QDX test build". For the next fix, start again at step 1.

## For Claude Code working in this folder

- Run `qdx_fix_start.ps1` and `qdx_fix_send.ps1` yourself. Your shell has no
  keyboard, so `qdx_fix_send.ps1` cannot read a typed YES: show Mark the
  change, ask him in the chat, and only after he agrees run it with `-Yes`.
- Do not run `flash_ci.ps1`. Flashing is Mark's step: tell him to run
  `.\tools\flash_ci.ps1` in his own PowerShell when the cloud build is green.

## Rules for a change (also for an AI assistant working in this folder)

- QDX only. A QMX must behave exactly as before.
- A QDX keys in ONE place: `cat_qdx_key_down()` in `main/cat/cat.c`. It
  checks the QDX model bands and `tx_band_guard_allows()`, then sends `TX;`
  through the allowlist's key window. Every QDX transmit (FT8, FT4, JS8, WSPR,
  RTTY, Antenna Tune) goes through it. Do not add a second keying path, do not
  add `TX;`, `TQ`, `TA`, `KY` or `Q3 1;` to the allowlist table in
  `main/cat/cat_transport_policy.c`, and do not weaken `tx_band_guard_allows()`.
- No CW transmit on a QDX yet: its key clicks are not measured.
- Do not change `.github/`, `tools/patches/` or `partitions.csv`.
- The cloud build runs the CAT harnesses and the TX safety checkers. A pull
  request that fails them is not reviewed until it passes.
- Write *why* in the code comment, with what you measured. A measurement
  (radio, firmware, band, what you saw) is worth more than a long explanation.
