#!/usr/bin/env bash
# Derive the Steam client and portable update sources without altering the upstream checkout.
set -euo pipefail
[[ $# == 2 ]] || { echo "Usage: $0 PLAYDEN_REPOSITORY NEW_DIRECTORY" >&2; exit 2; }
repo=$(realpath "$1")
dest=$(realpath -m "$2")
recipe=$(cd "$(dirname "$0")/../runtime-patches/playden-0.13" && pwd)
revision=7be4f0725155d6601e41ff060b9d15b289bd1ac1
[[ $(git -C "$repo" rev-parse 'v0.13.0^{commit}') == "$revision" ]] || {
  echo 'Playden v0.13.0 does not match the reviewed commit' >&2
  exit 1
}
mkdir "$dest"
git -C "$repo" archive "$revision" src tests fixtures/steam third_party/{miniz,qrcodegen,utf8proc,stb,zstd,lzma-sdk} \
    dependencies.lock.json scripts/with-env.sh scripts/network-deps/{prepare-host-deps.sh,prepare-ps5-deps.sh,patches} |
    tar -x -C "$dest"
for patch in portable-update.patch host-compat.patch vapor-library.patch; do
  patch --quiet --batch --fuzz=0 -d "$dest" -p1 < "$recipe/$patch"
done
printf '#pragma once\n#define PLAYDEN_BUILD_COMMIT "%s"\n#define PLAYDEN_BUILD_LOCAL_CHANGES 1\n' "${revision:0:10}" > "$dest/src/playden_build_commit.h"
printf '#pragma once\n#define WW_PLAYDEN_BACKEND_VERSION "0.13.0"\n' > "$dest/src/vapor_backend_version.h"
