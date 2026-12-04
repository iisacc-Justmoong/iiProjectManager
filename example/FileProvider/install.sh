#!/bin/sh
set -eu
project_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sdk_dir=$(CDPATH= cd -- "$project_dir/../.." && pwd)
install_prefix=${IIPROJECTMANAGER_PROVIDER_INSTALL_PREFIX:-"$HOME/.local/SDK/iiProjectManagerFileProvider"}
cmake -S "$project_dir" -B "$sdk_dir/build/fileprovider" \
  -DCMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH:-$HOME/.local/SDK/iiProjectManager;$HOME/.local/SDK/iiFileProvider;$HOME/.local/SDK/iiJson;$HOME/.local/SDK/iiSDKCore}" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DCMAKE_INSTALL_PREFIX="$install_prefix"
cmake --build "$sdk_dir/build/fileprovider" --parallel
ctest --test-dir "$sdk_dir/build/fileprovider" --output-on-failure
cmake --install "$sdk_dir/build/fileprovider"
