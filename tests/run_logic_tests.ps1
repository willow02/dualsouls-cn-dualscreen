$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $here))
$clang = Join-Path $root 'toolchain\ndk\android-ndk-r27d\toolchains\llvm\prebuilt\windows-x86_64\bin\clang.exe'
$wasm = Join-Path $here 'hk_logic.wasm'
$exports = 'hk_charm_for_sorted_row','hk_charm_sort_ascending','hk_world_to_norm','hk_menu_target_from_bounds','hk_dialogue_shift_x','hk_ctrl_vertical_center_shift','hk_ctrl_desc_top_limit','hk_detail_desc_shift_y','hk_charm_detail_shifts','hk_map_pan_limits','hk_map_clamp_pan','hk_map_room_values_usable','hk_map_room_sync_action' | ForEach-Object { "-Wl,--export=$_" }
& $clang '--target=wasm32-unknown-unknown' -O2 -nostdlib '-Wl,--no-entry' @exports -o $wasm (Join-Path $here '..\native\portable\hk_logic.c')
if ($LASTEXITCODE -ne 0) { throw "host compiler failed ($LASTEXITCODE)" }
$node = $env:HK_TEST_NODE
if (-not $node) {
  $command = Get-Command node -ErrorAction SilentlyContinue
  if ($command) { $node = $command.Source }
}
if (-not $node -or -not (Test-Path $node)) { throw 'Set HK_TEST_NODE to a Node.js executable, or put node on PATH.' }
& $node (Join-Path $here 'test_hk_logic.mjs')
if ($LASTEXITCODE -ne 0) { throw "host logic tests failed ($LASTEXITCODE)" }
