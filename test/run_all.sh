#!/usr/bin/env bash
# Run the full reusable Deltagram test suite (Core RPC + Headless Weston GUI).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

echo "=== 1. Core RPC Messaging Tests (P2P, Group, Channel, WebXDC) ==="
./nix/enter.sh python3 -u test/test_core_messaging.py

echo ""
echo "=== 2. Headless Weston End-to-End GUI Tests (Boot, Chat, Group, Channel, WebXDC) ==="
python3 -u test/test_gui_weston.py

if [[ -x dist/deltagram ]]; then
  echo ""
  echo "=== 3. Packaged Single-Binary Chat & Send Regression Tests (dist/deltagram) ==="
  python3 -u test/test_bundle_chat_flows.py
fi
