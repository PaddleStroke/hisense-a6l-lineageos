#!/bin/bash
# Host tests of the second picture-quality round (kernel patch 0009, libcamera patches 0126 and 0127). Called by
# run-tests.sh:  run-round2.sh <libcamera source tree with the patches applied> <scratch folder>
# A6L_IPA_TREE may name the source tree of the IPA module (patches up to 0127): the copies of its headers under
# hwisp/src, which these tests compile, and the two structures it shares with the core are then compared with it.
# Every new test is also built against a weakened copy of the code it tests and must then fail on the named line.
set -eu
H=$(cd "$(dirname "$0")" && pwd)
T=${1:?libcamera source tree}
B=${2:?scratch folder}
S=$H/../src
K=$H/../../../../kernel/camera/hwisp
CXX="g++ -std=c++20 -Wall -Wextra"

# the tree's sources are the ones in hwisp/src
for f in a6l_look.h a6l_lut_session.h a6l_preview_sharp.h a6l_tone_follow.h; do
    cmp "$S/$f" "$T/src/libcamera/software_isp/$f" || { echo "$f of the tree differs from hwisp/src"; exit 1; }
done
if [ -n "${A6L_IPA_TREE:-}" ]; then
    for f in a6l_aeawb.h a6l_af_fast.h a6l_look.h a6l_tone_ae.h af_search.h; do
        cmp "$S/$f" "$A6L_IPA_TREE/src/ipa/simple/algorithms/$f" || { echo "$f of the IPA tree differs from hwisp/src"; exit 1; }
    done
    for f in debayer_params.h swisp_stats.h; do
        cmp "$T/include/libcamera/internal/software_isp/$f" "$A6L_IPA_TREE/include/libcamera/internal/software_isp/$f" ||
            { echo "$f differs between the core tree and the IPA tree"; exit 1; }
    done
    echo "PASS: IPA tree headers equal to hwisp/src, shared structures equal in both trees"
else
    echo "NOTE: A6L_IPA_TREE not set: the IPA headers under hwisp/src were not compared with an IPA source tree"
fi

# kernel patch 0009: the constants user space uses are the kernel's
kdef() { sed -n "s/^#define $1[[:space:]]\+\(0x[0-9a-f]\+\).*/\1/p" "$K/src/camss-vfe-4-8-isp.h"; }
udef() { sed -n "s/^constexpr uint32_t $1 = \(0x[0-9a-f]\+\);.*/\1/p" "$T/src/libcamera/software_isp/debayer_hwisp.cpp"; }
for pair in A6L_ISP_CAP_LUT_LIVE:kCapLutLive A6L_ISP_STATE_LUT_LIVE:kStateLutLive; do
    k=$(kdef "${pair%%:*}"); u=$(udef "${pair##*:}")
    [ -n "$k" ] && [ -n "$u" ] && [ $((k)) = $((u)) ] || { echo "FAILED: ${pair%%:*} ($k) and ${pair##*:} ($u) differ"; exit 1; }
done
for pair in LUT_LIVE:kCidIspLutLive:10 LUT_STATE:kCidIspLutState:11; do
    IFS=: read -r kn un n <<< "$pair"
    grep -q "^#define A6L_CID_ISP_$kn[[:space:]]\+(A6L_CID_ISP_BASE + $n)" "$K/src/camss-vfe-4-8-isp.h" &&
        grep -q "^constexpr uint32_t $un = kCidIspBase + $n;" "$T/src/libcamera/software_isp/debayer_hwisp.cpp" ||
        { echo "FAILED: the ISP $kn control id differs between kernel and libcamera"; exit 1; }
done
echo "PASS: live LUT control constants equal in kernel and libcamera"

# a copy of hwisp/src with one sed applied to one file; fails when the sed changed nothing
weaken() {   # name file expression
    rm -rf "$B/v-$1"; mkdir -p "$B/v-$1"; cp "$S"/*.h "$B/v-$1/"
    sed -i "$3" "$B/v-$1/$2"
    ! cmp -s "$B/v-$1/$2" "$S/$2" || { echo "FAILED: variant $1 changed nothing in $2"; exit 1; }
}
# the binary must fail and print the expected line
must_fail() {   # what binary pattern [args]
    local what=$1 bin=$2 pat=$3; shift 3
    if "$bin" "$@" > "$B/must-fail.txt" 2>&1; then echo "FAILED: $what passes"; exit 1; fi
    grep -q "$pat" "$B/must-fail.txt" || { echo "FAILED: $what fails for another reason than '$pat'"; grep FAIL "$B/must-fail.txt" | head; exit 1; }
    echo "PASS: $what fails ($(grep -c '^FAIL' "$B/must-fail.txt") checks, among them '$pat')"
}

# tone curve that follows the scene, focus sample per frame, look switch: unit test
$CXX -O1 -Werror -I"$S" -o "$B/test_tone" "$H/test_tone.cpp"
"$B/test_tone"
# ... and the simulation of the whole loop (no flicker, no pumping, no flash)
$CXX -O2 -Werror -I"$S" -o "$B/sim_tone" "$H/sim_tone.cpp"
"$B/sim_tone" > "$B/sim_tone.txt" || { cat "$B/sim_tone.txt"; exit 1; }
grep -E '^(S[0-9]|  desk|  today|  steady|  room|the window)' "$B/sim_tone.txt" | cut -c1-170 || true
tail -1 "$B/sim_tone.txt" | sed 's/^/sim_tone /'
while IFS='|' read -r name file expr unit sim; do
    weaken "$name" "$file" "$expr"
    $CXX -O1 -Wno-unused -I"$B/v-$name" -o "$B/v-$name/test_tone" "$H/test_tone.cpp"
    must_fail "test_tone without $name" "$B/v-$name/test_tone" "$unit"
    if [ -n "$sim" ]; then
        $CXX -O2 -Wno-unused -I"$B/v-$name" -o "$B/v-$name/sim_tone" "$H/sim_tone.cpp"
        must_fail "sim_tone without $name" "$B/v-$name/sim_tone" "$sim"
    fi
done <<'VARIANTS'
the step limit of the follower|a6l_tone_follow.h|s/double maxStep = 0.12;/double maxStep = 1.0;/|FAIL B no step larger than an eighth|FAIL S1 one LUT switch moves
the dead band and turn-round threshold|a6l_tone_follow.h|s/double need = lastDir != 0 && dir != lastDir ? t.reverse : t.deadband;/double need = 0.0;/|FAIL B a wish that wobbles|FAIL S5 .* LUTs in 35 s
the two uncertain frames after a LUT switch|a6l_tone_follow.h|s/if (frameSeq >= switchSeq + 3)/if (frameSeq >= switchSeq + 1)/|FAIL C the two frames after|FAIL S1 no statistics frame was linearised
the bound of the exposure cut to the curve of the frame|a6l_tone_ae.h|s/const double cutMax = std::min(cutEnd, in.baseCut + applied);/const double cutMax = cutEnd;/|FAIL D D1|
the hold of the exposure while the curve comes back|a6l_tone_ae.h|s/const double cutMin = std::min(cutMax, std::max(0.0, applied - lift - t.slack));/const double cutMin = 0.0;/|FAIL D D2|FAIL S1 when the window leaves
the band on the measured cut and backlight|a6l_tone_ae.h|s/double hold = 0.12;/double hold = 0.0;/|FAIL D D4|FAIL S3 the room moves
the compression of the highlights in the lifted curve|a6l_lut_session.h|s/x = toneGain \* x \/ (1.0 + (toneGain - 1.0) \* x);/x = std::min(1.0, toneGain * x);/|FAIL A front gain|FAIL S5 the room moves
the frame tag of the focus sample|a6l_af_fast.h|s/if (tag != static_cast<uint16_t>(frame)) {/if (false) {/|FAIL E a sample tagged|
the look switch|a6l_look.h|s/if (percent <= 0)/if (true)/|FAIL F look 100 on main|
VARIANTS

# focus: the search with a sample on every frame against one in four (simulation), and without those samples
$CXX -O2 -Werror -I"$S" -o "$B/sim_af" "$H/sim_af.cpp"
"$B/sim_af" > "$B/sim_af.txt" || { grep -E '^FAIL|^FAILED' "$B/sim_af.txt"; exit 1; }
awk '/^\[lens there after 2 frames; noise mid/{p=1} /^\[lens slow/{p=0} p && (/^\[/ || /^ pan/ || /refocus med/)' "$B/sim_af.txt" |
    sed 's/first lock.*| final/final/' | cut -c1-150
tail -1 "$B/sim_af.txt" | sed 's/^/sim_af /'
$CXX -O2 -Werror -DA6L_SIM_AF_NO_FRAMES -I"$S" -o "$B/sim_af_nf" "$H/sim_af.cpp"
must_fail "sim_af without the frames between two statistics frames" "$B/sim_af_nf" "FAIL mid, switch 1, far -> near: median refocus"

# the statistics test again, against swstats_cpu.cpp without the focus measure on the frames between
mkdir -p "$B/v-stats"
sed 's/^\t\t\tprocessNv12Focus(input);$/\t\t\t(void)input;/' "$T/src/libcamera/software_isp/swstats_cpu.cpp" > "$B/v-stats/swstats_cpu.cpp"
! cmp -s "$B/v-stats/swstats_cpu.cpp" "$T/src/libcamera/software_isp/swstats_cpu.cpp" || { echo "FAILED: the statistics variant changed nothing"; exit 1; }
g++ -std=c++20 -O2 -Wall -Wextra -DLIBCAMERA_BASE_PRIVATE -I"$H/shim" -I"$T/include" -I"$T/src/libcamera/software_isp" \
    -o "$B/v-stats/test_stats_lsc" "$H/test_stats_lsc.cpp" "$B/v-stats/swstats_cpu.cpp"
must_fail "test_stats_lsc without the focus measure between statistics frames" "$B/v-stats/test_stats_lsc" "FAIL focus on frame 9"

# preview sharpening: behaviour, timing on this machine, and without the coring
g++ -std=c++17 -O3 -Wall -Wextra -Werror -I"$S" -o "$B/test_preview_sharp" "$H/test_preview_sharp.cpp"
"$B/test_preview_sharp"
weaken "the coring" a6l_preview_sharp.h 's/int16_t r = static_cast<int16_t>(a - th);/int16_t r = a;/'
g++ -std=c++17 -O3 -Wno-unused -I"$B/v-the coring" -o "$B/v-the coring/test_preview_sharp" "$H/test_preview_sharp.cpp"
must_fail "test_preview_sharp without the coring" "$B/v-the coring/test_preview_sharp" "FAIL noise of one code"
echo "PASS: round 2"
