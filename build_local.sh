#!/usr/bin/env bash
# Compile abpm dans le dossier build/ (seuls les fichiers modifiés sont recompilés)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

if [[ ! -f build/CMakeCache.txt ]]; then
    cmake -B build -S .
fi
cmake --build build -j"$(nproc)"
