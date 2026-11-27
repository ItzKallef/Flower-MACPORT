#!/usr/bin/env bash
# Run the editor on macOS through MoltenVK. The engine resolves config/, shader/, font/ ... relative to install/.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"

if [[ -z "${VULKAN_SDK:-}" ]]; then
  sdk_root="$(ls -d "$HOME"/VulkanSDK/*/ 2>/dev/null | sort -V | tail -n1 || true)"
  # shellcheck disable=SC1091
  [[ -n "$sdk_root" && -f "$sdk_root/setup-env.sh" ]] && source "$sdk_root/setup-env.sh"
fi
: "${VULKAN_SDK:?Vulkan SDK not found, install it from https://vulkan.lunarg.com}"

# The engine's bindless textures/buffers need VK_EXT_descriptor_indexing, which MoltenVK implements with Metal argument buffers.
export MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS="${MVK_CONFIG_USE_METAL_ARGUMENT_BUFFERS:-1}"

cd "$here/install"
exec "$here/build/dark" "$@"
