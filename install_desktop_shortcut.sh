#!/bin/sh

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
INSTALL_DIR="${SCRIPT_DIR}/install_sx"
DESKTOP_SRC="${INSTALL_DIR}/share/applications/guvcview.desktop"
DESKTOP_DST="${HOME}/.local/share/applications/guvcview.desktop"

if [ ! -f "${DESKTOP_SRC}" ]; then
    echo "Missing ${DESKTOP_SRC}. Run ./one_key_build.sh install first." >&2
    exit 1
fi

install -Dm644 "${DESKTOP_SRC}" "${DESKTOP_DST}"

if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "${HOME}/.local/share/applications" >/dev/null 2>&1 || true
fi

if command -v gsettings >/dev/null 2>&1; then
    favorites="$(gsettings get org.gnome.shell favorite-apps)"
    case "${favorites}" in
        *"'guvcview.desktop'"*)
            ;;
        *)
        if [ "${favorites}" = "@as []" ] || [ "${favorites}" = "[]" ]; then
            gsettings set org.gnome.shell favorite-apps "['guvcview.desktop']"
        else
            favorites="${favorites%]}"
            gsettings set org.gnome.shell favorite-apps "${favorites}, 'guvcview.desktop']"
        fi
            ;;
    esac
fi

echo "Installed desktop shortcut: ${DESKTOP_DST}"
