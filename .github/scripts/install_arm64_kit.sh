#!/usr/bin/env bash
# Match the SDK and WDK header versions used in adreno740-ci.yml.
set -euo pipefail
sudo apt-get update
sudo apt-get install -y clang-18 lld-18 llvm-18 osslsigncode ccache
if [[ ${KIT_HIT:-} == true && -f "$RUNNER_TEMP/wdk/c/.complete" ]]; then
  exit 0
fi
for pkg in Microsoft.Windows.WDK.ARM64 Microsoft.Windows.SDK.CPP; do
  curl -fsSL --retry 3 "https://www.nuget.org/api/v2/package/$pkg/10.0.26100.2454" -o "$RUNNER_TEMP/kit.zip"
  unzip -qo "$RUNNER_TEMP/kit.zip" 'c/Include/*' -d "$RUNNER_TEMP/wdk"
  if [[ "$pkg" == Microsoft.Windows.WDK.ARM64 ]]; then
    unzip -qo "$RUNNER_TEMP/kit.zip" 'c/Lib/*' -d "$RUNNER_TEMP/wdk"
  fi
done
touch "$RUNNER_TEMP/wdk/c/.complete"
