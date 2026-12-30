#!/usr/bin/env bash
# Magic Lantern's source, exactly the commit that rawlab.mo was built against.
set -euo pipefail
cd "$(dirname "$0")/.."
commit=142472e95054d73640f50789ac0fd66325499d82
dest=upstream/magiclantern_simplified
[ -d "$dest/.git" ] || git init -q "$dest"
git -C "$dest" fetch --depth 1 https://github.com/reticulatedpines/magiclantern_simplified.git "$commit"
git -C "$dest" checkout -q "$commit"
echo "Magic Lantern $commit is in $dest"
