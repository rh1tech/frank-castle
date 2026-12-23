#!/bin/bash
#
# frank-castle — Castlevania: Symphony of the Night port for RP2350
#
# Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
# https://github.com/rh1tech/frank-castle
#
# Licensed under the GNU Affero General Public License v3.0 or later.
# See LICENSE for the full license text.
#
# The release images, one a board.
#
# Usage: ./release.sh [A.BB]   (asks when the version is not given)
# Output: release/<board>_frank-castle_A_BB.uf2
# No game data is included: the player copies the disc image to the card.

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
CYAN='\033[0;36m'
NC='\033[0m' # No Color

# Version file
VERSION_FILE="version.txt"

# Read last version or initialize
if [[ -f "$VERSION_FILE" ]]; then
    read -r LAST_MAJOR LAST_MINOR < "$VERSION_FILE"
else
    LAST_MAJOR=1
    LAST_MINOR=0
fi

# Calculate next version (for default suggestion)
NEXT_MINOR=$((LAST_MINOR + 1))
NEXT_MAJOR=$LAST_MAJOR
if [[ $NEXT_MINOR -ge 100 ]]; then
    NEXT_MAJOR=$((NEXT_MAJOR + 1))
    NEXT_MINOR=0
fi

# Version input: from command line arg or interactive prompt
echo ""
echo -e "${CYAN}┌─────────────────────────────────────────────────────────────────┐${NC}"
echo -e "${CYAN}│                    frank-castle Release Builder                   │${NC}"
echo -e "${CYAN}└─────────────────────────────────────────────────────────────────┘${NC}"
echo ""
echo -e "Last version: ${YELLOW}${LAST_MAJOR}.$(printf '%02d' $LAST_MINOR)${NC}"
echo ""

DEFAULT_VERSION="${NEXT_MAJOR}.$(printf '%02d' $NEXT_MINOR)"
if [[ -n "$1" ]]; then
    INPUT_VERSION="$1"
    echo -e "Version from command line: ${GREEN}${INPUT_VERSION}${NC}"
else
    read -p "Enter version [default: $DEFAULT_VERSION]: " INPUT_VERSION
    INPUT_VERSION=${INPUT_VERSION:-$DEFAULT_VERSION}
fi

# Parse version (handle both "1.00" and "1 00" formats)
if [[ "$INPUT_VERSION" == *"."* ]]; then
    MAJOR="${INPUT_VERSION%%.*}"
    MINOR="${INPUT_VERSION##*.}"
else
    read -r MAJOR MINOR <<< "$INPUT_VERSION"
fi

# Remove leading zeros for arithmetic, then re-pad
MINOR=$((10#$MINOR))
MAJOR=$((10#$MAJOR))

# Validate
if [[ $MAJOR -lt 1 ]]; then
    echo -e "${RED}Error: Major version must be >= 1${NC}"
    exit 1
fi
if [[ $MINOR -lt 0 || $MINOR -ge 100 ]]; then
    echo -e "${RED}Error: Minor version must be 0-99${NC}"
    exit 1
fi

# Format version string
VERSION="${MAJOR}_$(printf '%02d' $MINOR)"
echo ""
echo -e "${GREEN}Building release version: ${MAJOR}.$(printf '%02d' $MINOR)${NC}"

# Save new version
echo "$MAJOR $MINOR" > "$VERSION_FILE"

# Create release directory
RELEASE_DIR="$SCRIPT_DIR/release"
mkdir -p "$RELEASE_DIR"

# One image a board: it starts at the safe clocks and runs at 504 MHz with the
# board's own memory speeds. HDMI on the HSTX only (M1 and Z0 have it on the
# PIO); no DVI images: the HDMI image is DVI while the sound is not on HDMI.
# The UKTailwind (TW) is left out: frank-sdk marks it unstable.
CONFIGS=()
for b in M2 NA NB FZ FN OP AF OL PB C2; do CONFIGS+=("$b hdmi"); done

BUILD=build-fw/release
BUILD_COUNT=0
FAILED=0
TOTAL_BUILDS=${#CONFIGS[@]}

echo ""
echo -e "${YELLOW}Building $TOTAL_BUILDS firmware variants...${NC}"
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"

for config in "${CONFIGS[@]}"; do
    read -r BOARD OUT BACKEND <<< "$config"
    BUILD_COUNT=$((BUILD_COUNT + 1))
    EXTRA=()
    [[ -n "$BACKEND" ]] && EXTRA=(-DFRANK_VGA_BACKEND="$BACKEND")

    echo ""
    echo -e "${CYAN}[$BUILD_COUNT/$TOTAL_BUILDS] $BOARD $OUT $BACKEND${NC}"

    rm -rf "$BUILD"
    if cmake -S . -B "$BUILD" -G Ninja -DFRANK_BOARD="$BOARD" -DFRANK_VIDEO_OUT="$OUT" \
            "${EXTRA[@]}" -DCMAKE_BUILD_TYPE=Release > /dev/null 2>&1 && cmake --build "$BUILD" -j8 > /dev/null 2>&1; then
        for UF2 in "$BUILD"/*_frank-castle_hdmi.uf2; do
            NAME=$(basename "$UF2" .uf2)
            OUTPUT_NAME="${NAME%_hdmi}_${VERSION}.uf2"
            cp "$UF2" "$RELEASE_DIR/$OUTPUT_NAME"
            echo -e "  ${GREEN}✓ Success${NC} → release/$OUTPUT_NAME"
        done
    else
        echo -e "  ${RED}✗ Build failed${NC}"
        FAILED=$((FAILED + 1))
    fi
done

# Clean up
rm -rf "$BUILD"

echo ""
echo "━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━"
if [[ $FAILED -gt 0 ]]; then echo -e "${RED}$FAILED variant(s) failed${NC}"; exit 1; fi
echo -e "${GREEN}Release build complete!${NC}"
echo ""
echo "Release files in: $RELEASE_DIR/"
echo ""
ls -la "$RELEASE_DIR"/*_frank-castle*_${VERSION}.uf2 2>/dev/null | awk '{print "  " $9 " (" $5 " bytes)"}'
echo ""
echo -e "Version: ${CYAN}${MAJOR}.$(printf '%02d' $MINOR)${NC}"
