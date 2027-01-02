<#
Runs clang-tidy (configuration: .clang-tidy) on Taw's sources (Kiln's are checked in its own repository), using the Debug compile database.
Exits non-zero on any finding. Third-party code is never analyzed. The Windows counterpart of tools/tidy.sh,
with the same behaviour.

Usage: tools/tidy.ps1 [-Changed] [-Fix] [-Preset windows-debug] [-BuildDir <dir>]
  -Changed   only files changed against origin/main (faster while iterating)
  -Fix       apply clang-tidy's suggested fixes (review the diff afterwards)
  -BuildDir  overrides the build directory (or set KILN_TIDY_BUILD_DIR, as tools/tidy.sh does)
#>
[CmdletBinding()]
param(
    [switch]$Changed,
    [switch]$Fix,
    [string]$Preset = 'windows-debug',
    [string]$BuildDir = $env:KILN_TIDY_BUILD_DIR
)

$ErrorActionPreference = 'Continue'
$PSNativeCommandUseErrorActionPreference = $false
Set-Location (Join-Path $PSScriptRoot '..')
if (-not $BuildDir) { $BuildDir = "build/$Preset" }

# A missing command must fail the run, not pass it: with EAP=Continue a command-resolution error leaves
# $LASTEXITCODE at whatever the previous native command set (often 0). Check $? right after each native call.
function Test-NativeOk {
    $ok = $?
    return $ok -and ($LASTEXITCODE -eq 0)
}

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    [Console]::Error.WriteLine("tidy: cmake not found on PATH")
    exit 2
}
if ($Changed -and -not (Get-Command git -ErrorAction SilentlyContinue)) {
    [Console]::Error.WriteLine("tidy: git not found on PATH")
    exit 2
}

# Configuring is enough: the compile database and generated headers (kiln_config.hpp) come from configure. Every time, as
# run-clang-tidy silently skips a new file that the database doesn't list yet.
cmake --preset $Preset -B $BuildDir *> $null
if (-not (Test-NativeOk)) { [Console]::Error.WriteLine("tidy: configuring $Preset failed"); exit 2 }

# Only our translation units (the compile database also contains every dependency's sources).
# sanitizer_support.cpp overrides libc symbols on purpose and is excluded.
$filterPattern = '^' + [regex]::Escape(($PWD.Path -replace '\\', '/')) + '/game/src/.*\.cpp$'
$changedFiles = $null
# Every source on disk: one that CMake doesn't know would otherwise go unchecked.
$expected = @(Get-ChildItem game/src -Recurse -Filter *.cpp -File).Count
if ($Changed) {
    # A failing git diff (e.g. no origin/main) must not look like "nothing changed".
    $changedFiles = git diff --name-only --diff-filter=d origin/main -- game kiln
    if (-not (Test-NativeOk)) {
        [Console]::Error.WriteLine("tidy: can't list changes against origin/main (run 'git fetch origin' or use full mode)")
        exit 2
    }
    if ($changedFiles | Where-Object { $_ -match '\.(hpp|h|inl)$|^kiln$' }) {
        # A header can affect any translation unit; finding exactly which isn't worth it at ~8 s for a full run.
        Write-Host "tidy: headers or Kiln changed, analyzing everything"
        $changedFiles = $null
    } else {
        $files = @($changedFiles | Where-Object { $_ -match '^game/src/.*\.cpp$' -and $_ -notmatch 'sanitizer_support\.cpp' })
        if ($files.Count -eq 0) {
            Write-Host "tidy: no changed sources"
            exit 0
        }
        $escaped = ($files | ForEach-Object { [regex]::Escape($_) }) -join '|'
        $filterPattern = "/($escaped)$"
        $expected = $files.Count
        $changedFiles = $files
    }
}

# run-clang-tidy succeeds when its filter matches nothing, which would look like "no findings".
$ourFiles = @(Get-Content "$BuildDir/compile_commands.json" -Raw | ConvertFrom-Json | ForEach-Object { $_.file -replace '\\', '/' } |
    Where-Object { $_ -match $filterPattern } | Sort-Object -Unique)
if ($ourFiles.Count -lt $expected) {
    [Console]::Error.WriteLine("tidy: only $($ourFiles.Count) of our sources are in $BuildDir/compile_commands.json, expected at least $expected (is a new file missing in CMake?)")
    exit 2
}

$jobs = [Environment]::ProcessorCount
$fixArgs = @()
if ($Fix) { $fixArgs = @('-fix') }

# Find run-clang-tidy: an extensionless Python script next to clang-tidy.exe in the LLVM install, or a command.
# Executable and arguments stay separate: slicing a one-element array with 1..0 would pass the executable
# itself again as a positional filename regex.
$runnerExe = $null
$runnerArgs = @()
$clangTidy = Get-Command clang-tidy -ErrorAction SilentlyContinue
if ($clangTidy) {
    $script = Join-Path (Split-Path $clangTidy.Source) 'run-clang-tidy'
    if ((Test-Path $script) -and (Get-Command python -ErrorAction SilentlyContinue)) {
        $runnerExe = 'python'
        $runnerArgs = @($script)
    }
}
if (-not $runnerExe -and (Get-Command run-clang-tidy -ErrorAction SilentlyContinue)) {
    $runnerExe = 'run-clang-tidy'
}
if (-not $runnerExe -and -not $clangTidy) {
    [Console]::Error.WriteLine("tidy: neither run-clang-tidy nor clang-tidy found on PATH")
    exit 2
}

# run-clang-tidy applies the filename regex to the compile database's paths, which Windows Python normalizes
# to backslashes: make every path pattern separator-neutral, or it matches nothing and reports success.
# Reported inside MSVC's own <filesystem>, whose flags are an enum combined bit by bit: no NOLINT of ours reaches it. tidy.sh
# and CI still check our casts.
$checks = '-checks=-clang-analyzer-optin.core.EnumCastOutOfRange'
$runnerFilter = $filterPattern -replace '/', '[/\\]'
$depsFilter = '.*[/\\]_deps[/\\].*'

$log = Join-Path ([IO.Path]::GetTempPath()) ("taw-tidy-" + [guid]::NewGuid().ToString('N') + '.log')
$status = 2
try {
    if ($runnerExe) {
        & $runnerExe @runnerArgs -p $BuildDir -quiet -j $jobs @fixArgs $checks `
            "-exclude-header-filter=$depsFilter" '-source-filter=^(?!.*sanitizer_support).*$' $runnerFilter *> $log
        if (Test-NativeOk) { $status = 0 } else { $status = $LASTEXITCODE; if ($status -eq 0) { $status = 2 } }
    } else {
        # Fallback: clang-tidy per translation unit from the compile database.
        $entries = Get-Content "$BuildDir/compile_commands.json" -Raw | ConvertFrom-Json
        $files = @($entries | ForEach-Object { $_.file -replace '\\', '/' } |
            Where-Object { $_ -match $filterPattern -and $_ -notmatch 'sanitizer_support' })
        if ($changedFiles) { $files = $changedFiles }
        $status = 0
        foreach ($file in $files) {
            $tidyArgs = @('-p', $BuildDir, $checks, "-exclude-header-filter=$depsFilter")
            if ($Fix) { $tidyArgs += '--fix' }
            clang-tidy @tidyArgs $file >> $log 2>&1
            if (Test-NativeOk) { continue }
            $status = $LASTEXITCODE
            if ($status -eq 0) { $status = 2 }
        }
    }
} finally {
    $noise = '^(\[ *[0-9]+/[0-9]+\]|Running clang-tidy|[0-9]+ warnings? (generated|treated as errors)|Suppressed [0-9]+ warnings|Use -header-filter)'
    if (Test-Path $log) {
        Get-Content $log | Where-Object { $_ -notmatch $noise -and $_ -ne '' } | ForEach-Object { Write-Host $_ }
    }
    Remove-Item $log -ErrorAction SilentlyContinue
}
if ($status -eq 0) {
    Write-Host "tidy: no findings"
} else {
    Write-Host "tidy: findings above (exit $status)"
}
exit $status
