#!/bin/bash
# Lists what Vulkan / MoltenVK pieces are on this Mac (read-only).
OUT="$(dirname "$0")/probe_vulkan.txt"
{
echo "date: $(date)"; sw_vers; uname -m
echo "--- brew"; command -v brew; brew --prefix 2>/dev/null
for p in molten-vk vulkan-headers vulkan-loader glslang shaderc spirv-tools vulkan-tools; do echo "$p: $(brew list --versions $p 2>/dev/null)"; done
echo "--- libs"; ls -la /opt/homebrew/lib/libMoltenVK* /opt/homebrew/lib/libvulkan* /usr/local/lib/libMoltenVK* /usr/local/lib/libvulkan* 2>&1
ls -d ~/VulkanSDK/* 2>&1
echo "--- icd"; ls /opt/homebrew/etc/vulkan/icd.d /usr/local/etc/vulkan/icd.d /usr/local/share/vulkan/icd.d 2>&1
echo "--- tools"; command -v glslangValidator glslc spirv-cross vulkaninfo
command -v vulkaninfo >/dev/null && vulkaninfo --summary 2>&1 | head -40
} > "$OUT" 2>&1
echo "probe written to $OUT"
