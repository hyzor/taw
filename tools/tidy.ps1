<#
Runs clang-tidy (configuration: .clang-tidy) on Kiln and Taw sources, using the Debug compile database.
Exits non-zero on any finding. Third-party code is never analyzed. The Windows counterpart of tools/tidy.sh,
with the same behaviour (PLAN Track X.1).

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

# Configuring is enough: the compile database and generated headers (kiln_config.hpp) come from configure.
if (-not (Test-Path "$BuildDir/compile_commands.json")) {
    cmake --preset $Preset -B $BuildDir *> $null
    if ($LASTEXITCODE -ne 0) { Write-Error "tidy: configuring $Preset failed"; exit 2 }
}

# Only our translation units (the compile database also contains every dependency's sources).
# sanitizer_support.cpp overrides libc symbols on purpose and is excluded.
$filterPattern = '/(kiln|game)/src/.*\.cpp$'
$changedFiles = $null
if ($Changed) {
    # A failing git diff (e.g. no origin/main) must not look like "nothing changed".
    $changedFiles = git diff --name-only --diff-filter=d origin/main -- kiln game
    if ($LASTEXITCODE -ne 0) {
        [Console]::Error.WriteLine("tidy: can't list changes against origin/main (run 'git fetch origin' or use full mode)")
        exit 2
    }
    if ($changedFiles | Where-Object { $_ -match '\.(hpp|h|inl)$' }) {
        # A header can affect any translation unit; finding exactly which isn't worth it at ~8 s for a full run.
        Write-Host "tidy: headers changed, analyzing everything"
        $changedFiles = $null
    } else {
        $files = @($changedFiles | Where-Object { $_ -match '^(kiln|game)/src/.*\.cpp$' -and $_ -notmatch 'sanitizer_support\.cpp' })
        if ($files.Count -eq 0) {
            Write-Host "tidy: no changed sources"
            exit 0
        }
        $escaped = ($files | ForEach-Object { [regex]::Escape($_) }) -join '|'
        $filterPattern = "/($escaped)$"
        $changedFiles = $files
    }
}

$jobs = [Environment]::ProcessorCount
$fixArgs = @()
if ($Fix) { $fixArgs = @('-fix') }

# Find run-clang-tidy: an extensionless Python script next to clang-tidy.exe in the LLVM install, or a command.
$runner = $null
$clangTidy = Get-Command clang-tidy -ErrorAction SilentlyContinue
if ($clangTidy) {
    $script = Join-Path (Split-Path $clangTidy.Source) 'run-clang-tidy'
    if (Test-Path $script) { $runner = @('python', $script) }
}
if (-not $runner -and (Get-Command run-clang-tidy -ErrorAction SilentlyContinue)) {
    $runner = @('run-clang-tidy')
}

$log = Join-Path ([IO.Path]::GetTempPath()) ("taw-tidy-" + [guid]::NewGuid().ToString('N') + '.log')
try {
    if ($runner) {
        & $runner[0] @($runner[1..($runner.Count - 1)]) -p $BuildDir -quiet -j $jobs @fixArgs `
            '-exclude-header-filter=.*/_deps/.*' '-source-filter=^(?!.*sanitizer_support).*$' $filterPattern *> $log
        $status = $LASTEXITCODE
    } else {
        # Fallback: clang-tidy per translation unit from the compile database.
        $entries = Get-Content "$BuildDir/compile_commands.json" -Raw | ConvertFrom-Json
        $files = @($entries | ForEach-Object { $_.file -replace '\\', '/' } |
            Where-Object { $_ -match $filterPattern -and $_ -notmatch 'sanitizer_support' })
        if ($changedFiles) { $files = $changedFiles }
        $status = 0
        foreach ($file in $files) {
            $tidyArgs = @('-p', $BuildDir, '-exclude-header-filter=.*/_deps/.*')
            if ($Fix) { $tidyArgs += '--fix' }
            clang-tidy @tidyArgs $file >> $log 2>&1
            if ($LASTEXITCODE -ne 0) { $status = $LASTEXITCODE }
        }
    }
} finally {
    $noise = '^(\[ *[0-9]+/[0-9]+\]|Running clang-tidy|[0-9]+ warnings? (generated|treated as errors)|Suppressed [0-9]+ warnings|Use -header-filter)'
    Get-Content $log | Where-Object { $_ -notmatch $noise -and $_ -ne '' } | ForEach-Object { Write-Host $_ }
    Remove-Item $log -ErrorAction SilentlyContinue
}
if ($status -eq 0) {
    Write-Host "tidy: no findings"
} else {
    Write-Host "tidy: findings above (exit $status)"
}
exit $status
