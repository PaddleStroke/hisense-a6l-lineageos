#!/usr/bin/env bash
# Offline test of tools/release/publish-ota.sh --check and of the committed Updater feed (20 Nov 2026).
# Synthetic packages only: no network, nothing uploaded, nothing committed. usage: bash tools/tests/test-publish-ota.sh
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0
mk() { # <dir> <zip name> <device> [corrupt]
  mkdir -p "$T/$1/z/META-INF/com/android"
  printf 'ota-type=BLOCK\npost-timestamp=1795000000\npost-sdk-level=37\npost-security-patch-level=2026-11-01\npre-device=%s\n' "$3" \
    > "$T/$1/z/META-INF/com/android/metadata"
  ( cd "$T/$1/z" && python3 -c "import zipfile,sys; zipfile.ZipFile(sys.argv[1],'w').write('META-INF/com/android/metadata')" "../$2" )
  ( cd "$T/$1" && sha256sum "$2" > "$2.sha256sum" && rm -rf z )
  [ "${4:-}" != corrupt ] || echo x >> "$T/$1/$2"
}
expect() { # <label> <expected rc> <expected text> <args...>
  local label=$1 want=$2 text=$3; shift 3
  local out rc; out=$(bash "$R/tools/release/publish-ota.sh" "$@" 2>&1); rc=$?
  if [ "$rc" = "$want" ] && grep -q -- "$text" <<< "$out"; then echo "PASS $label"
  else echo "FAIL $label (rc=$rc): $out"; fails=$((fails + 1)); fi
}
GOOD=lineage-24.0-20261120-UNOFFICIAL-a6l-signed.zip
mk good "$GOOD" a6l
mk dev "$GOOD" other
mk name lineage-24.0-20261120-UNOFFICIAL-other-signed.zip a6l
mk sum "$GOOD" a6l corrupt
mk two "$GOOD" a6l; mk two lineage-24.0-20261121-UNOFFICIAL-a6l-signed.zip a6l
expect "valid package accepted"        0 "PUBLISH_OTA_CHECK_OK $GOOD" "$T/good" v0.2-test --check
expect "release tag validated"         2 "invalid release tag"        "$T/good" "bad tag" --check
expect "unknown option refused"        2 "unknown argument"           "$T/good" v0.2-test --force
expect "other device refused"          1 "updater entry"              "$T/dev" v0.2-test --check
expect "unexpected file name refused"  1 "unexpected package name"    "$T/name" v0.2-test --check
expect "sha256 mismatch refused"       1 "differs from its .sha256sum" "$T/sum" v0.2-test --check
expect "ambiguous directory refused"   1 "expected exactly one"       "$T/two" v0.2-test --check
# the committed feed: a JSON list, newest first, https only, every file with the fields the Updater needs
if python3 - "$R/updater/a6l.json" <<'PY'
import json, sys
feed = json.load(open(sys.argv[1]))
assert isinstance(feed, list)
stamps = [b['datetime'] for b in feed]
assert stamps == sorted(stamps, reverse=True)
for b in feed:
    assert b['type'] and b['version'] and b['files']
    for f in b['files']:
        assert f['url'].startswith('https://') and len(f['sha256']) == 64 and f['size'] > 0 and f['os_sdk_level'] > 0
PY
then echo "PASS committed updater feed is valid"; else echo "FAIL committed updater feed"; fails=$((fails + 1)); fi
[ -z "$(git -C "$R" status --porcelain -- updater 2>/dev/null | grep -v '^??')" ] || { echo "FAIL the test changed updater/"; fails=$((fails + 1)); }
[ "$fails" = 0 ] && echo "PUBLISH_OTA_TESTS PASS" || { echo "PUBLISH_OTA_TESTS FAIL ($fails)"; exit 1; }
