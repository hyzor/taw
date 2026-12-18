<#
Installs the pinned Windows CI toolchain (.github/workflows/ci.yml, Windows jobs; docs/plan-history.md Track X.4):
LLVM 23.1.7 (clang-cl, the same major as on Linux and the Windows dev machine; the image's is 20.x), CMake, Ninja,
sccache and the Vulkan SDK (for glslc), from SHA256-verified downloads. Then puts them on PATH for the job's later
steps (GITHUB_PATH, GITHUB_ENV).

The workflow caches what this installs (PLAN Track C.7), keyed on this file's hash: a restored cache skips the
downloads, so changing a version or checksum here is what refreshes the cache. CI-only, so no .sh counterpart.

Usage: install-windows-tools.ps1 -Tools <directory>   (the cached tools directory; the Vulkan SDK goes to $VulkanRoot)
#>
param(
    [Parameter(Mandatory)][string]$Tools
)

$ErrorActionPreference = 'Stop'
$VulkanRoot = 'C:\VulkanSDK\1.4.363.0'
$llvmBin = Join-Path $Tools 'llvm/clang+llvm-23.1.7-x86_64-pc-windows-msvc/bin'
$cmakeBin = Join-Path $Tools 'cmake-4.4.4-windows-x86_64/bin'
$ninjaDir = Join-Path $Tools 'ninja'
$sccacheDir = Join-Path $Tools 'sccache-v0.21.0-x86_64-pc-windows-msvc'
# Written last, so a cache saved after a half-finished install isn't taken for a complete one.
$marker = Join-Path $Tools 'installed'

New-Item -ItemType Directory -Force $Tools | Out-Null
function Get-VerifiedTool($url, $name, $sha256) {
    $file = Join-Path $Tools $name
    Invoke-WebRequest -Uri $url -OutFile $file -UseBasicParsing
    if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $sha256) { throw "SHA256 mismatch for $name" }
    $file
}

if (Test-Path $marker) {
    Write-Host "Pinned tools restored from the cache"
} else {
    $llvm = Get-VerifiedTool 'https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.7/clang+llvm-23.1.7-x86_64-pc-windows-msvc.tar.zst' 'llvm.tar.zst' '525654AF41500B4EAD89A02F1657D23FC1351FFB3950A936155FD19BF77C5322'
    $cmake = Get-VerifiedTool 'https://github.com/Kitware/CMake/releases/download/v4.4.4/cmake-4.4.4-windows-x86_64.zip' 'cmake.zip' 'BACE36E94B31C68AB6FA295F26DFA11219E0701CF7C94B0284A7D1CB13DAC536'
    $ninja = Get-VerifiedTool 'https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip' 'ninja.zip' '07FC8261B42B20E71D1720B39068C2E14FFCEE6396B76FB7A795FB460B78DC65'
    $sccache = Get-VerifiedTool 'https://github.com/mozilla/sccache/releases/download/v0.21.0/sccache-v0.21.0-x86_64-pc-windows-msvc.zip' 'sccache.zip' '1A2B19E68170CE500784A9D252C2A63EECA37FE5649BCCB6A6BC681072241A34'
    # 7z, not the inbox tar: bsdtar refuses this tarball's zstd frame ("requires too much memory for decoding",
    # reproduced locally and on the runner). Two passes: .tar.zst -> .tar -> tree.
    $llvmDir = Join-Path $Tools 'llvm'
    New-Item -ItemType Directory -Force $llvmDir | Out-Null
    7z x $llvm "-o$llvmDir" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "extracting LLVM (zstd) failed ($LASTEXITCODE)" }
    $llvmTar = Get-ChildItem $llvmDir -Filter '*.tar' | Select-Object -First 1
    7z x $llvmTar.FullName "-o$llvmDir" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "extracting LLVM (tar) failed ($LASTEXITCODE)" }
    Expand-Archive $cmake -DestinationPath $Tools -Force
    Expand-Archive $ninja -DestinationPath $ninjaDir -Force
    Expand-Archive $sccache -DestinationPath $Tools -Force
    # The archives aren't needed once unpacked; left in place they would more than double the cache. Nor are
    # LLVM's own libraries and headers, for programs built against LLVM: most of its unpacked size. The compiler's
    # headers and runtimes (ASan included) are under lib/clang and stay.
    Remove-Item $llvm, $llvmTar.FullName, $cmake, $ninja, $sccache -Force
    $llvmRoot = Split-Path $llvmBin -Parent
    Remove-Item (Join-Path $llvmRoot 'include') -Recurse -Force
    Get-ChildItem (Join-Path $llvmRoot 'lib') -Filter '*.lib' -File | Remove-Item -Force
    New-Item -ItemType File $marker | Out-Null
    $size = (Get-ChildItem $Tools -Recurse -File | Measure-Object Length -Sum).Sum / 1MB
    Write-Host ("Installed tools: {0:N0} MB (cached after the job)" -f $size)
}

# The SDK installs outside $Tools; the workflow caches its directory too. glslc is what the build needs from it.
if (Test-Path (Join-Path $VulkanRoot 'Bin/glslc.exe')) {
    Write-Host "Vulkan SDK restored from the cache"
} else {
    $vulkan = Get-VerifiedTool 'https://sdk.lunarg.com/sdk/download/1.4.363.0/windows/vulkansdk-windows-X64-1.4.363.0.exe' 'vulkansdk.exe' '94A82D378F7A5E3E54C9DB7D2FB7016AF136E14AC0A18DBF0F2F67A36352D141'
    $vulkanProc = Start-Process -FilePath $vulkan -ArgumentList "install --accept-licenses --confirm-command --accept-messages --root=$VulkanRoot" -Wait -PassThru
    if ($vulkanProc.ExitCode -ne 0) { throw "Vulkan SDK installer exited $($vulkanProc.ExitCode)" }
    Remove-Item $vulkan -Force
}

# The validation layer: the SDK installer registers it, but a cache restores files, not registry entries, so it is
# registered on every run. In HKLM, because the runner's steps run elevated and the loader ignores VK_LAYER_PATH for
# elevated processes (as for drivers, HANDBOOK F-041). Without it, Debug runs would request validation and get none.
$layer = Get-ChildItem $VulkanRoot -Recurse -Filter 'VkLayer_khronos_validation.json' | Select-Object -First 1
if (-not $layer) { throw "VkLayer_khronos_validation.json not found under $VulkanRoot" }
& reg.exe add 'HKLM\SOFTWARE\Khronos\Vulkan\ExplicitLayers' /v $layer.FullName /t REG_DWORD /d 0 /f
if ($LASTEXITCODE -ne 0) { throw "registering the validation layer failed ($LASTEXITCODE)" }

foreach ($dir in $llvmBin, $cmakeBin, $ninjaDir, $sccacheDir, (Join-Path $VulkanRoot 'Bin')) {
    if (-not (Test-Path $dir)) { throw "tool directory missing: $dir" }
    $dir | Out-File -FilePath $env:GITHUB_PATH -Append -Encoding utf8
}
"VULKAN_SDK=$VulkanRoot" | Out-File -FilePath $env:GITHUB_ENV -Append -Encoding utf8
