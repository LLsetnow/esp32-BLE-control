#!/bin/sh
# Portable checks without an ESP-IDF installation, board or network connection.
set -eu
cd "$(dirname "$0")/.."
tests/run_host.sh
python3 -m unittest discover -s tests
python3 -m unittest discover -s web/server
node --check web/app.js
npm --prefix web test
