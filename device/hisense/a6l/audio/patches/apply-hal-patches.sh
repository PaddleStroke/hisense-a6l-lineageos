#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# audio-20261010 ROM integration (11 Oct 2026): apply the AIDL audio HAL series audio/patches/0001..NNNN to
# hardware/interfaces, idempotent for the WHOLE series.
#   usage: apply-hal-patches.sh [TREE] [--check] [--project=PATH] [--patch-dir=DIR]...
#          (TREE default /home/a6l/android/a6l-lineage24; project default hardware/interfaces; patch dir default
#          this directory; several --patch-dir form ONE series, in the order given, each directory sorted by name)
# 8 Dec 2026: used by tools/rom-v2-pipeline.sh for every patched project (the per-patch loop there stopped on
# stacked patches); a patch may create files (no HEAD version; absent on both sides counts as equal).
# Why not one reverse-check per patch (tools/rom-v2-pipeline.sh, eink apply-patches.sh): 0006 rewrites lines added by
# 0002 and 0007 lines of 0004/0005, so once 0006/0007 are in, "git apply --reverse --check 0002" fails although 0002 is
# applied, and the per-patch loop stops with "audio patch 0002". This script finds which prefix of the series the
# working files hold (HEAD + 0001..n, rebuilt in a scratch dir and compared byte for byte), then applies n+1..last.
# Any other state (foreign edits in these files) is refused, nothing is written then. --check: report only.
set -euo pipefail
T=/home/a6l/android/a6l-lineage24; CHECK=0; PROJECT=hardware/interfaces
D=$(cd "$(dirname "$0")" && pwd); DIRS=()
for a in "$@"; do
  case "$a" in
    --check) CHECK=1 ;;
    --project=*) PROJECT=${a#*=} ;;
    --patch-dir=*) DIRS+=("${a#*=}") ;;
    *) T=$a ;;
  esac
done
HI=$T/$PROJECT; G="git -c safe.directory=*"
[ -d "$HI/.git" ] || [ -f "$HI/.git" ] || { echo "A6L_HAL_PATCHES_FAIL not a git checkout: $HI"; exit 1; }
S=$(mktemp -d); trap 'rm -rf "$S"' EXIT
[ ${#DIRS[@]} -gt 0 ] || DIRS=("$D")
PATCHES=(); for d in "${DIRS[@]}"; do for x in "$d"/0*.patch; do [ -f "$x" ] && PATCHES+=("$x"); done; done; N=${#PATCHES[@]}
[ "$N" -gt 0 ] || { echo "A6L_HAL_PATCHES_FAIL no patches in: ${DIRS[*]}"; exit 1; }
for i in "${!PATCHES[@]}"; do tr -d '\r' < "${PATCHES[$i]}" > "$S/$i.patch"; done
FILES=$(sed -n 's#^+++ b/\([^[:space:]]*\).*#\1#p' "$S"/*.patch | sort -u)
# Walk HEAD + patches 1..k once. Compare the resulting files at each prefix.
mkdir "$S/st"
for f in $FILES; do
  if $G -C "$HI" cat-file -e "HEAD:$f" 2>/dev/null; then mkdir -p "$S/st/$(dirname "$f")"; $G -C "$HI" show "HEAD:$f" > "$S/st/$f"; fi
done
same_as_tree() { for f in $FILES; do
  if [ -e "$S/st/$f" ] || [ -e "$HI/$f" ]; then cmp -s "$S/st/$f" "$HI/$f" || return 1; fi; done; }
have=-1
if same_as_tree; then have=0; fi
for ((k = 0; k < N; k++)); do
  (cd "$S/st" && $G apply "$S/$k.patch") ||
    { echo "A6L_HAL_PATCHES_FAIL the series does not apply on HEAD at ${PATCHES[$k]##*/}"; exit 1; }
  if same_as_tree; then have=$((k+1)); fi
done
if [ $have -lt 0 ]; then
  echo "A6L_HAL_PATCHES_FAIL $HI holds neither HEAD nor HEAD + a prefix of the series in:"; echo "$FILES" | sed 's/^/  /'
  exit 1
fi
echo "$PROJECT = HEAD + ${have}/${N} patches of the series"
for ((j = 0; j < N; j++)); do
  [ $j -lt $have ] && echo "already applied: ${PATCHES[$j]##*/}" || echo "to apply:        ${PATCHES[$j]##*/}"
done
if [ $have -lt $N ] && [ $CHECK = 0 ]; then
  for ((j = have; j < N; j++)); do
    (cd "$HI" && $G apply --check "$S/$j.patch" && $G apply "$S/$j.patch") || { echo "A6L_HAL_PATCHES_FAIL ${PATCHES[$j]##*/}"; exit 1; }
    echo "applied: ${PATCHES[$j]##*/}"
  done
  same_as_tree || { echo "A6L_HAL_PATCHES_FAIL result differs from HEAD + the whole series"; exit 1; }
fi
[ $CHECK = 1 ] && [ $have -lt $N ] && { echo "A6L_HAL_PATCHES_PENDING $((N - have))"; exit 0; }
if [ "$PROJECT" = hardware/interfaces ]; then
  (cd "$HI" && sha256sum audio/aidl/default/primary/StreamPrimary.cpp audio/aidl/default/include/core-impl/StreamPrimary.h \
    audio/aidl/default/ModulePrimary.cpp)
fi
echo A6L_HAL_PATCHES_OK
