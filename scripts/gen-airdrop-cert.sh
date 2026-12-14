#!/usr/bin/env bash
# Generate a self-signed receiver/sender identity for AirDrop TLS.
# Outputs to out/airdrop_identity/ (ignored by git).
# Copy the two PEM files to the SD card /mnt/airdrop/ for the device to use.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/out/airdrop_identity"
mkdir -p "$OUT"
NAME="${1:-airdrop.local}"
openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
    -subj "/CN=${NAME}" \
    -addext "subjectAltName=DNS:${NAME}" \
    -keyout "$OUT/airdrop_key.pem" -out "$OUT/airdrop_cert.pem" >/dev/null 2>&1
chmod 600 "$OUT/airdrop_key.pem"
echo "ok: $OUT/airdrop_cert.pem"
echo "    $OUT/airdrop_key.pem"
echo "copy both to /mnt/airdrop/ on the SD card"
