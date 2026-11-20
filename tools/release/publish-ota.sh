#!/usr/bin/env bash
# Publish a signed A6L OTA so the phone's Settings > System > Updates can install it over Wi-Fi (20 Nov 2026).
#
# usage (WSL, in the repository clone that has `gh` logged in):
#   bash tools/release/publish-ota.sh <sign-out-dir> <release-tag> [--check|--push]
#     <sign-out-dir> : the <out-dir> of tools/release/make-ota-from-signed.sh (lineage-*-signed.zip + .sha256sum), i.e.
#                      /home/a6l/release-build/<tag>/ota after `build-release.sh ota` (sign-a6l-release.sh is superseded)
#     <release-tag>  : GitHub release tag to create or add to, e.g. v0.2-user-20261125
#     --check        : only run the offline package and feed checks (step 1); nothing is uploaded or committed.
#     --push         : also push updater/a6l.json to origin/main. Without it the feed change stays a local commit
#                      and NO phone is offered the update yet.
#
# What it does, in this order:
#   1. checks the package (name, size under GitHub's 2 GiB asset limit, sha256 file, OTA metadata for device a6l);
#   2. creates the GitHub release as a pre-release if it does not exist and uploads the zip + its sha256;
#   3. checks that the public download URL really serves a file of that size;
#   4. adds the build to updater/a6l.json (newest first) and commits it;
#   5. with --push, pushes that commit. The Updater reads
#      https://raw.githubusercontent.com/<repo>/main/updater/a6l.json, so the update is live only after the push.
# Step 5 is last on purpose: the feed must never point at an asset that is not downloadable.
#
# Only builds signed with the same release keys as the installed ROM can be installed; the recovery checks the
# signature. A phone only sees the feed if its ROM was built with A6L_RELEASE=1 (rom/release/release.mk).
set -euo pipefail
OUTD=${1:?sign-out-dir}; TAG=${2:?release tag}; PUSH=${3:-}
[ -z "$PUSH" ] || [ "$PUSH" = --push ] || [ "$PUSH" = --check ] || { echo "unknown argument: $PUSH" >&2; exit 2; }
[[ "$TAG" =~ ^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$ ]] || { echo "invalid release tag" >&2; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd); REPO_DIR=$(cd "$HERE/../.." && pwd)
SLUG=${A6L_GH_REPO:-PaddleStroke/hisense-a6l-lineageos}
FEED=$REPO_DIR/updater/a6l.json
fail() { echo "PUBLISH_OTA_FAIL: $*" >&2; exit 1; }
for t in python3 sha256sum; do command -v "$t" > /dev/null || fail "missing tool: $t"; done
# In WSL the logged-in GitHub CLI and the git credential helper are usually the Windows ones: use gh.exe / git.exe through
# interop when there is no Linux gh, or when the clone lives on a Windows drive. Paths handed to them are converted.
GH=gh; GH_WIN=0
if ! command -v gh > /dev/null && command -v gh.exe > /dev/null; then GH=gh.exe; GH_WIN=1; fi
GIT=git; GIT_DIR_ARG=$REPO_DIR
if [[ "$REPO_DIR" == /mnt/* ]] && command -v git.exe > /dev/null; then GIT=git.exe; GIT_DIR_ARG=$(wslpath -w "$REPO_DIR"); fi
ghpath() { if [ "$GH_WIN" = 1 ]; then wslpath -w "$1"; else printf '%s\n' "$1"; fi; }
repo_git() { "$GIT" -C "$GIT_DIR_ARG" "$@"; }

# ---- 1. the package ----
mapfile -t zips < <(find "$OUTD" -maxdepth 1 -name 'lineage-*-signed.zip' | sort)
[ "${#zips[@]}" = 1 ] || fail "expected exactly one lineage-*-signed.zip in $OUTD, found ${#zips[@]}"
OTA=${zips[0]}; NAME=$(basename "$OTA")
[[ "$NAME" =~ ^lineage-[0-9]+\.[0-9]+-[0-9]{8}-[A-Za-z]+-(gsi_)?a6l-signed\.zip$ ]] || fail "unexpected package name: $NAME"
[ -f "$OTA.sha256sum" ] || fail "missing $NAME.sha256sum"
( cd "$OUTD" && sha256sum -c --quiet "$NAME.sha256sum" ) || fail "sha256 of $NAME differs from its .sha256sum"
SIZE=$(stat -c %s "$OTA")
[ "$SIZE" -lt 2147483648 ] || fail "$NAME is $SIZE bytes: over GitHub's 2 GiB release-asset limit"
URL=https://github.com/$SLUG/releases/download/$TAG/$NAME
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
[ -f "$FEED" ] || fail "missing $FEED (it must exist on main, [] when no build is published)"
python3 "$HERE/make-updater-json.py" "$OTA" --url "$URL" --merge "$FEED" > "$W/a6l.json" || fail "updater entry"
python3 - "$W/a6l.json" "$NAME" "$SIZE" <<'PY' || fail "generated feed is not valid"
import json, sys
feed = json.load(open(sys.argv[1])); name, size = sys.argv[2], int(sys.argv[3])
assert isinstance(feed, list) and feed, 'empty feed'
stamps = [b['datetime'] for b in feed]
assert stamps == sorted(stamps, reverse=True), 'feed not newest-first'
mine = [f for b in feed for f in b['files'] if f['filename'] == name]
assert len(mine) == 1 and mine[0]['size'] == size and mine[0]['os_sdk_level'] > 0, mine
assert all(f['url'].startswith('https://') for b in feed for f in b['files'])
PY
[ "$PUSH" != --check ] || { echo "PUBLISH_OTA_CHECK_OK $NAME $SIZE bytes -> $URL"; exit 0; }

# ---- 2. the GitHub release ----
for t in "$GH" "$GIT" curl; do command -v "$t" > /dev/null || fail "missing tool: $t"; done
"$GH" auth status > /dev/null 2>&1 || fail "$GH is not logged in"
if ! "$GH" release view "$TAG" -R "$SLUG" > /dev/null 2>&1; then
  "$GH" release create "$TAG" -R "$SLUG" --prerelease --title "Hisense A6L LineageOS 24 $TAG" \
    --notes "OTA package for phones already running a release-keys A6L build. Install it from Settings > System > Updates. First installs use the images of a full release, not this file." ||
    fail "create release $TAG"
fi
if "$GH" release view "$TAG" -R "$SLUG" --json assets -q '.assets[].name' | tr -d '\r' | grep -qx "$NAME"; then
  echo "asset already uploaded: $NAME"
else
  "$GH" release upload "$TAG" -R "$SLUG" "$(ghpath "$OTA")" "$(ghpath "$OTA.sha256sum")" || fail "upload $NAME"
fi

# ---- 3. the public URL must serve exactly this file size ----
GOT=$(curl -sIL --retry 3 "$URL" | tr -d '\r' | awk 'tolower($1) == "content-length:" { n = $2 } END { print n }')
[ "$GOT" = "$SIZE" ] || fail "$URL reports ${GOT:-no} bytes, expected $SIZE (is the release still a draft?)"

# ---- 4. the feed ----
[ -z "$(repo_git status --porcelain -- updater)" ] || fail "updater/ has uncommitted changes"
cp "$W/a6l.json" "$FEED"
repo_git add updater/a6l.json
repo_git commit -q -m "release(a6l): offer $NAME to the Updater" -- updater/a6l.json
echo "feed updated: $(repo_git log -1 --format=%h) (updater/a6l.json)"

# ---- 5. go live ----
if [ "$PUSH" = --push ]; then
  [ "$(repo_git rev-parse --abbrev-ref HEAD | tr -d '\r')" = main ] || fail "--push only from main (the Updater reads main)"
  repo_git push origin main || fail "push"
  echo "PUBLISH_OTA_LIVE $URL"
else
  echo "PUBLISH_OTA_STAGED $URL (feed committed locally; push main to offer it to phones)"
fi
