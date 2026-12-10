param(
    [string]$Distro = "ext4",
    [switch]$InstallDependencies
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$snapshot = Join-Path $repoRoot "os-kernel"
$drive = $repoRoot.Substring(0, 1).ToLowerInvariant()
$wslRoot = "/mnt/$drive" + $repoRoot.Substring(2).Replace("\", "/")
$wslSnapshot = "$wslRoot/os-kernel"
$linuxCopy = "/tmp/os-lab-course-gates-$PID"

wsl.exe -d $Distro -- bash -lc "rm -rf '$linuxCopy' && mkdir -p '$linuxCopy'"
if ($LASTEXITCODE -ne 0) {
    throw "Cannot prepare the native WSL verification directory '$linuxCopy'."
}

wsl.exe -d $Distro -- bash -lc "tar -C '$wslSnapshot' --exclude='./build' --exclude='./bcfg' --exclude='./sd.img' --exclude='./musl/config.mak' --exclude='./musl/dist' --exclude='./musl/lib' --exclude='./musl/obj' --exclude='./src/fs/test/build' -cf - . | tar -C '$linuxCopy' -xf -"
if ($LASTEXITCODE -ne 0) {
    throw "Cannot copy the source snapshot to native WSL storage."
}
wsl.exe -d $Distro -- cp "$wslSnapshot/src/user/usertests/main.c" "$linuxCopy/src/user/usertests/main.c"
if ($LASTEXITCODE -ne 0) { throw "Cannot copy the current user-test source into WSL." }
wsl.exe -d $Distro -- cp "$wslSnapshot/src/kernel/syscallno.h" "$linuxCopy/src/kernel/syscallno.h"
if ($LASTEXITCODE -ne 0) { throw "Cannot copy the current syscall table into WSL." }
wsl.exe -d $Distro -- cp "$wslSnapshot/docs/assets/final-filesystem-smoke.png" "$linuxCopy/docs/assets/final-filesystem-smoke.png"
if ($LASTEXITCODE -ne 0) { throw "Cannot copy the Final smoke-test screenshot to WSL." }
wsl.exe -d $Distro -- cp "$wslSnapshot/docs/24300240055-final.pdf" "$linuxCopy/docs/24300240055-final.pdf"
if ($LASTEXITCODE -ne 0) { throw "Cannot copy the Final report PDF to WSL." }

$install = if ($InstallDependencies) { " --install" } else { "" }
$verifyCommand = 'scripts/verify.sh > docs/logs/verify-console.log 2>&1; result=$?; tail -n 80 docs/logs/verify-console.log; exit $result'
try {
    wsl.exe -d $Distro -- bash -lc "cd '$linuxCopy' && git init -q && git add -A && find scripts docs/tools -type f \\( -name '*.sh' -o -name '*.py' \\) -exec chmod +x {} + && chmod +x boot/generate-image.py musl/configure && OS_LAB_AUDIT_PREFLIGHT=1 python3 scripts/audit.py && scripts/setup-wsl.sh$install && $verifyCommand"
    $verifyExit = $LASTEXITCODE

    if ($verifyExit -eq 0) {
        $logNames = @(
            "gate-image-build.log", "lab1-gate-run1.log", "lab1-gate-run2.log",
            "lab1-gate-run3.log", "lab2-gate-run1.log", "lab3-gate-run1.log",
            "libc-build.log", "lab5-cache-test.log", "lab6-inode-test.log",
            "file-io-test.log", "file-table-test.log", "cache-crash-injection.log",
            "cache-alloc-test.log", "cache-handoff-test.log", "cache-pool-test.log",
            "inode-lookup-test.log", "inode-directory-test.log", "inode-alloc-test.log",
            "inode-index-test.log", "inode-write-test.log", "inode-clear-test.log",
            "inode-map-test.log", "optimization-cache-results.log",
            "optimization-inode-results.log", "cache-alloc-scan-results.log",
            "inode-write-results.log", "inode-clear-results.log", "inode-map-results.log",
            "inode-directory-results.log", "file-table-results.log", "spinlock-test.log",
            "final-build.log", "final-qtests-output.log", "final-regression-native.log",
            "final-regression-summary.log"
        )
        foreach ($name in $logNames) {
            $source = "$linuxCopy/docs/logs/$name"
            $target = "$wslSnapshot/docs/logs/$name"
            wsl.exe -d $Distro -- test -f $source
            if ($LASTEXITCODE -ne 0) { throw "Expected gate evidence is missing: $name" }
            wsl.exe -d $Distro -- cp $source $target
            if ($LASTEXITCODE -ne 0) { throw "Could not copy gate evidence: $name" }
        }
        wsl.exe -d $Distro -- cp "$linuxCopy/src/user/usertests/main.c" "$wslSnapshot/src/user/usertests/main.c"
        if ($LASTEXITCODE -ne 0) { throw "Could not copy the tested user-test source back." }
        wsl.exe -d $Distro -- cp "$linuxCopy/docs/COMPETITION-AUDIT.md" "$wslSnapshot/docs/COMPETITION-AUDIT.md"
        if ($LASTEXITCODE -ne 0) { throw "Could not copy the updated delivery audit." }
        wsl.exe -d $Distro -- cp "$linuxCopy/docs/24300240055-final.pdf" "$wslSnapshot/docs/24300240055-final.pdf"
        if ($LASTEXITCODE -ne 0) { throw "Could not copy the regenerated Final report." }
        wsl.exe -d $Distro -- bash -lc "cd '$linuxCopy' && python3 scripts/audit.py"
        if ($LASTEXITCODE -ne 0) { throw "Updated delivery evidence failed the audit." }
    }
}
finally {
    if ($verifyExit -eq 0) {
        wsl.exe -d $Distro -- bash -lc "rm -rf '$linuxCopy'"
        if ($LASTEXITCODE -ne 0) {
            throw "Could not remove the temporary WSL verification snapshot."
        }
    } else {
        Write-Host "Verification failed; diagnostic snapshot retained at $linuxCopy"
    }
}

if ($verifyExit -ne 0) {
    throw "Course verification failed with exit code $verifyExit."
}

Write-Host "Course audit, build, and serial Lab1-LabFinal gates passed in native WSL storage."
