#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS_DIR="${ROOT_DIR}/tools"
DEST="${TOOLS_DIR}/arm-gnu-toolchain"
VER="13.3.rel1"
TARBALL="arm-gnu-toolchain-${VER}-x86_64-arm-none-eabi.tar.xz"
URL="https://developer.arm.com/-/media/Files/downloads/gnu/${VER}/binrel/${TARBALL}"

if [ -x "${DEST}/bin/arm-none-eabi-gcc" ]; then
    echo "[skip] Arm GNU Toolchain already installed at ${DEST}"
    "${DEST}/bin/arm-none-eabi-gcc" --version | head -n 1
    exit 0
fi

mkdir -p "${TOOLS_DIR}"
echo "[download] ${URL}"
curl -fL --progress-bar -o "${TOOLS_DIR}/${TARBALL}" "${URL}"

echo "[extract] ${TOOLS_DIR}/${TARBALL} -> ${DEST}"
rm -rf "${DEST}"
mkdir -p "${DEST}"
tar -xf "${TOOLS_DIR}/${TARBALL}" --strip-components=1 -C "${DEST}"
rm -f "${TOOLS_DIR}/${TARBALL}"

"${DEST}/bin/arm-none-eabi-gcc" --version | head -n 1
