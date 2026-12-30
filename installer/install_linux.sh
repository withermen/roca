#!/usr/bin/env bash
set -euo pipefail

# Dark Theme ANSI Palette (#121418, #1E222A, #E6EDF3, #3B82F6)
RST='\033[0m'
BOLD='\033[1m'
FG_TEXT='\033[38;2;230;237;243m'
FG_MUTED='\033[38;2;139;148;158m'
FG_ACCENT='\033[38;2;59;130;246m'
FG_OK='\033[38;2;34;197;94m'
FG_ERR='\033[38;2;239;68;68m'
BG_CARD='\033[48;2;30;34;42m'

INSTALL_DIR="${HOME}/.local/roca"
FORCE_CLI=0
AUTO_YES=0

usage() {
    cat <<EOF
Usage: $0 [options]
  --prefix <dir>   Installation directory (default: ~/.local/roca)
  --cli            Use terminal interface instead of Zenity/Yad GUI
  -y, --yes        Install without interactive confirmation
  -h, --help       Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)
            if [[ $# -lt 2 ]]; then
                echo "Error: --prefix requires a directory path." >&2
                exit 1
            fi
            INSTALL_DIR="$2"
            shift 2
            ;;
        --cli)
            FORCE_CLI=1
            shift
            ;;
        -y|--yes)
            AUTO_YES=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage
            exit 1
            ;;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

find_roca_bin() {
    local candidates=(
        "${SCRIPT_DIR}/../build/roca_v02_stage3"
        "./build/roca_v02_stage3"
        "${SCRIPT_DIR}/roca"
        "${SCRIPT_DIR}/../build/roca"
        "./roca"
        "./build/roca"
    )
    for c in "${candidates[@]}"; do
        if [[ -f "$c" ]]; then
            printf '%s\n' "$c"
            return 0
        fi
    done
    return 1
}

find_std_dir() {
    local candidates=(
        "${SCRIPT_DIR}/std"
        "${SCRIPT_DIR}/../std"
        "./std"
    )
    for c in "${candidates[@]}"; do
        if [[ -d "$c" ]]; then
            printf '%s\n' "$c"
            return 0
        fi
    done
    return 1
}

add_path_to_rc() {
    local rc_file="$1"
    local bin_dir="$2"
    local export_line="export PATH=\"${bin_dir}:\$PATH\""
    local marker="# Roca Compiler"

    if [[ ! -f "$rc_file" ]]; then
        touch "$rc_file"
    fi

    if grep -Fq "$bin_dir" "$rc_file"; then
        return 1
    fi

    {
        printf '\n%s\n' "$marker"
        printf '%s\n' "$export_line"
    } >> "$rc_file"
    return 0
}

print_banner() {
    printf "\n"
    printf "${BG_CARD}${FG_ACCENT}${BOLD}  +----------------------------------------------------------+  ${RST}\n"
    printf "${BG_CARD}${FG_TEXT}${BOLD}  |  Roca Compiler Setup v0.2.2 (Linux)                      |  ${RST}\n"
    printf "${BG_CARD}${FG_MUTED}  |  x86_64 & ARM64 Systems Programming Compiler             |  ${RST}\n"
    printf "${BG_CARD}${FG_ACCENT}${BOLD}  +----------------------------------------------------------+  ${RST}\n"
    printf "\n"
    printf "  ${FG_MUTED}Install Directory :${RST} ${FG_TEXT}%s${RST}\n" "$INSTALL_DIR"
    printf "  ${FG_MUTED}PATH Entry        :${RST} ${FG_TEXT}%s/bin${RST}\n\n" "$INSTALL_DIR"
}

confirm_gui_or_cli() {
    if [[ "$AUTO_YES" -eq 1 ]]; then
        return 0
    fi

    if [[ "$FORCE_CLI" -eq 0 && ( -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ) ]]; then
        if command -v yad >/dev/null 2>&1; then
            GTK_THEME="Adwaita:dark" yad --title="Roca Compiler Setup" \
                --text="Roca v0.2.2 will be installed to:\n\n<b>${INSTALL_DIR}</b>\n\nUpdate PATH in ~/.bashrc and ~/.zshrc?" \
                --button="Cancel:1" --button="Install:0" --width=440 --center 2>/dev/null && return 0 || return 1
        elif command -v zenity >/dev/null 2>&1; then
            GTK_THEME="Adwaita:dark" zenity --question --title="Roca Compiler Setup" \
                --text="Roca v0.2.2 will be installed to:\n\n${INSTALL_DIR}\n\nContinue installation?" \
                --ok-label="Install" --cancel-label="Cancel" --width=420 2>/dev/null && return 0 || return 1
        fi
    fi

    printf "  ${FG_ACCENT}Continue installation? [Y/n]: ${RST}"
    read -r reply
    case "${reply:-Y}" in
        [Yy]*|"") return 0 ;;
        *) return 1 ;;
    esac
}

notify_gui_done() {
    local msg="$1"
    if [[ "$FORCE_CLI" -eq 0 && ( -n "${DISPLAY:-}" || -n "${WAYLAND_DISPLAY:-}" ) ]]; then
        if command -v yad >/dev/null 2>&1; then
            GTK_THEME="Adwaita:dark" yad --title="Roca Compiler Setup" --info \
                --text="$msg" --button="OK:0" --width=400 --center 2>/dev/null || true
        elif command -v zenity >/dev/null 2>&1; then
            GTK_THEME="Adwaita:dark" zenity --info --title="Roca Compiler Setup" \
                --text="$msg" --width=400 2>/dev/null || true
        fi
    fi
}

main() {
    print_banner

    if ! confirm_gui_or_cli; then
        printf "\n  ${FG_MUTED}Installation cancelled by user.${RST}\n\n"
        exit 0
    fi

    local src_bin
    if ! src_bin="$(find_roca_bin)"; then
        printf "\n  ${FG_ERR}[ERROR] Compiler binary not found (build/roca_v02_stage3 or ./roca).${RST}\n\n" >&2
        exit 1
    fi

    local bin_dir="${INSTALL_DIR}/bin"
    local std_dir="${INSTALL_DIR}/std"
    local std_core_dir="${std_dir}/core"

    printf "  ${FG_ACCENT}[1/4]${RST} ${FG_TEXT}Creating directories...${RST}\n"
    mkdir -p "$bin_dir" "$std_core_dir"

    printf "  ${FG_ACCENT}[2/4]${RST} ${FG_TEXT}Copying roca compiler binary...${RST}\n"
    cp -f "$src_bin" "${bin_dir}/roca"
    chmod 0755 "${bin_dir}/roca"

    printf "  ${FG_ACCENT}[3/4]${RST} ${FG_TEXT}Copying standard library (std/)...${RST}\n"
    local src_std=""
    if src_std="$(find_std_dir)"; then
        cp -rf "${src_std}/." "$std_dir/"
    fi

    printf "  ${FG_ACCENT}[4/4]${RST} ${FG_TEXT}Updating shell PATH configuration...${RST}\n"
    add_path_to_rc "${HOME}/.bashrc" "$bin_dir" && \
        printf "        ${FG_OK}+ updated ~/.bashrc${RST}\n" || \
        printf "        ${FG_MUTED}= ~/.bashrc already configured${RST}\n"

    add_path_to_rc "${HOME}/.zshrc" "$bin_dir" && \
        printf "        ${FG_OK}+ updated ~/.zshrc${RST}\n" || \
        printf "        ${FG_MUTED}= ~/.zshrc already configured${RST}\n"

    printf "\n  ${FG_OK}${BOLD}Installation complete!${RST}\n"
    printf "  ${FG_MUTED}Open a new terminal or run 'source ~/.bashrc'.${RST}\n\n"

    notify_gui_done "Roca v0.2.2 installation complete!\nDirectory: ${INSTALL_DIR}"
}

main
