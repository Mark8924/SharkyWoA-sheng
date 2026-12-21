#!/usr/bin/env bash
# WIN_CC is one executable in both build_all_drivers and SM8550Kit.
# Keep the WDK case-folding VFS, assembly, PCH and links on plain Clang.
set -eu
compile=false
for arg in "$@"; do
  case "$arg" in
    -ivfsoverlay*|*.S|*.s|*pch*|*-header) exec clang-18 "$@" ;;
    -c) compile=true ;;
  esac
done
if [[ "$compile" == true ]]; then
  exec ccache clang-18 "$@"
fi
exec clang-18 "$@"
