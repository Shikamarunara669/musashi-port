#!/bin/bash
# Reports what Vulkan/MoltenVK pieces this Mac has (writes vk_check.txt next to this script).
C="$(cd "$(dirname "$0")" && pwd)"
{
  date
  sw_vers 2>/dev/null
  uname -m
  echo "brew: $(command -v brew || ls /opt/homebrew/bin/brew /usr/local/bin/brew 2>/dev/null)"
  for d in /opt/homebrew/lib /usr/local/lib "$HOME/VulkanSDK"; do ls -d "$d"/libMoltenVK* "$d"/libvulkan* 2>/dev/null; done
  ls -d "$HOME"/VulkanSDK/*/macOS/lib/libMoltenVK.dylib 2>/dev/null
  echo "xcodebuild: $(xcode-select -p 2>/dev/null) $(xcodebuild -version 2>/dev/null | head -1)"
  echo "cmake: $(command -v cmake) ninja: $(command -v ninja) python3: $(command -v python3)"
} > "$C/vk_check.txt" 2>&1
echo "done, you can close this window"
