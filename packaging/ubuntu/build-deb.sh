#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
VERSION="$(head -n 1 "${ROOT_DIR}/version" | tr -d '[:space:]')"
ARCH="$(dpkg --print-architecture)"
STAGE_DIR="${BUILD_DIR}/deb-stage"
DEB_OUT="${BUILD_DIR}/karabiner-elements_${VERSION}_${ARCH}.deb"

echo "==> Building Karabiner-Elements ${VERSION} (${ARCH})..."
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DKARABINER_BUILD_TESTS=ON
cmake --build "${BUILD_DIR}" -j"$(nproc)"

echo "==> Running unit tests..."
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "==> Staging package tree..."
rm -rf "${STAGE_DIR}"
DESTDIR="${STAGE_DIR}" cmake --install "${BUILD_DIR}"

# Install launcher scripts
install -Dm755 "${ROOT_DIR}/packaging/common/bin/karabiner-settings" "${STAGE_DIR}/usr/bin/karabiner-settings"
install -Dm755 "${ROOT_DIR}/packaging/common/bin/karabiner-event-viewer" "${STAGE_DIR}/usr/bin/karabiner-event-viewer"
install -Dm755 "${ROOT_DIR}/packaging/common/bin/karabiner-tray" "${STAGE_DIR}/usr/bin/karabiner-tray"

# Install systemd system & user units
install -Dm644 "${ROOT_DIR}/packaging/common/systemd/karabiner-core-service.service" \
    "${STAGE_DIR}/usr/lib/systemd/system/karabiner-core-service.service"
for unit in karabiner-console-user-server.service karabiner-core-service-agent.service karabiner-multitouch-extension.service karabiner-tray.service; do
    install -Dm644 "${ROOT_DIR}/packaging/common/systemd/${unit}" \
        "${STAGE_DIR}/usr/lib/systemd/user/${unit}"
done

# Install udev rule & kernel module load config
install -Dm644 "${ROOT_DIR}/packaging/common/udev/99-karabiner-elements.rules" \
    "${STAGE_DIR}/usr/lib/udev/rules.d/99-karabiner-elements.rules"
install -Dm644 "${ROOT_DIR}/packaging/common/modules-load/karabiner-uinput.conf" \
    "${STAGE_DIR}/usr/lib/modules-load.d/karabiner-uinput.conf"

# Install desktop entries & icons
install -Dm644 "${ROOT_DIR}/packaging/common/desktop/karabiner-settings.desktop" \
    "${STAGE_DIR}/usr/share/applications/karabiner-settings.desktop"
install -Dm644 "${ROOT_DIR}/packaging/common/desktop/karabiner-event-viewer.desktop" \
    "${STAGE_DIR}/usr/share/applications/karabiner-event-viewer.desktop"
install -Dm644 "${ROOT_DIR}/packaging/common/icons/karabiner-elements.svg" \
    "${STAGE_DIR}/usr/share/icons/hicolor/scalable/apps/karabiner-elements.svg"
install -Dm644 "${ROOT_DIR}/packaging/common/icons/karabiner-event-viewer.svg" \
    "${STAGE_DIR}/usr/share/icons/hicolor/scalable/apps/karabiner-event-viewer.svg"
install -Dm644 "${ROOT_DIR}/packaging/common/icons/karabiner-elements-symbolic.svg" \
    "${STAGE_DIR}/usr/share/icons/hicolor/scalable/status/karabiner-elements-symbolic.svg"
install -Dm644 "${ROOT_DIR}/packaging/common/icons/karabiner-elements-symbolic.svg" \
    "${STAGE_DIR}/usr/share/karabiner-elements/icons/karabiner-elements-symbolic.svg"
install -Dm644 "${ROOT_DIR}/packaging/common/icons/karabiner-elements.svg" \
    "${STAGE_DIR}/usr/share/karabiner-elements/icons/karabiner-elements.svg"

# Debian control metadata
mkdir -p "${STAGE_DIR}/DEBIAN"
sed -e "s/@VERSION@/${VERSION}/g" -e "s/@ARCH@/${ARCH}/g" \
    "${ROOT_DIR}/packaging/ubuntu/debian/control.in" > "${STAGE_DIR}/DEBIAN/control"
install -Dm755 "${ROOT_DIR}/packaging/ubuntu/debian/postinst" "${STAGE_DIR}/DEBIAN/postinst"
install -Dm755 "${ROOT_DIR}/packaging/ubuntu/debian/prerm" "${STAGE_DIR}/DEBIAN/prerm"
install -Dm755 "${ROOT_DIR}/packaging/ubuntu/debian/postrm" "${STAGE_DIR}/DEBIAN/postrm"

echo "==> Building ${DEB_OUT}..."
dpkg-deb --build --root-owner-group "${STAGE_DIR}" "${DEB_OUT}"

echo "==> Done: ${DEB_OUT}"
ls -lh "${DEB_OUT}"
