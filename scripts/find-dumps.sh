#!/usr/bin/env bash
set -euo pipefail

PREFIX="${WINEPREFIX:-$HOME/.wine}"
find "$PREFIX/drive_c/users" -type f \
  \( -iname '*.dmp' -o -iname '*.meta' \) \
  -path '*CEFRendererStress*' \
  -printf '%TY-%Tm-%Td %TH:%TM:%TS %s %p\n' 2>/dev/null | sort
