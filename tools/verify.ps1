<#
Builds Debug and Release and runs the automated checks every change must pass before a PR (see AGENTS.md):
  - zero warnings in our code (warnings are errors, so a warning fails the build)
  - no clang-tidy findings (tools/tidy.ps1, .clang-tidy)
  - DevNotes shared fragments in sync (skipped when no DevNotes checkout is found)
  - the CTest verification tests (self tests, short game and playground runs; exit codes, no
    AddressSanitizer/LeakSanitizer reports, "GPU memory: no leaked allocations", zero Vulkan validation
    errors or warnings in Debug, zero steady-state heap allocations in Release game runs) - the checks
    live in kiln/cmake/run_check.cmake, so they are the same on every OS (docs/plan-history.md Track X.1)

Usage: tools/verify.ps1 [seconds] [-DebugOnly] [-NoTidy] [-DebugPreset windows-debug] [-ReleasePreset windows-release]
  seconds     seconds to run the game in each run test (default 5)
  -DebugOnly  skip the Release build and Release tests
  -NoTidy     skip clang-tidy (CI runs it in its own job)

The Unix counterpart is tools/verify.sh, with the same behaviour except that verify.sh runs the game on SDL's
offscreen video driver by default (no windows): Windows Vulkan drivers advertise no VK_EXT_headless_surface
(HANDBOOK F-041), so here the test runs open windows. Run from a PowerShell with the toolchain on PATH (see
README "Building on Windows"); a display is needed for the GPU tests.
#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)][int]$RunSeconds = 5,
    [switch]$DebugOnly,
    [switch]$NoTidy,
    [string]$DebugPreset = 'windows-debug',
    [string]$ReleasePreset = 'windows-release'
)

$ErrorActionPreference = 'Continue'
$PSNativeCommandUseErrorActionPreference = $false
Set-Location (Join-Path $PSScriptRoot '..')

# A CRT abort in a test run pops a modal "Debug Error" dialog on an interactive desktop and hangs
# verification until somebody clicks it (seen 2026-12-12, a Jolt assert abort during a ctest run).
# SEM_NOGPFAULTERRORBOX is inherited by the game process and turns the abort into a plain exit.
try {
    Add-Type -Name NativeErrorMode -Namespace TawVerify -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);' -ErrorAction SilentlyContinue
    [TawVerify.NativeErrorMode]::SetErrorMode(0x0002) | Out-Null
} catch { }

$presets = @($DebugPreset)
if (-not $DebugOnly) { $presets += $ReleasePreset }

$logs = Join-Path ([IO.Path]::GetTempPath()) ("taw-verify-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $logs | Out-Null
$failures = 0

function Pass($message) { Write-Host "  " -NoNewline; Write-Host "pass" -ForegroundColor Green -NoNewline; Write-Host " $message" }
function Fail($message) { Write-Host "  " -NoNewline; Write-Host "FAIL" -ForegroundColor Red -NoNewline; Write-Host " $message"; $script:failures++ }

# A missing command must fail the check, not pass it: with EAP=Continue a command-resolution error leaves
# $LASTEXITCODE at whatever the previous native command set (often 0). Check $? right after each native call.
function Test-NativeOk {
    $ok = $?
    return $ok -and ($LASTEXITCODE -eq 0)
}
# Copies its input to the log and shows only the progress in it: every 100th build step, and each test's result and time.
# Without it a slow step looks stuck: the output is otherwise shown only when something fails.
filter Show-Progress {
    if ("$_" -match '^(\[\d*00/\d+\])') { Write-Host "  $($Matches[1])" }
    elseif ("$_" -match '\d+/\d+ Test +#') { Write-Host "  $_" }
}
foreach ($required in 'cmake', 'ctest') {
    if (-not (Get-Command $required -ErrorAction SilentlyContinue)) {
        Fail "$required not found on PATH"
    }
}
if ($failures -gt 0) { Remove-Item $logs -Recurse -Force -ErrorAction SilentlyContinue; exit 1 }

try {
    # Force the checks on: a build directory configured earlier with them disabled would otherwise keep the
    # cached values, and a build without sanitizers would "pass" the sanitizer check.
    foreach ($preset in $presets) {
        Write-Host "== Build $preset"
        cmake --preset $preset -DKILN_SANITIZE=ON -DKILN_WARNINGS_AS_ERRORS=ON -DKILN_TRACK_ALLOCATIONS=ON `
                "-DKILN_VERIFY_RUN_SECONDS=$RunSeconds" *> "$logs/configure-$preset.log"
        $configureOk = Test-NativeOk
        if ($configureOk) {
            cmake --build --preset $preset 2>&1 | Tee-Object "$logs/build-$preset.log" | Show-Progress
            $configureOk = Test-NativeOk
        }
        if ($configureOk) {
            Pass "$preset builds without warnings"
        } else {
            Fail "$preset build (full log: $logs/build-$preset.log)"
            Get-Content "$logs/build-$preset.log", "$logs/configure-$preset.log" -ErrorAction SilentlyContinue |
                Select-String -Pattern 'error|warning:' | Where-Object { $_.Line -notmatch '_deps/' } |
                Select-Object -First 40 | ForEach-Object { Write-Host $_.Line }
        }
    }

    if (-not $NoTidy) {
        Write-Host "== Static analysis"
        & "$PSScriptRoot/tidy.ps1" -Preset $DebugPreset *> "$logs/tidy.log"
        if (Test-NativeOk) {
            Pass "clang-tidy: no findings"
        } else {
            Fail "clang-tidy findings (full log: $logs/tidy.log)"
            Get-Content "$logs/tidy.log" | Select-String -Pattern '(error|warning): ' |
                Select-Object -First 40 | ForEach-Object { Write-Host $_.Line }
        }
    }

    Write-Host "== Shared fragments (DevNotes)"
    $devnotes = if ($env:DEVNOTES_HOME) { $env:DEVNOTES_HOME } else { Join-Path $PWD '..\DevNotes' }
    $syncPy = Join-Path (Join-Path $devnotes '_shared') 'sync.py'
    if (Test-Path $syncPy) {
        $pythonExe = $null
        foreach ($candidate in @('python', 'python3')) {
            if (-not (Get-Command $candidate -ErrorAction SilentlyContinue)) { continue }
            try {
                & $candidate --version *> $null
            } catch {
                continue
            }
            if (Test-NativeOk) {
                $pythonExe = $candidate
                break
            }
        }
        if (-not $pythonExe) {
            Fail "python not found on PATH (needed for the DevNotes check)"
        } else {
            & $pythonExe $syncPy --check . *> "$logs/devnotes.log"
            if (Test-NativeOk) {
                Pass "DevNotes shared fragments in sync"
            } else {
                Fail "DevNotes shared fragments drifted (full log: $logs/devnotes.log); re-render with $syncPy"
                Get-Content "$logs/devnotes.log" | ForEach-Object { Write-Host $_ }
            }
        }
    } else {
        Write-Host "  skip: no DevNotes checkout found (set DEVNOTES_HOME)"
    }

    Write-Host "== Run"
    foreach ($preset in $presets) {
        ctest --preset $preset --no-tests=error --output-on-failure 2>&1 | Tee-Object "$logs/ctest-$preset.log" | Show-Progress
        if (Test-NativeOk) {
            Pass "$preset ctest: self tests, game, playground and screenshot runs clean"
        } else {
            Fail "$preset ctest (full log: $logs/ctest-$preset.log)"
            Get-Content "$logs/ctest-$preset.log" |
                Select-String -Pattern 'FAIL|tests passed|tests failed|Failed' |
                Select-Object -First 40 | ForEach-Object { Write-Host $_.Line }
            Write-Host "---- $preset ctest: last 80 lines ----"
            Get-Content "$logs/ctest-$preset.log" -Tail 80 | ForEach-Object { Write-Host $_ }
            Write-Host "----"
        }
    }
} finally {
    # Keep the logs when something failed, so the full diagnostics (sanitizer stack traces, validation
    # messages) are available; remove them only after a clean run.
    if ($failures -eq 0) {
        Remove-Item $logs -Recurse -Force -ErrorAction SilentlyContinue
    } else {
        Write-Host "verify: $failures check(s) failed (logs kept in $logs)"
    }
}

Write-Host
if ($failures -eq 0) {
    Write-Host "verify: all checks passed"
    exit 0
}
exit 1
