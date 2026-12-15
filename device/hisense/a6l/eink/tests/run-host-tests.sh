#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# eink3 offline tests on a Linux host (no phone, no QEMU): unit tests of the policy / key / touch logic, then a6l_epdd
# (host build, fake libtcon) + a6l_eink_mirror (host build) end to end over the control socket, then key + rear-touch
# events through FIFOs. Needs cc/clang, libdrm headers (libdrm-dev), python3 + numpy. usage: run-host-tests.sh [WORKDIR]
# Optional (their tests are SKIPPED without them): aarch64-linux-gnu-gcc + qemu-aarch64 (NEON kernels), javac + java (fenced-capture protocol).
set -uo pipefail
S=$(cd "$(dirname "$0")/.." && pwd); W=${1:-$(mktemp -d)}; mkdir -p "$W"; cd "$W"
CC=${CC:-cc}; DRM=$(pkg-config --cflags libdrm 2>/dev/null || echo -I/usr/include/libdrm); pass=0; fail=0
ok() { echo "PASS $*"; pass=$((pass+1)); }; ko() { echo "FAIL $*"; fail=$((fail+1)); }
$CC -Wall -Wextra -O1 -o t_logic "$S/tests/test_eink_logic.c" "$S/src/eink_logic.c" && ./t_logic | tail -1 | grep -q TESTS_PASS && ok unit-logic || ko unit-logic
# KMS properties use external integers; semantic enum-only tests miss ABI mismatches.
$CC -O2 -Wall -Wextra -o t_blend_abi "$S/tests/test_plane_blend_abi.c" "$S/src/eink_logic.c" && ./t_blend_abi > t_blend_abi.log 2>&1 && ok plane-blend-kernel-abi || { ko plane-blend-kernel-abi; cat t_blend_abi.log; }
$CC -shared -fPIC -o libfake_tcon.so "$S/tests/fake_tcon.c" || ko fake-lib
# r5 review round4 F35: real drive()/run_update()/exec_cmd() with fake rails + page flips (rail/flip failures, recovery)
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o t_drive "$S/tests/test_epdd_drive.c" "$S/tests/fake_tcon.c" -ldrm -ldl && ./t_drive > t_drive.log 2>&1 && grep -q "A6L_EPDD_DRIVE_TEST PASS" t_drive.log && ok epdd-drive-rails-recovery || { ko epdd-drive-rails-recovery; grep FAIL t_drive.log; }
# eink-lockscreen: lockframe keeps the covered picture + CRTC off after each lock picture; lock restore only while still shown
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o t_lock "$S/tests/test_epdd_lock.c" "$S/tests/fake_tcon.c" -ldrm -ldl && ./t_lock > t_lock.log 2>&1 && grep -q "A6L_EPDD_LOCK_TEST PASS" t_lock.log && ok epdd-lockframe-restore || { ko epdd-lockframe-restore; grep FAIL t_lock.log; }
# r5 bug hunt eink-display E1: a late page-flip event is never taken for the next flip's completion (fake event stream)
# eink-round6d: pure white / pure black stay exact through composition, tone, resize and epdd's input conversion
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o t_white "$S/tests/test_white_path.c" "$S/src/eink_logic.c" "$S/tests/fake_tcon.c" -ldrm -ldl && ./t_white > t_white.log 2>&1 && grep -q "A6L_WHITE_PATH_TEST PASS" t_white.log && ok white-black-exact-path || { ko white-black-exact-path; grep -E "FAIL|info" t_white.log; }
$CC -O1 -Wall -Wno-misleading-indentation $DRM -o t_flip "$S/tests/test_epdd_flip.c" "$S/tests/fake_tcon.c" -ldrm -ldl && ./t_flip > t_flip.log 2>&1 && grep -q "A6L_EPDD_FLIP_TEST PASS" t_flip.log && ok epdd-flip-late-event || { ko epdd-flip-late-event; grep FAIL t_flip.log; }
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o epdd "$S/src/a6l_epdd.c" -ldrm -ldl && ok build-epdd || ko build-epdd
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o mirror "$S/src/a6l_eink_mirror.c" "$S/src/eink_logic.c" -ldrm && ok build-mirror || ko build-mirror
# S1 (11 Dec 2026, docs/review-20261211/eink.md 5.1): streamed scan-out, pooled frame store, rail hold. One scenario
# (22 updates, 917 drive frames) through the real update path in six timing configurations: the drive frames that reach
# the scan-out must be the ones the source before S1 scanned (tests/stream_golden.txt = its per-update digests: built with
# -DA6L_EPDD_SRC=<a6l_epdd.c of commit 405cdc7>, "t_stream record serial"), each once and in order; an underrun only adds
# idle frames. Then the unit cases (underrun rule, faults, rails, error paths, recovery clear, memory, runtime switch).
python3 "$S/tests/gen_frames.py" epd --epd >/dev/null && $CC -O2 -Wall -Wextra -Wno-misleading-indentation $DRM -o t_stream "$S/tests/test_epdd_stream.c" "$S/tests/fake_tcon.c" -ldrm -ldl -lpthread && ok build-epdd-stream-test || ko build-epdd-stream-test
tr -d '\r' < "$S/tests/stream_golden.txt" > s1-golden.txt
for c in serial old stream stream-slowgen stream-free stream-under; do
    timeout 300 ./t_stream record $c s1-$c epd > s1-$c.log 2>&1 && grep -q "A6L_EPDD_STREAM_RECORD PASS" s1-$c.log && cmp -s s1-$c.digest s1-golden.txt && cmp -s s1-$c.frames s1-serial.frames && ok "epdd-stream-sequence-$c ($(grep -o 'drive_frames=[0-9]* idle_inside=[0-9]*' s1-$c.log))" || { ko epdd-stream-sequence-$c; grep FAIL s1-$c.log; }
done
rm -rf s1_trace; timeout 600 ./t_stream unit epd > t_stream_unit.log 2>&1 && grep -q "A6L_EPDD_STREAM_TEST PASS" t_stream_unit.log && ok "epdd-stream-unit ($(grep -c '^ok' t_stream_unit.log) checks; $(grep -o 'before S1 [0-9]* ms, streamed [0-9]* ms' t_stream_unit.log) in the timing model)" || { ko epdd-stream-unit; grep FAIL t_stream_unit.log; }
# the same scenario with the source before S1 itself, and its --dry frame dump against the new one's, when the repository history is at hand
if git -C "$S" show 405cdc7:device/hisense/a6l/eink/src/a6l_epdd.c > s1-old-epdd.c 2>/dev/null && [ -s s1-old-epdd.c ]; then
    $CC -O2 -w $DRM -DA6L_EPDD_SRC="\"$PWD/s1-old-epdd.c\"" -o t_stream_old "$S/tests/test_epdd_stream.c" "$S/tests/fake_tcon.c" -ldrm -ldl -lpthread && $CC -O1 -w $DRM -o epdd_old s1-old-epdd.c -ldrm -ldl || ko build-epdd-before-s1
    b=0; for c in serial overlap; do timeout 300 ./t_stream_old record $c s1-before-$c epd > s1-before-$c.log 2>&1 && cmp -s s1-before-$c.frames s1-stream.frames && cmp -s s1-before-$c.frames s1-stream-under.frames || b=1; done
    [ $b = 0 ] && ok "epdd-stream-before-after (source before S1, serial and overlapped: the same $(wc -l < s1-stream.frames) drive frames as streamed, frame by frame)" || ko epdd-stream-before-after
    head -c $((0x70080)) /dev/zero > s1-wf.bin; printf 'show epd/p0.pgm reading\nshow epd/p8.pgm fastest\n' > s1-dry.cmds
    d0=$(A6L_FAKE_TCON_CONTENT=1 ./epdd_old --dry - --lib ./libfake_tcon.so --waveform s1-wf.bin --script s1-dry.cmds 2>/dev/null | grep '^A6L_EINK_RLE' | sha256sum)
    d1=$(A6L_FAKE_TCON_CONTENT=1 ./epdd --dry - --lib ./libfake_tcon.so --waveform s1-wf.bin --script s1-dry.cmds 2>/dev/null | grep '^A6L_EINK_RLE' | sha256sum)
    [ -n "$d0" ] && [ "$d0" = "$d1" ] && [ "$d0" != "$(printf '' | sha256sum)" ] && ok "epdd-dry-dump-before-after (--dry frame dump bit-identical)" || ko "epdd-dry-dump-before-after"
else echo "SKIP epdd-stream-before-after (no git history with commit 405cdc7 here; the golden digests above stand in for it)"; fi
$CC -O2 -Wall -Wextra -o t_integer "$S/tests/test_plane_integer.c" "$S/src/eink_logic.c" && ./t_integer > t_integer.log 2>&1 && ok plane-integer-equivalence || { ko plane-integer-equivalence; cat t_integer.log; }
# review 11 Dec 2026 (docs/review-20261211/eink.md 5.2 step A): the arm64 NEON kernels of eink_logic.c give the scalar
# code's bytes (every colour, every alpha/luma/background blend, fixed pictures in both orientations, odd sizes and
# strides). The native run has no NEON on x86: it checks the scalar code and the new entry points against their models.
# The NEON code itself runs in the second test, built for aarch64 and run under qemu-user; that test is SKIPPED, not
# passed, when the cross compiler (A64CC) or qemu-aarch64 (QEMU_A64) is missing. Both runs must print the same digest.
$CC -O2 -Wall -Wextra -o t_simd "$S/tests/test_simd.c" "$S/src/eink_logic.c" && ./t_simd > t_simd.log 2>&1 && grep -q "A6L_SIMD_TEST PASS" t_simd.log && ok "simd-reference-native ($(grep -o 'checks=[0-9]*' t_simd.log) $(grep -o 'neon_built=[01]' t_simd.log | tail -1))" || { ko simd-reference-native; grep -m5 FAIL t_simd.log; }
A64CC=${A64CC:-aarch64-linux-gnu-gcc}; QEMU_A64=${QEMU_A64:-qemu-aarch64}
if command -v "$A64CC" >/dev/null 2>&1 && command -v "$QEMU_A64" >/dev/null 2>&1; then
    $A64CC -O2 -Wall -Wextra -static -o t_simd_a64 "$S/tests/test_simd.c" "$S/src/eink_logic.c" && timeout 900 "$QEMU_A64" ./t_simd_a64 > t_simd_a64.log 2>&1 && grep -q "A6L_SIMD_TEST PASS .*neon_built=1 " t_simd_a64.log \
        && [ "$(grep -o 'digest=[0-9a-f]*' t_simd_a64.log)" = "$(grep -o 'digest=[0-9a-f]*' t_simd.log)" ] \
        && ok "simd-neon-equals-scalar-qemu-aarch64 ($(grep -o 'checks=[0-9]*' t_simd_a64.log), NEON horizontal pass in $(grep -o 'neon_horizontal_geometries=[0-9/]*' t_simd_a64.log | cut -d= -f2) resize geometries, same digest as the native run)" \
        || { ko simd-neon-equals-scalar-qemu-aarch64; grep -m5 FAIL t_simd_a64.log; tail -1 t_simd_a64.log; }
else echo "SKIP simd-neon-equals-scalar-qemu-aarch64 (needs $A64CC and $QEMU_A64: the NEON code was NOT executed in this run)"; fi
$CC -O1 -Wall -Wextra -Wno-misleading-indentation $DRM -o t_appearance "$S/tests/test_mirror_appearance.c" "$S/src/eink_logic.c" -ldrm && ./t_appearance > t_appearance.log 2>&1 && ok mirror-appearance-frame-gate || { ko mirror-appearance-frame-gate; cat t_appearance.log; }
# eink-round4: only LCD layout changes discard a capture (content flips of other planes / the e-ink lessee plane do not)
$CC -O1 -Wall -Wextra -Wno-unused-function $DRM -o t_capguard "$S/tests/test_capture_guard.c" && ./t_capguard > t_capguard.log 2>&1 && grep -q "A6L_CAPTURE_GUARD_TEST PASS" t_capguard.log && ok capture-guard-layout || { ko capture-guard-layout; grep FAIL t_capguard.log; }
python3 "$S/tests/gen_frames.py" frames >/dev/null && ok frames || ko frames
head -c $((0x70080)) /dev/urandom > wf.bin; head -c $((0x70080)) /dev/zero | tr '\0' '\377' > erased.bin
rm -rf e2e; mkdir e2e
./epdd --dry e2e/u --lib ./libfake_tcon.so --waveform /nonexistent --waveform erased.bin --waveform wf.bin --listen e2e/sock > e2e/epdd.log 2>&1 &
EP=$!; sleep 1
timeout 40 ./mirror --epd-socket e2e/sock --source 'files:frames/f%d.raw' --no-props --mode mirror --key-dev none --touch-dev none --frames 56 --clear-every 3 > e2e/mirror.log 2>&1
python3 - <<'PY' > e2e/client.log 2>&1
import socket
s=socket.socket(socket.AF_UNIX); s.connect("e2e/sock"); f=s.makefile("rwb")
for c in [b"ping\n", b"status\n", b"frame 720 1440 reading\n"+bytes([128])*(720*1440), b"mode fast\n",
          b"lockframe 720 1440 reading\n"+bytes([60])*(720*1440), b"lock restore\n", b"quit\n"]:
    f.write(c); f.flush(); print(c[:24], "->", f.readline().decode().strip())
PY
wait $EP
grep -q "waveform from erased.bin rejected" e2e/epdd.log && grep -q "waveform: wf.bin" e2e/epdd.log && ok waveform-fallback-order || ko waveform-fallback-order
first=$(grep 'cmd:' e2e/mirror.log | head -1)
[[ "$first" == *'cmd: frame '* ]] && ok mirror-enter-without-redundant-clear || ko "mirror-enter-first-command: $first"
q=$(grep -c "cmd: frame 720 1440 quality\|cmd: frame 720 1440 clean" e2e/mirror.log); f=$(grep -c "cmd: frame 720 1440 fastest" e2e/mirror.log)
[ "$q" -ge 2 ] && [ "$f" -ge 5 ] && ok "mirror-policy quality=$q fastest=$f" || ko "mirror-policy quality=$q fastest=$f"
grep -q "cmd: refresh\|cmd: frame 720 1440 quality" e2e/mirror.log && ok mirror-settle || ko mirror-settle
grep -q "OK pong" e2e/client.log && grep -q "OK updates=" e2e/client.log && grep -q "reading.*OK shown" e2e/client.log && ok socket-protocol || ko socket-protocol
grep -q "lockframe.*OK lock picture shown" e2e/client.log && grep -q "lock restore.*OK lock restore: earlier picture redrawn" e2e/client.log && ok socket-lock-protocol || ko socket-lock-protocol
n=$(grep -c "epdd: OK" e2e/mirror.log); r=$(grep -c "cmd:" e2e/mirror.log); [ "$n" = "$r" ] && [ "$r" -gt 0 ] && ok "every command answered OK ($r cmds, $n replies)" || ko "unanswered commands ($r cmds, $n OK replies)"
# r5 review round4 F36: failed / unacknowledged frames are resent for a static page (ERR, disconnect, lost reply)
python3 "$S/tests/mirror_ack_test.py" ./mirror ack > ack.log 2>&1; grep -q "MIRROR_ACK_TEST PASS" ack.log && ok mirror-ack-resend || { ko mirror-ack-resend; cat ack.log; }
# eink-round4: pipelined capture: the next page is captured during the (simulated) drive and sent at the reply
env persist.sys.a6l.eink.refresh=stock timeout 30 ./mirror --dry --interval 100 --source 'files:frames/f%d.raw' --mode mirror --key-dev none --touch-dev none --frames 200 > pipeline.log 2>&1
python3 "$S/tests/pipeline_check.py" pipeline.log > pipeline_check.log 2>&1 && ok "mirror-pipelined-capture ($(cut -c1-60 pipeline_check.log))" || { ko mirror-pipelined-capture; cat pipeline_check.log; }
rm -rf io; mkdir io; mkfifo io/key io/touch
timeout 25 ./mirror --dry --source 'files:frames/f%d.raw' --no-props --key-dev io/key --touch-dev io/touch --touch-debug > io/mirror.log 2>&1 &
MP=$!; sleep 0.5; python3 "$S/tests/input_test.py" io/key io/touch > io/driver.log 2>&1; sleep 0.5; kill $MP 2>/dev/null; wait $MP 2>/dev/null
L=io/mirror.log
grep -q "e-ink key: mirror" $L && grep -q "e-ink key long press: refresh" $L && grep -q "e-ink key: off" $L && ok key-state-machine || ko key-state-machine
grep -q "TOUCH_OUT 3 53 541" $L && grep -q "TOUCH_OUT 3 54 1170" $L && ok touch-centre-mapping || ko touch-centre-mapping
grep -q "TOUCH_OUT 3 53 0" $L && grep -q "TOUCH_OUT 3 54 0" $L && ok touch-corner-mapping || ko touch-corner-mapping
[ "$(grep -c 'TOUCH_OUT 3 57 [0-9]' $L)" = 1 ] && ok "touch: only the in-picture contact forwarded (off/bar/after-off dropped)" || ko "touch forwarding count $(grep -c 'TOUCH_OUT 3 57 [0-9]' $L)"
# r5 bug hunt eink-display E2: rear touch device lost with a finger down -> contact lifted on uinput, device reopened
timeout 60 python3 "$S/tests/touch_loss_test.py" ./mirror 'frames/f%d.raw' "$W" > touch_loss_driver.log 2>&1 && grep -q "TOUCH_LOSS_TEST PASS" touch_loss_driver.log && ok mirror-touch-loss-recovery || { ko mirror-touch-loss-recovery; cat touch_loss_driver.log; }
# eink-round6: a rear flick keeps its timing while a (slow, 250 ms) capture runs; the single-loop control shows the burst
timeout 30 python3 "$S/tests/touch_latency_test.py" ./mirror 'frames/f%d.raw' "$W" 1 > touch_lat1.out 2>&1 && grep -q "TOUCH_LATENCY_TEST PASS" touch_lat1.out && ok "mirror-touch-latency ($(grep -o 'max_ms=[0-9.-]* span_ratio=[0-9.]*' touch_lat1.out))" || { ko mirror-touch-latency; cat touch_lat1.out; }
timeout 30 python3 "$S/tests/touch_latency_test.py" ./mirror 'frames/f%d.raw' "$W" 0 > touch_lat0.out 2>&1 && grep -q "TOUCH_LATENCY_TEST FAIL" touch_lat0.out && ok "mirror-touch-latency-control (--touch-thread 0 reproduces the burst: $(grep -o 'max_ms=[0-9.-]* span_ratio=[0-9.]*' touch_lat0.out))" || { ko mirror-touch-latency-control; cat touch_lat0.out; }
# eink-round10: a finger on the rear panel during the screen switch is never forwarded (user 19:24:47: launcher page changed)
timeout 60 python3 "$S/tests/touch_guard_test.py" ./mirror 'frames/f%d.raw' "$W" > touch_guard.out 2>&1 && grep -q "TOUCH_GUARD_TEST PASS" touch_guard.out && ok "mirror-touch-guard (contact down at mirror ON / before the first page: not forwarded)" || { ko mirror-touch-guard; cat touch_guard.out; }
# 20 Nov 2026: rear touch only while the e-ink is the active face (mirror in LCD mode: picture mirrored, touches dropped)
timeout 90 python3 "$S/tests/touch_face_test.py" ./mirror 'frames/f%d.raw' frames/f0.raw "$W" > touch_face.out 2>&1 && grep -q "TOUCH_FACE_TEST PASS" touch_face.out && ok "mirror-touch-face (LCD active: dropped; e-ink active: forwarded; lifted at the switch)" || { ko mirror-touch-face; cat touch_face.out; }
# eink-round11: e-ink warm-up during the LCD -> e-ink switch handshake (first frame at the warm reply, no warm-up when unsafe)
timeout 60 python3 "$S/tests/prewarm_test.py" ./mirror 'frames/f%d.raw' "$W" > prewarm.out 2>&1 && grep -q "PREWARM_TEST PASS" prewarm.out && ok "mirror-prewarm (warm at the e-ink request, first frame at the warm reply)" || { ko mirror-prewarm; cat prewarm.out; }
# eink-round11: opt-in inverted rendering (persist.sys.a6l.eink.invert = 1)
timeout 60 python3 "$S/tests/invert_test.py" ./mirror 'frames/f%d.raw' "$W" > invert.out 2>&1 && grep -q "INVERT_TEST PASS" invert.out && ok "mirror-invert (persist.sys.a6l.eink.invert)" || { ko mirror-invert; cat invert.out; }
# eink-round9: idle capture back-off (static page: ~34 captures in 12 s instead of ~115)
timeout 60 python3 "$S/tests/idle_backoff_test.py" ./mirror frames/f0.raw "$W" > idle_backoff.out 2>&1 && grep -q "IDLE_BACKOFF_TEST PASS" idle_backoff.out && ok "mirror-idle-backoff ($(grep -o 'captures in 12 s.*' idle_backoff.out))" || { ko mirror-idle-backoff; cat idle_backoff.out; }
# review 11 Dec 2026 (docs/review-20261211/eink.md 5.2 step B): fenced capture. Host tests cover the message layout
# (C, and the Java encoder of the system side taken out of frameworks/base patch 0011), frame validation, path
# selection, back-off, the comparison numbers, and the mirror end to end against a stand-in for the system side
# (copy transport). NOT covered anywhere off the phone: the compositor's buffer and fence, the hardware-buffer
# transport, A6lEinkCapture itself, SELinux.
$CC -O1 -Wall -Wextra -o t_fcap "$S/tests/test_fcap.c" "$S/src/eink_logic.c" && ./t_fcap > t_fcap.log 2>&1 && grep -q "A6L_FCAP_TEST PASS" t_fcap.log && ok "fcap-logic ($(grep -o 'checks=[0-9]*' t_fcap.log))" || { ko fcap-logic; grep -m5 FAIL t_fcap.log; }
FWP="$S/../rom/android/patches/frameworks/base/0011-a6l-eink-fenced-capture.patch"
if command -v javac >/dev/null 2>&1 && command -v java >/dev/null 2>&1 && [ -f "$FWP" ]; then
    rm -rf fcapj; mkdir -p fcapj/com/android/server/display fcapj/cls
    tr -d '\r' < "$FWP" | awk '/^\+\+\+ b\/.*A6lEinkCaptureProtocol\.java/{on=1; next} /^--- /{on=0} on && /^\+/{print substr($0, 2)}' > fcapj/com/android/server/display/A6lEinkCaptureProtocol.java
    javac -Xlint:all -Werror -d fcapj/cls fcapj/com/android/server/display/A6lEinkCaptureProtocol.java "$S/tests/FcapProtocolCheck.java" > fcapj/javac.log 2>&1 \
        && java -cp fcapj/cls FcapProtocolCheck vectors > fcapj/java.hex 2> fcapj/java.log && ./t_fcap vectors > fcapj/c.hex && [ "$(wc -l < fcapj/c.hex)" = 200 ] && cmp -s fcapj/java.hex fcapj/c.hex \
        && java -cp fcapj/cls FcapProtocolCheck decode fcapj/c.hex 2>> fcapj/java.log | grep -q "FCAP_JAVA_PROTOCOL_PASS 200" \
        && ok "fcap-protocol-java-equals-c (the patch's Java encoder and the C one: the same 200 messages, byte for byte, decoded both ways)" || { ko fcap-protocol-java-equals-c; cat fcapj/javac.log fcapj/java.log 2>/dev/null | head -20; }
else echo "SKIP fcap-protocol-java-equals-c (needs javac, java and the frameworks/base patch 0011 beside this tree)"; fi
timeout 300 python3 "$S/tests/fcap_test.py" ./mirror frames "$W" > fcap_e2e.out 2>&1 && grep -q "FCAP_E2E_TEST PASS" fcap_e2e.out && ok "mirror-fenced-capture ($(grep -o 'checks=[0-9]*' fcap_e2e.out): default never contacts the system side; fenced pictures exact; fallback, reconnect, compare, live switch)" || { ko mirror-fenced-capture; grep -v '^DEBUG' fcap_e2e.out | tail -15; }
echo "EINK3_HOST_TESTS pass=$pass fail=$fail (workdir $W)"
[ $fail = 0 ]
