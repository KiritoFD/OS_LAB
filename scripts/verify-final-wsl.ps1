param(
    [string]$Distro = "ext4",
    [ValidateSet("quick", "full", "stress", "release")]
    [string]$Profile = "quick",
    [ValidateSet(1, 2, 4)]
    [int]$Cpus = 4,
    [int]$Runs = 30,
    [int]$ReuseRuns = 10,
    [int]$DurationSeconds = 7200
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$sourceRoot = Join-Path $repoRoot "os-kernel"
$commit = (git -C $repoRoot rev-parse HEAD).Trim()
$runId = [guid]::NewGuid().ToString("N")
$linuxRoot = "/tmp/os-lab-final-verify/$runId"
$wslSource = $sourceRoot.Replace("\", "/")
if ($wslSource -match "^([A-Za-z]):") {
    $drive = $Matches[1].ToLowerInvariant()
    $wslSource = "/mnt/$drive" + $wslSource.Substring(2)
}
$wslSource = $wslSource.Replace("\", "/")

$setup = @"
set -euo pipefail
mkdir -p '$linuxRoot/source'
tar --exclude='./build' --exclude='./bcfg' --exclude='./sd.img' --exclude='./musl/config.mak' --exclude='./musl/dist' --exclude='./musl/lib' --exclude='./musl/obj' --exclude='./src/fs/test/build' -C '$wslSource' -cf - . | tar -C '$linuxRoot/source' -xf -
cd '$linuxRoot/source'
chmod +x scripts/*.sh scripts/*.py docs/tools/*.sh docs/tools/*.py boot/generate-image.py musl/configure
git init -q
git add -A
git -c user.name='OS_LAB Verification' -c user.email='verification@invalid.local' commit -qm 'verification source snapshot'
snapshot=`$(git rev-parse HEAD)
VERIFY_COMMIT=`$snapshot VERIFY_BASE_COMMIT='$commit' scripts/verify-final.sh --profile '$Profile' --cpus '$Cpus' --runs '$Runs' --reuse-runs '$ReuseRuns' --duration-seconds '$DurationSeconds'
"@
$encoded = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($setup))
$verifyExit = 0
try {
    wsl.exe -d $Distro --exec bash -lc "echo $encoded | base64 -d | bash"
    $verifyExit = $LASTEXITCODE
}
finally {
    $copyLogs = "set -euo pipefail`nsource='$linuxRoot/source/docs/logs/final-verify'`ntarget='$wslSource/docs/logs/final-verify'`nif [ -d `"`$source`" ]; then mkdir -p `"`$target`"; cp -a `"`$source/.`" `"`$target/`"; fi`n"
    $encodedLogs = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($copyLogs))
    wsl.exe -d $Distro --exec bash -lc "echo $encodedLogs | base64 -d | bash"
}

if ($verifyExit -ne 0) {
    throw "Verification profile '$Profile' failed or was blocked (exit $verifyExit). WSL source/evidence is under $linuxRoot"
}
Write-Host "Verification profile '$Profile' finished in $linuxRoot (commit $commit)."
