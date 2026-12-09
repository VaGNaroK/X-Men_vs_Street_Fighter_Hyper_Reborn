#!/usr/bin/env bash
# ==============================================================================
# Clean-Room Linux AppImage Builder for X-Men vs. Street Fighter: Hyper Reborn
# Spec 015 — Phase 2
#
# Usage:
#   ./packaging/build_appimage.sh
#
# Output:
#   dist/XMVSF-Hyper-Reborn-x86_64.AppImage  (if appimagetool is available)
#   AppDir/                                  (always staged & verified Clean-Room)
# ==============================================================================
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_VERSION="$(head -n 1 "${ROOT_DIR}/VERSION" | tr -d '\r\n ')"
BUILD_DIR="${ROOT_DIR}/build-appimage"
APPDIR="${ROOT_DIR}/AppDir"
DIST_DIR="${ROOT_DIR}/dist"
OUT_APPIMAGE="${DIST_DIR}/XMVSF-Hyper-Reborn-v${APP_VERSION}-x86_64.AppImage"

echo "=== Building X-Men vs. Street Fighter: Hyper Reborn v${APP_VERSION} (Linux AppImage) ==="

echo "=== [1/5] Building Clean-Room C++20 binaries (-DXMVSF_ENABLE_RECOMP=OFF) ==="
GEN_ARGS=()
if command -v ninja >/dev/null 2>&1; then
    GEN_ARGS=(-G Ninja)
fi
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" "${GEN_ARGS[@]}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DXMVSF_ENABLE_RECOMP=OFF \
    -DBUILD_TESTING=OFF
cmake --build "${BUILD_DIR}" --target xmvsf_extract xmvsf_recomp xmvsf_runtime

echo "=== [2/5] Staging AppDir ==="
rm -rf "${APPDIR}"
mkdir -p "${APPDIR}/usr/bin" "${APPDIR}/usr/lib" "${APPDIR}/usr/share/xmvsf" "${DIST_DIR}"

cp "${BUILD_DIR}/xmvsf_extract" "${APPDIR}/usr/bin/"
cp "${BUILD_DIR}/xmvsf_recomp"  "${APPDIR}/usr/bin/"
cp "${BUILD_DIR}/xmvsf_runtime" "${APPDIR}/usr/bin/"
cp "${ROOT_DIR}/VERSION"        "${APPDIR}/usr/share/xmvsf/VERSION"

# Bundle SDL2 shared library (if dynamically linked)
SDL2_LIB="$(ldd "${BUILD_DIR}/xmvsf_runtime" | awk '/libSDL2-2\.0\.so/{print $3; exit}')"
if [[ -n "${SDL2_LIB}" && -f "${SDL2_LIB}" ]]; then
    cp -L "${SDL2_LIB}" "${APPDIR}/usr/lib/"
    echo "Bundled SDL2: ${SDL2_LIB}"
fi

echo "=== [3/5] Staging GUI Launcher ==="
if command -v pyinstaller >/dev/null 2>&1; then
    echo "PyInstaller detected — freezing standalone CustomTkinter launcher..."
    PYI_WORK="${BUILD_DIR}/pyinstaller_work"
    PYI_ARGS=(--onefile --clean --name xmvsf_launcher --distpath "${APPDIR}/usr/bin" --workpath "${PYI_WORK}" --specpath "${PYI_WORK}")
    if python3 -c "import customtkinter" >/dev/null 2>&1; then
        PYI_ARGS+=(--collect-all customtkinter)
    fi
    pyinstaller "${PYI_ARGS[@]}" "${ROOT_DIR}/tools/xmvsf_launcher.py"
else
    echo "PyInstaller not installed — bundling Python launcher script + wrapper."
    cp "${ROOT_DIR}/tools/xmvsf_launcher.py" "${APPDIR}/usr/share/xmvsf/xmvsf_launcher.py"
    cat > "${APPDIR}/usr/bin/xmvsf_launcher" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
exec python3 "${APPDIR}/usr/share/xmvsf/xmvsf_launcher.py" "$@"
EOF
    chmod +x "${APPDIR}/usr/bin/xmvsf_launcher"
fi

# Desktop entry, icon, and AppRun
cp "${ROOT_DIR}/packaging/xmvsf-hyper-reborn.desktop" "${APPDIR}/xmvsf-hyper-reborn.desktop"
cp "${ROOT_DIR}/packaging/xmvsf.svg" "${APPDIR}/xmvsf.svg"
ln -sf xmvsf.svg "${APPDIR}/.DirIcon"

cat > "${APPDIR}/AppRun" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail
export APPDIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export LD_LIBRARY_PATH="${APPDIR}/usr/lib:${LD_LIBRARY_PATH:-}"
exec "${APPDIR}/usr/bin/xmvsf_launcher" "$@"
EOF
chmod +x "${APPDIR}/AppRun"

echo "=== [4/5] Clean-Room Audit on AppDir ==="
if find "${APPDIR}" \( -name "*.key" -o -name "rom_data.bin" -o -name "gfx_4bpp.bin" -o -name "xvs.*" -o -name "xvse.*" \) | grep -q .; then
    echo "[ERROR] Clean-Room audit FAILED: proprietary files found inside AppDir!" >&2
    exit 1
fi
echo "[PASS] AppDir is 100% Clean-Room."

echo "=== [5/5] Building AppImage ==="
APPIMAGETOOL_BIN="${APPIMAGETOOL:-}"
if [[ -z "${APPIMAGETOOL_BIN}" ]] && command -v appimagetool >/dev/null 2>&1; then
    APPIMAGETOOL_BIN="$(command -v appimagetool)"
fi

if [[ -n "${APPIMAGETOOL_BIN}" && -x "${APPIMAGETOOL_BIN}" ]]; then
    ARCH=x86_64 "${APPIMAGETOOL_BIN}" "${APPDIR}" "${OUT_APPIMAGE}"
    chmod +x "${OUT_APPIMAGE}"
    echo "[DONE] Created ${OUT_APPIMAGE}"
else
    echo "[INFO] appimagetool not found on PATH. AppDir is staged and verified at: ${APPDIR}"
    echo "       To finalize the .AppImage locally, install appimagetool and run:"
    echo "       ARCH=x86_64 appimagetool \"${APPDIR}\" \"${OUT_APPIMAGE}\""
fi
