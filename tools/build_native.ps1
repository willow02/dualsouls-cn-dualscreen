[CmdletBinding()]
param(
    [string]$WorkspaceRoot = '',
    [string]$NdkBin = '',
    [string]$GumDir = '',
    [string]$Output = ''
)

$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$native = Join-Path $repo 'native'
if (-not $WorkspaceRoot) {
    $WorkspaceRoot = Split-Path -Parent (Split-Path -Parent $repo)
}
if (-not $NdkBin) {
    $NdkBin = Join-Path $WorkspaceRoot 'toolchain\ndk\android-ndk-r27d\toolchains\llvm\prebuilt\windows-x86_64\bin'
}
if (-not $GumDir) { $GumDir = Join-Path $WorkspaceRoot 'toolchain\gum' }
if (-not $Output) { $Output = Join-Path $repo 'native\build\libhkrpduo.so' }
$sources = @(
    'hkrpduo.c', 'save_recovery.c',
    'il2cpp_reflect.c', 'zh_l10n.c',
    'dialogue_fix.c', 'charm_item_fix.c',
    'menu_touch.c', 'hud_tutorial_fix.c', 'map_fit.c', 'map_pan.c', 'equipped_charms.c',
    'portable\hk_logic.c'
) | ForEach-Object { Join-Path $native $_ }

$clang = Join-Path $NdkBin 'aarch64-linux-android26-clang.cmd'
$gum = Join-Path $GumDir 'libfrida-gum.a'
foreach ($required in @($clang, $gum) + $sources) {
    if (-not (Test-Path $required -PathType Leaf)) { throw "Missing native build input: $required" }
}
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Output) | Out-Null
& $clang -shared -fPIC -O2 -DANDROID -ffunction-sections -fdata-sections -fvisibility=hidden `
    -I $GumDir -I $native @sources $gum '-Wl,--gc-sections' '-Wl,--exclude-libs,ALL' `
    -llog -landroid -lm -latomic -pthread -s -o $Output
if ($LASTEXITCODE -ne 0) { throw "Native compilation failed: $LASTEXITCODE" }

$item = Get-Item $Output
$hash = (Get-FileHash $Output -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Output "$($item.Name) $($item.Length) bytes SHA256 $hash"
