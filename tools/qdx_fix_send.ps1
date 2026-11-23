# Send your QDX fix to Steffen for review - safe to run as often as you like.
#
#   .\tools\qdx_fix_send.ps1 "dial is 12 kHz off after a re-plug"
#
# It shows you the files it will send and asks before it sends anything. Then
# it saves them (commit), uploads your fix branch, and opens a pull request
# into feat/qdx-iq - or, if one is already open, adds to it. The cloud build
# starts by itself; flash it with .\tools\flash_ci.ps1 when it is green.
#
# It REFUSES to send from feat/qdx-iq or main. Those change only when Steffen
# merges a reviewed pull request. Guide: QDX-TESTING.md
#
# -Yes skips the typed YES. It exists for Claude Code, whose shell has no
# keyboard: Read-Host there reads nothing and the send cancels itself. Claude
# must ask Mark in the chat first and pass -Yes only after he agreed.
param([Parameter(Mandatory = $true)][string]$Message, [switch]$Yes)
# "Continue", not "Stop": Windows PowerShell 5.1 turns git's normal progress
# messages on stderr into a fatal error. Every step checks its exit code instead.
$ErrorActionPreference = "Continue"

function Stop-Fix($m) { Write-Host ""; Write-Host "STOPPED: $m" -ForegroundColor Red; Write-Host "Nothing was sent."; exit 1 }

$branch = (git branch --show-current).Trim()
if ($branch -notlike "fix/*") {
    Stop-Fix "you are on '$branch', not on a fix branch. Start one first: .\tools\qdx_fix_start.ps1 <name>"
}
$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source
if (-not $gh) { $gh = "C:\Program Files\GitHub CLI\gh.exe" }
if (-not (Test-Path $gh)) { Stop-Fix "GitHub CLI not found. Install it with:  winget install GitHub.cli" }

# Build output and personal files must never be sent.
$changes = git status --porcelain | Where-Object { $_ -notmatch ' (build|managed_components|scratchpad)/' }
if (-not $changes) {
    $ahead = git rev-list --count "origin/$branch..HEAD" 2>$null
    if (-not $ahead -or $ahead -eq "0") {
        if (git ls-remote --heads origin $branch) { Stop-Fix "no new changes since your last send." }
    }
} else {
    Write-Host "These files will be sent:" -ForegroundColor Cyan
    $changes | ForEach-Object { Write-Host "  $_" }
    Write-Host ""
    if (-not $Yes) {
        $ok = Read-Host "Type YES to send them, anything else cancels"
        if ($ok -cne "YES") { Stop-Fix "cancelled." }
    }
    git add -A -- . ':!build' ':!managed_components' ':!scratchpad'
    $msgFile = Join-Path $env:TEMP "qdx_fix_commit_msg.txt"
    [IO.File]::WriteAllText($msgFile, $Message)
    git commit -q -F $msgFile
    if ($LASTEXITCODE) { Stop-Fix "could not save the change (git commit failed)" }
}

Write-Host "Uploading $branch ..." -ForegroundColor Cyan
git push -u origin "HEAD:refs/heads/$branch"
if ($LASTEXITCODE) { Stop-Fix "upload failed (git push). Your change is still saved in this folder." }

$pr = & $gh pr list --head $branch --base feat/qdx-iq --state open --json url --jq '.[0].url'
if ($pr) {
    Write-Host ""
    Write-Host "Added to your open pull request: $pr" -ForegroundColor Green
} else {
    $body = "QDX fix from Mark.`n`nWhat it fixes: $Message`n`nTested on: <QDX firmware, band, what I checked>"
    # Body from a file and no '"' in the title: Windows PowerShell 5.1 splits a
    # native argument that contains '"' (it broke a release upload, 2026-11-23).
    $bodyFile = Join-Path $env:TEMP "qdx_fix_pr_body.md"
    [IO.File]::WriteAllText($bodyFile, $body)
    $pr = & $gh pr create --base feat/qdx-iq --head $branch --title ($Message -replace '"', "'") --body-file $bodyFile
    if ($LASTEXITCODE) {
        Write-Host ""
        Write-Host "Your fix IS uploaded, but the pull request could not be opened." -ForegroundColor Yellow
        Write-Host "Nothing is lost. Mail Steffen the branch name: $branch" -ForegroundColor Yellow
        exit 1
    }
    Write-Host ""
    Write-Host "Pull request opened: $pr" -ForegroundColor Green
}
# Ask Steffen to review - on a new PR and again on every send to an open one.
# A review request is what makes GitHub MAIL him; he does not watch this repo.
# Separate from pr create on purpose: if only this step fails, the PR stands.
& $gh pr edit $pr --add-reviewer SteffenLav *> $null
if ($LASTEXITCODE) { Write-Host "(Could not notify Steffen automatically - mail him the link above.)" -ForegroundColor Yellow }
Write-Host "The cloud build has started (about 15 minutes). When it is green you can flash it:"
Write-Host "  .\tools\flash_ci.ps1" -ForegroundColor Yellow
