#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
ARCH_DIR="${ROOT_DIR}/packaging/arch"
OUT_DIR="${ROOT_DIR}/build"
VERSION="$(head -n 1 "${ROOT_DIR}/version" | tr -d '[:space:]')"

MODE="native"
VERIFY_INSTALL=0
for arg in "$@"; do
    case "${arg}" in
        --docker) MODE="docker" ;;
        --verify-install) VERIFY_INSTALL=1 ;;
        -h|--help)
            echo "Usage: $0 [--docker] [--verify-install]"
            echo "  --docker          Build inside an archlinux:base-devel Docker container (e.g. from Ubuntu)"
            echo "  --verify-install  Also test installing the built .pkg.tar.zst inside the container"
            exit 0
            ;;
        *)
            echo "Unknown argument: ${arg}" >&2
            exit 1
            ;;
    esac
done

mkdir -p "${OUT_DIR}"

if [[ "${MODE}" == "native" ]]; then
    if ! command -v makepkg >/dev/null 2>&1; then
        echo "makepkg not found. On non-Arch hosts (e.g. Ubuntu), pass --docker." >&2
        exit 1
    fi
    TMP_BUILD="$(mktemp -d)"
    trap 'rm -rf "${TMP_BUILD}"' EXIT
    cp "${ARCH_DIR}/PKGBUILD" "${ARCH_DIR}/karabiner-elements.install" "${TMP_BUILD}/"
    sed -i "s/^pkgver=.*/pkgver=${VERSION}/" "${TMP_BUILD}/PKGBUILD"
    (
        cd "${TMP_BUILD}"
        KARABINER_SRC_DIR="${ROOT_DIR}" PKGDEST="${OUT_DIR}" makepkg -sf --noconfirm
    )
    ls -lh "${OUT_DIR}"/karabiner-elements-*.pkg.tar.zst
    exit 0
fi

# Docker mode: build on Arch Linux container from any Linux host (e.g. Ubuntu)
if ! command -v docker >/dev/null 2>&1; then
    echo "docker not found. Please install Docker to cross-build Arch packages." >&2
    exit 1
fi

ARCH_IMAGE="${ARCH_DOCKER_IMAGE:-ghcr.io/archlinux/archlinux:base-devel}"
echo "==> Building Arch / Omarchy package (${VERSION}) in ${ARCH_IMAGE} container..."
docker run --rm \
    -v "${ROOT_DIR}:/src:ro" \
    -v "${OUT_DIR}:/out" \
    -e "VERSION=${VERSION}" \
    -e "VERIFY_INSTALL=${VERIFY_INSTALL}" \
    -e "ARCH_MIRROR=${ARCH_MIRROR:-}" \
    "${ARCH_IMAGE}" \
    bash -euo pipefail -c '
        # Prefer fast mirrors if configured or fallback to official mirrorlist
        if [[ -n "${ARCH_MIRROR:-}" ]]; then
            echo "Server = ${ARCH_MIRROR}" > /etc/pacman.d/mirrorlist
        fi
        echo "==> Updating Arch packages & installing build/runtime dependencies..."
        pacman -Syu --noconfirm --needed \
            cmake ninja pkgconf gcc \
            libevdev systemd-libs \
            python python-gobject gtk4 libadwaita libnotify

        useradd -m builder
        echo "builder ALL=(ALL) NOPASSWD: ALL" >> /etc/sudoers

        mkdir -p /tmp/pkgbuild /tmp/pkgout
        cp /src/packaging/arch/PKGBUILD /src/packaging/arch/karabiner-elements.install /tmp/pkgbuild/
        sed -i "s/^pkgver=.*/pkgver=${VERSION}/" /tmp/pkgbuild/PKGBUILD
        chown -R builder:builder /tmp/pkgbuild /tmp/pkgout

        echo "==> Running makepkg (build + ctest + package)..."
        su - builder -c "cd /tmp/pkgbuild && KARABINER_SRC_DIR=/src PKGDEST=/tmp/pkgout makepkg -f --noconfirm"

        PKG_FILE="$(ls /tmp/pkgout/karabiner-elements-*.pkg.tar.zst | head -n 1)"
        echo "==> Built package: ${PKG_FILE}"
        cp -v "${PKG_FILE}" /out/
        chown --reference=/out /out/"$(basename "${PKG_FILE}")"

        if [[ "${VERIFY_INSTALL}" == "1" ]]; then
            echo "==> Verifying pacman -U install & package contents..."
            pacman -Qlp "${PKG_FILE}" | head -n 40
            pacman -U --noconfirm "${PKG_FILE}"
            python3 -c "import sys; sys.path.insert(0, \"/usr/share/karabiner-elements\"); import karabiner_gui.bridge, karabiner_gui.rule_editor, karabiner_gui.key_picker; print(\"GUI imports OK\")"
            ls -la /usr/bin/karabiner-* /usr/lib/karabiner-elements/libkarabiner_gui_bridge.so /usr/share/karabiner-elements/hyprland-karabiner.conf
        fi
    '

echo "==> Done:"
ls -lh "${OUT_DIR}"/karabiner-elements-*.pkg.tar.zst
