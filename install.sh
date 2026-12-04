#!/bin/sh
set -eu
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
install_prefix=${IIPROJECTMANAGER_INSTALL_PREFIX:-"$HOME/.local/SDK/iiProjectManager"}
cmake -S "$project_dir" -B "$project_dir/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$install_prefix" -DIIPROJECTMANAGER_WITH_SQLITE=ON
cmake --build "$project_dir/build" --parallel "${BUILD_JOBS:-4}"
ctest --test-dir "$project_dir/build" --output-on-failure
cmake --install "$project_dir/build"
