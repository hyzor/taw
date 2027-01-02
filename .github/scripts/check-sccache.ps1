<#
Prints sccache's statistics for the build that just ran and fails when sccache executed no compile at all (requests it can't cache don't count): the build
then ran uncached without saying so, as every Windows CI build did while CMake's ccache lookup overrode the launcher. Call after the build, before stopping the server. CI-only, so no .sh counterpart.
#>
$ErrorActionPreference = 'Stop'
sccache --show-stats
$json = sccache --show-stats --stats-format=json | Out-String
try {
    $requests = [int64](ConvertFrom-Json $json).stats.requests_executed
} catch {
    throw "could not read sccache's statistics: $json"
}
if ($requests -le 0) {
    throw "sccache served no compiles: the build ran without the compiler cache (check the 'Compiler launcher' line of the configure output)"
}
Write-Host "sccache served $requests compile requests"
