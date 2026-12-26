#!/bin/bash
# Installs MoltenVK (Vulkan on Metal) with Homebrew; log in vk_setup.txt.
C="$(cd "$(dirname "$0")" && pwd)"
{
  date
  export HOMEBREW_NO_AUTO_UPDATE=1
  /opt/homebrew/bin/brew install molten-vk
  echo "exit=$?"
  ls -la /opt/homebrew/lib/libMoltenVK.dylib
  /opt/homebrew/bin/brew info molten-vk | head -3
} > "$C/vk_setup.txt" 2>&1
echo "done, you can close this window"
