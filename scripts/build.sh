#!/usr/bin/env bash
# Build the Melis SDK for the selected board.
#   ./scripts/build.sh [-j N] [extra make args]
set -eo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MELIS_DIR="${MELIS_DIR:-${ROOT_DIR}/sdk/d1s-melis}"
BOARD="${AIRDROP_BOARD:-d1s-wireless-disk}"

[ -f "${MELIS_DIR}/melis-env.sh" ] || { echo "SDK missing: run ./scripts/fetch-sdk.sh" >&2; exit 2; }

cd "${MELIS_DIR}"
# melis-env.sh / build tools reference optional CONFIG_* vars; nounset must stay off.
# shellcheck disable=SC1091
source melis-env.sh >/dev/null 2>&1 || true
lunch "${BOARD}" >/dev/null 2>&1 || true
echo ">>> Building board=${BOARD} sdk=${MELIS_DIR}"
make "$@"
