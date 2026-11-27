#!/usr/bin/env bash
# Build flower engine (dark editor) on macOS against MoltenVK.
# Requirements: Xcode 16+ (or Homebrew LLVM) for C++20 std::format, cmake >= 3.14,
#               LunarG Vulkan SDK for macOS (https://vulkan.lunarg.com) - provides loader, MoltenVK, glslc, validation layers.
set -euo pipefail
cd "$(dirname "$0")"

# Locate the Vulkan SDK.
if [[ -z "${VULKAN_SDK:-}" ]]; then
  sdk_root="$(ls -d "$HOME"/VulkanSDK/*/ 2>/dev/null | sort -V | tail -n1 || true)"
  if [[ -n "$sdk_root" && -f "$sdk_root/setup-env.sh" ]]; then
    # shellcheck disable=SC1091
    source "$sdk_root/setup-env.sh"
  fi
fi
if [[ -z "${VULKAN_SDK:-}" ]]; then
  echo "error: Vulkan SDK not found. Install it from https://vulkan.lunarg.com and 'source <sdk>/setup-env.sh'." >&2
  exit 1
fi
command -v glslc >/dev/null || { echo "error: glslc not found in \$VULKAN_SDK/bin ($VULKAN_SDK)" >&2; exit 1; }
command -v cmake >/dev/null || { echo "error: cmake not found (brew install cmake)" >&2; exit 1; }

BUILD_TYPE="${BUILD_TYPE:-Release}"
cmake -S . -B build -DCMAKE_BUILD_TYPE="$BUILD_TYPE" -DCMAKE_OSX_ARCHITECTURES="$(uname -m)"
cmake --build build --target dark -j "$(sysctl -n hw.ncpu)"
echo "Built: $(pwd)/build/dark   (run with ./run_macos.sh)"
