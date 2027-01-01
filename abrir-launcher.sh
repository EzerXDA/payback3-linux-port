#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# Usa Kepler-Mesa-MOD Vulkan automaticamente se presente na maquina
KEPLER_ICD="$HOME/.local/kepler-mesa-mod/share/vulkan/icd.d/nouveau_icd.x86_64.json"
if [[ -f "$KEPLER_ICD" && -z "${VK_DRIVER_FILES:-}" ]]; then
    export VK_DRIVER_FILES="$KEPLER_ICD"
    export VK_ICD_FILENAMES="$KEPLER_ICD"
fi

exec ./payback3-up --lanzador "$@"
