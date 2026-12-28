#!/usr/bin/env bash
set -euo pipefail

# Reproducible dependency bootstrap & upgrade tool for Zoom65 V2 Wireless RGB QMK/Vial firmware.
# Usage:
#   ./tools/setup_deps.sh setup     # Clone/checkout exact pinned vial-qmk commit & submodules + Python .venv
#   ./tools/setup_deps.sh upgrade   # Pull latest upstream vial-qmk, update versions.lock, ready for `make all`
#   ./tools/setup_deps.sh status    # Show current vs locked vial-qmk / submodule / toolchain versions

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LOCK_FILE="$ROOT_DIR/versions.lock"
VIAL_DIR="$ROOT_DIR/vial-qmk"
VENV_DIR="$ROOT_DIR/.venv"

# shellcheck disable=SC1090
source "$LOCK_FILE"

ensure_venv() {
    if [[ ! -x "$VENV_DIR/bin/qmk" ]]; then
        echo "==> Creating Python virtualenv and installing qmk==$QMK_CLI_VERSION..."
        python3 -m venv "$VENV_DIR"
        "$VENV_DIR/bin/pip" install --upgrade pip >/dev/null
        "$VENV_DIR/bin/pip" install "qmk==$QMK_CLI_VERSION"
    else
        echo "==> Python .venv already has qmk: $("$VENV_DIR/bin/qmk" --version)"
    fi
}

sync_submodules() {
    echo "==> Syncing required submodules: $VIAL_QMK_SUBMODULES"
    # shellcheck disable=SC2086
    git -C "$VIAL_DIR" submodule update --init --depth 1 $VIAL_QMK_SUBMODULES
}

check_arm_toolchain() {
    if [[ -x "$ROOT_DIR/.toolchain/bin/arm-none-eabi-gcc" ]]; then
        echo "==> Local Arm GCC: $("$ROOT_DIR/.toolchain/bin/arm-none-eabi-gcc" --version | head -n 1)"
    elif command -v arm-none-eabi-gcc >/dev/null 2>&1; then
        echo "==> System Arm GCC: $(arm-none-eabi-gcc --version | head -n 1)"
    else
        echo "WARNING: arm-none-eabi-gcc not found in .toolchain/bin or PATH." >&2
        echo "  macOS: brew install --cask gcc-arm-embedded  (or extract into .toolchain/)" >&2
        echo "  Linux: sudo apt-get install -y gcc-arm-none-eabi libnewlib-arm-none-eabi" >&2
    fi
}

cmd="${1:-status}"
case "$cmd" in
    setup)
        if [[ ! -d "$VIAL_DIR/.git" ]]; then
            echo "==> Cloning vial-qmk ($VIAL_QMK_BRANCH @ $VIAL_QMK_COMMIT)..."
            mkdir -p "$VIAL_DIR"
            git -C "$VIAL_DIR" init
            git -C "$VIAL_DIR" remote add origin "$VIAL_QMK_REPO"
            git -C "$VIAL_DIR" fetch --depth 1 origin "$VIAL_QMK_COMMIT"
            git -C "$VIAL_DIR" checkout --detach FETCH_HEAD
        else
            cur="$(git -C "$VIAL_DIR" rev-parse HEAD)"
            if [[ "$cur" != "$VIAL_QMK_COMMIT" ]]; then
                echo "==> Checking out locked vial-qmk commit $VIAL_QMK_COMMIT (was $cur)..."
                git -C "$VIAL_DIR" fetch --depth 1 origin "$VIAL_QMK_COMMIT"
                git -C "$VIAL_DIR" checkout --detach FETCH_HEAD
            else
                echo "==> vial-qmk already at locked commit $VIAL_QMK_COMMIT"
            fi
        fi
        sync_submodules
        ensure_venv
        check_arm_toolchain
        echo "==> Setup complete! Run 'make all' to test, build, and verify firmware."
        ;;
    upgrade)
        if [[ ! -d "$VIAL_DIR/.git" ]]; then
            echo "ERROR: vial-qmk not initialized. Run './tools/setup_deps.sh setup' first." >&2
            exit 1
        fi
        echo "==> Fetching latest upstream $VIAL_QMK_REPO ($VIAL_QMK_BRANCH)..."
        git -C "$VIAL_DIR" fetch --depth 1 origin "$VIAL_QMK_BRANCH"
        new_commit="$(git -C "$VIAL_DIR" rev-parse FETCH_HEAD)"
        if [[ "$new_commit" == "$VIAL_QMK_COMMIT" ]]; then
            echo "==> Already on latest upstream vial-qmk commit ($new_commit)."
            exit 0
        fi
        echo "==> Upgrading vial-qmk: $VIAL_QMK_COMMIT -> $new_commit"
        git -C "$VIAL_DIR" checkout --detach "$new_commit"
        sync_submodules

        chibios_sha="$(git -C "$VIAL_DIR/lib/chibios" rev-parse HEAD)"
        contrib_sha="$(git -C "$VIAL_DIR/lib/chibios-contrib" rev-parse HEAD)"
        lufa_sha="$(git -C "$VIAL_DIR/lib/lufa" rev-parse HEAD)"
        printf_sha="$(git -C "$VIAL_DIR/lib/printf" rev-parse HEAD)"

        cat > "$LOCK_FILE" <<EOF
# Pinned upstream dependencies for reproducible builds (managed by tools/setup_deps.sh)
VIAL_QMK_REPO="$VIAL_QMK_REPO"
VIAL_QMK_BRANCH="$VIAL_QMK_BRANCH"
VIAL_QMK_COMMIT="$new_commit"

# Required submodules (auto-checked out at the exact gitlinks referenced by VIAL_QMK_COMMIT)
VIAL_QMK_SUBMODULES="$VIAL_QMK_SUBMODULES"

# Recorded submodule commits for VIAL_QMK_COMMIT (informational lock record)
SUBMODULE_CHIBIOS_COMMIT="$chibios_sha"
SUBMODULE_CHIBIOS_CONTRIB_COMMIT="$contrib_sha"
SUBMODULE_LUFA_COMMIT="$lufa_sha"
SUBMODULE_PRINTF_COMMIT="$printf_sha"

# QMK CLI version for .venv
QMK_CLI_VERSION="$QMK_CLI_VERSION"
EOF
        echo "==> Updated $LOCK_FILE to $new_commit."
        echo "==> Next: run 'make all' to verify compatibility, then commit versions.lock."
        ;;
    status)
        echo "Locked vial-qmk: $VIAL_QMK_COMMIT ($VIAL_QMK_BRANCH)"
        if [[ -d "$VIAL_DIR/.git" ]]; then
            echo "Local  vial-qmk: $(git -C "$VIAL_DIR" rev-parse HEAD) ($(git -C "$VIAL_DIR" log -1 --format='%ci %s'))"
            for sub in $VIAL_QMK_SUBMODULES; do
                if [[ -d "$VIAL_DIR/$sub/.git" || -f "$VIAL_DIR/$sub/.git" ]]; then
                    echo "  $sub: $(git -C "$VIAL_DIR/$sub" rev-parse --short HEAD)"
                else
                    echo "  $sub: NOT INITIALIZED"
                fi
            done
        else
            echo "Local  vial-qmk: NOT CLONED (run 'make setup')"
        fi
        check_arm_toolchain
        ;;
    *)
        echo "Usage: $0 <setup|upgrade|status>" >&2
        exit 1
        ;;
esac
