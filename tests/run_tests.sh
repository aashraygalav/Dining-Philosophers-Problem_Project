#!/usr/bin/env bash
set -euo pipefail

echo "[1/3] Compiling C engine with strict warnings..."
make clean && make

echo "[2/3] Running C engine sweeps & interactive control tests..."
if [ -x ".venv/bin/python" ]; then
  PY=".venv/bin/python"
else
  PY="python3"
fi

"$PY" tests/verify_engine.py

echo "[3/3] Running Flask API + integration tests..."
"$PY" tests/test_api_and_e2e.py

echo "All test suites completed successfully."
