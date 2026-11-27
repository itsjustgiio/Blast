#!/bin/sh
# Owners: Gio and Wendy

set -eu
cd "$(dirname "$0")"
make all test
exec python3 tests/sweep.py "$@"
