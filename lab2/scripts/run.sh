#!/usr/bin/env bash
# Запускаем приложение; если сборки нет, сначала создаём её.
set -euo pipefail
project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ ! -x "$project_dir/build/cg_lab2" ]]; then
  "$project_dir/scripts/build.sh"
fi
cd "$project_dir"
# Запускаем готовый исполняемый файл вместо процесса скрипта.
exec "$project_dir/build/cg_lab2" "$@"
