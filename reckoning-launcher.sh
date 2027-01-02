#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# Suporte nativo a AMD (RADV), Intel (ANV) e NVIDIA!
# So ativa o ICD do Kepler-Mesa-MOD se existir na maquina E nao houver GPU AMD dedicada (0x1002).
KEPLER_ICD="$HOME/.local/kepler-mesa-mod/share/vulkan/icd.d/nouveau_icd.x86_64.json"
HAS_AMD_GPU=0
for v in /sys/bus/pci/devices/*/vendor; do
    [[ -r "$v" ]] && grep -qi "0x1002" "$v" && HAS_AMD_GPU=1 && break
done
if [[ "$HAS_AMD_GPU" -eq 0 && -f "$KEPLER_ICD" && -z "${VK_DRIVER_FILES:-}" ]]; then
    export VK_DRIVER_FILES="$KEPLER_ICD"
    export VK_ICD_FILENAMES="$KEPLER_ICD"
fi

exec ./payback3-up --lanzador "$@"
