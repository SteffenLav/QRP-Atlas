# Start a QDX fix: a new branch of your own, cut from the newest feat/qdx-iq.
#
#   .\tools\qdx_fix_start.ps1 dial-offset
#
# Your fix lives on "fix/<name>". feat/qdx-iq is never changed by you - only
# by Steffen, after he has reviewed your pull request. So nothing you do on a
# fix branch can break the test builds or the review. Guide: QDX-TESTING.md
param([Parameter(Mandatory = $true)][string]$Name)
# "Continue", not "Stop": Windows PowerShell 5.1 turns git's normal progress
# messages on stderr into a fatal error. Every step checks its exit code instead.
$ErrorActionPreference = "Continue"

function Stop-Fix($m) { Write-Host ""; Write-Host "STOPPED: $m" -ForegroundColor Red; Write-Host "Nothing was changed."; exit 1 }

if ($Name -notmatch '^[a-z0-9][a-z0-9-]{1,40}$') {
    Stop-Fix "use a short name of lower-case letters, digits and dashes, for example: dial-offset"
}
$branch = "fix/$Name"

if (git status --porcelain) {
    git status --short
    Stop-Fix "this folder has changes that are not sent yet (listed above). Send them first with qdx_fix_send.ps1, or ask Steffen."
}

Write-Host "Getting the newest feat/qdx-iq from GitHub..." -ForegroundColor Cyan
git fetch origin --prune
if ($LASTEXITCODE) { Stop-Fix "could not reach GitHub (git fetch failed)" }
git show-ref --verify --quiet "refs/remotes/origin/$branch"
if (-not $LASTEXITCODE) { Stop-Fix "a fix called '$Name' already exists on GitHub. Pick another name." }
git show-ref --verify --quiet "refs/heads/$branch"
if (-not $LASTEXITCODE) { Stop-Fix "a fix called '$Name' already exists in this folder. Pick another name." }

# Safety net: refuse any upload to feat/qdx-iq or main from this folder, even
# by a plain "git push". Those change only when Steffen merges a pull request.
$hookDir = Join-Path (Get-Location) (git rev-parse --git-path hooks).Trim()
New-Item -ItemType Directory -Force $hookDir | Out-Null
$hook = @'
#!/bin/sh
while read local_ref local_sha remote_ref remote_sha; do
  case "$remote_ref" in
    refs/heads/feat/qdx-iq|refs/heads/main)
      echo "STOPPED: $remote_ref changes only when Steffen merges a pull request."
      printf '%s\n' 'Send your change with: .\tools\qdx_fix_send.ps1 "what it fixes"'
      exit 1;;
  esac
done
exit 0
'@
[IO.File]::WriteAllText((Join-Path $hookDir "pre-push"), $hook.Replace("`r`n", "`n"))

git switch -c $branch origin/feat/qdx-iq
if ($LASTEXITCODE) { Stop-Fix "could not create the branch" }

Write-Host ""
Write-Host "Ready. You are on $branch, a copy of the newest test build's code." -ForegroundColor Green
Write-Host "Make your change, then send it with:"
Write-Host "  .\tools\qdx_fix_send.ps1 `"one line: what it fixes`"" -ForegroundColor Yellow
