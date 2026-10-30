#!/usr/bin/env bash
# Запуск двойным щелчком: переходим в проект и вызываем run.sh.
set -euo pipefail
project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$project_dir"
exec "$project_dir/scripts/run.sh" "$@"
