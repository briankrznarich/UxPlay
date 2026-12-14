#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source "$project_dir/scripts/setup-common.sh"
setup_main ubuntu "$@"
