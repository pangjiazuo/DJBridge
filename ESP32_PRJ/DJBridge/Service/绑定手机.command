#!/bin/bash
cd "$(dirname "$0")" || exit 1
PY="$HOME/.espressif/tools/python/v6.1.1/venv/bin/python"
if [ ! -x "$PY" ]; then PY=python3; fi
"$PY" -B pair.py "$@"
read -r -p '按回车键退出。'
