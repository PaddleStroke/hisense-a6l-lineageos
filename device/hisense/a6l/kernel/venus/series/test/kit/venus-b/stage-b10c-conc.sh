#!/system/bin/sh
# venus-impl stage B10c-CONC: decoder + encoder coexistence on SDM660's single video subcore, prod5c modules.
# b10b (out10b) failure: the encoder started 2.4 s after a decoder closed, just as the decoder device's 2 s runtime
# autosuspend fired; upstream's v3 decoder power-off toggles the subcore power control that the encoder runs on ->
# encoder stall after 2 frames, firmware deaf until every session closed. prod5c: venus_core.a6l_vcodec_mode
#   1 (default) = shared-subcore refcount (power-control toggles only for the first user on / last user off)
#   0 = upstream (reproduction), 2 = shared, clocks only (diagnostic)
# Run ON THE PHONE as root (never run by the agent); any boot (prod5b's remove/probe make the live swap safe).
# Output out10c/: summary.txt (one line per run), conc.log, per-run .json/.err, dmesg deltas per scenario.
# Scenarios (each mode): W warm reuse without cold cycle (keep_on=1): dec, 4 s, enc, 4 s, dec  -> no overlap at all
#   A dec, then a paced 5 s encode starting 0.3 s after the decoder closed (decoder device suspends mid-encode)
#   B paced 10 s encode (camera-like) with a decode, a decode paused 3 s (-Z), an HEVC decode inside it
#   C decode paused 4 s (-Z) with a fast encode starting 1 s in (encoder device suspends while decoding resumes)
# Mode 1 runs W A B C; mode 0 runs A (expected to fail = proof of cause); mode 2 runs A B.
cd /data/local/tmp/venus-b || exit 2
chmod 755 venus-enc-bench venus-dec-bench *.sh 2>/dev/null
svc power stayon true 2>/dev/null; settings put global stay_on_while_plugged_in 7 2>/dev/null
K=/data/local/tmp/venus-b; O=$K/out10c; mkdir -p $O; L=$O/conc.log; D=$K/dec; S=$O/summary.txt; M=$K/modules-prod5c
P=/sys/module/venus_core/parameters; R=/sys/devices/platform/soc@0/cc00000.video-codec/power/runtime_status
log() { echo "$(date +%T) $*" | tee -a $L; sync; }
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 2; }
grep -q hisense,hlte730t /proc/device-tree/compatible || { echo "not an A6L"; exit 2; }
sha256sum $M/*.ko $K/venus-dec-bench $K/venus-enc-bench >> $L
want=$(modinfo -F srcversion $M/venus-core.ko 2>/dev/null)
find_nodes() {
    dec=""; enc=""; i=0
    while [ $i -lt 50 ] && { [ -z "$dec" ] || [ -z "$enc" ]; }; do
        for d in /sys/class/video4linux/video*; do
            case "$(cat $d/name 2>/dev/null)" in qcom-venus-decoder) dec=/dev/${d##*/};; qcom-venus-encoder) enc=/dev/${d##*/};; esac
        done; [ -n "$dec" ] && [ -n "$enc" ] || sleep 0.1; i=$((i+1))
    done
    [ -n "$dec" ] && chown media:camera $dec $enc 2>/dev/null && chmod 0660 $dec $enc 2>/dev/null
}
stop android-hardware-media-c2-v4l2-hal 2>/dev/null; sleep 1
if [ "$(cat $P/../srcversion 2>/dev/null)" != "$want" ]; then
    for m in venus_dec venus_enc venus_core; do
        grep -q "^$m " /proc/modules || continue
        rmmod $m && log "rmmod $m" || { log "FAIL: rmmod $m (reboot with persist.vendor.a6l.venus=0)"; start android-hardware-media-c2-v4l2-hal; exit 6; }
    done
    [ -e /vendor/firmware/qcom/venus-4.4/venus.mdt ] || echo -n $K/fw > /sys/module/firmware_class/parameters/path
    for m in mc videodev videobuf2-common videobuf2-memops videobuf2-v4l2 videobuf2-dma-contig v4l2-mem2mem venus-core venus-enc venus-dec; do
        grep -q "^$(echo $m | tr - _) " /proc/modules && continue
        f=$M/$m.ko; [ -e $f ] || f=$K/modules/$m.ko; [ -e $f ] || f=/vendor/lib/modules/$m.ko
        insmod $f; log "insmod $f rc=$?"
    done
fi
find_nodes
[ -n "$dec" ] && [ -n "$enc" ] || { log "FAIL: nodes missing (dec '$dec' enc '$enc')"; dmesg | grep -a -E "qcom-venus|A6L venus" | tail -40 >> $L; start android-hardware-media-c2-v4l2-hal; exit 4; }
log "decoder $dec encoder $enc srcversion $(cat $P/../srcversion) vcodec_mode=$(cat $P/a6l_vcodec_mode)"
ref_md5() { grep "^$1 " $D/reference.txt | sed 's/.*md5_nv12 //'; }
ref_n() { grep "^$1 " $D/reference.txt | sed 's/.*,\([0-9]*\)  md5.*/\1/'; }
field() { sed "s/.*\"$2\":\"*\([^,\"}]*\)\"*.*/\1/" $1; }
FAILS=0; MF=0
dmark() { DM=$(dmesg | wc -l); }
ddelta() { dmesg | tail -n +$((DM+1)) | grep -a -E "venus|A6L|iommu|smmu|Unbalanced|WARNING|BUG|Call trace" > $O/$1.dmesg
           log "$1: $(grep -c 'session wait TIMEOUT' $O/$1.dmesg) session timeouts, $(grep -c 'A6L venus vcodec' $O/$1.dmesg) shared-subcore transitions"; }
enc_bg() { t=$1; shift; ./venus-enc-bench -D $enc -w 1280 -h 720 -r 30 -b 12000000 "$@" -o $O/m$MODE-$t-enc.h264 > $O/m$MODE-$t-enc.json 2> $O/m$MODE-$t-enc.err & EPID=$!; }
enc_wait() {
    wait $EPID; erc=$?; ok=0; grep -q '"pass":true' $O/m$MODE-$1-enc.json && ok=1; [ $ok = 1 ] || MF=$((MF+1))
    printf "m%s %-8s enc rc=%s pass=%s %s\n" $MODE $1 $erc $ok "$(tail -1 $O/m$MODE-$1-enc.err | cut -c1-100)" | tee -a $S >> $L
}
dec_run() {
    t=$1; f=$2; shift 2
    ./venus-dec-bench -D $dec -i $D/$f -L $O/steps.txt -e $(ref_n $f) "$@" > $O/m$MODE-$t-dec.json 2> $O/m$MODE-$t-dec.err; rc=$?
    [ $rc = 0 ] || MF=$((MF+1))
    printf "m%s %-8s dec %-22s rc=%s pass=%s frames=%s fps_steady=%s why=%s\n" $MODE $t $f $rc "$(field $O/m$MODE-$t-dec.json pass)" \
        "$(field $O/m$MODE-$t-dec.json frames)" "$(field $O/m$MODE-$t-dec.json fps_steady)" "$(field $O/m$MODE-$t-dec.json why)" | tee -a $S >> $L
}
settle() { sleep 5; log "runtime $(cat $R)"; }
scen_W() { tag=m$MODE-W; settle; dmark; echo 1 > $P/a6l_keep_on; sleep 1
    dec_run W1 cam720-high.h264 -N; sleep 4; enc_bg W2 -n 150; enc_wait W2; sleep 4; dec_run W3 syn1080-high.h264 -N
    echo 0 > $P/a6l_keep_on; ddelta $tag; }
scen_A() { tag=m$MODE-A; settle; dmark
    dec_run A1 cam720-high.h264 -N; sleep 0.3; enc_bg A2 -n 150 -p; enc_wait A2; sleep 1; dec_run A3 cam720-high.h264 -N; ddelta $tag; }
scen_B() { tag=m$MODE-B; settle; dmark; enc_bg B -n 300 -p; sleep 1
    dec_run B1 syn1080-high.h264 -N; sleep 0.5
    dec_run B2 cam720-high.h264 -N -Z 3000; sleep 0.5
    dec_run B3 syn1080-main.hevc -N; enc_wait B; ddelta $tag; }
scen_C() { tag=m$MODE-C; settle; dmark
    ( ./venus-dec-bench -D $dec -i $D/cam720-high.h264 -L $O/steps.txt -e $(ref_n cam720-high.h264) -N -Z 4000 > $O/m$MODE-C-dec.json 2> $O/m$MODE-C-dec.err; echo $? > $O/m$MODE-C-dec.rc ) & DPID=$!
    sleep 1; enc_bg C -n 150; enc_wait C; wait $DPID; rc=$(cat $O/m$MODE-C-dec.rc); [ "$rc" = 0 ] || MF=$((MF+1))
    printf "m%s %-8s dec %-22s rc=%s pass=%s frames=%s why=%s\n" $MODE C cam720-high.h264 $rc "$(field $O/m$MODE-C-dec.json pass)" \
        "$(field $O/m$MODE-C-dec.json frames)" "$(field $O/m$MODE-C-dec.json why)" | tee -a $S >> $L; ddelta $tag; }
run_mode() { MODE=$1; shift; settle; echo $MODE > $P/a6l_vcodec_mode; MF=0; log "=== mode $MODE: $*"
    for s in "$@"; do scen_$s; done; log "=== mode $MODE: $MF failure(s)"; eval MF$MODE=$MF; }

run_mode 1 W A B C
FAILS=$MF1
run_mode 0 A
run_mode 2 A B
echo 1 > $P/a6l_vcodec_mode
settle; log "runtime after all: $(cat $R) (expect suspended)"
dmesg | grep -a -E "A6L venus|qcom-venus|HW is overloaded|WARNING|Unbalanced" | tail -400 > $O/conc-dmesg.txt
start android-hardware-media-c2-v4l2-hal 2>/dev/null
cat $S
log "mode 1 (prod5c default): $MF1 failure(s); mode 0 (upstream, expected to fail A): $MF0; mode 2 (clocks only): $MF2"
log "RESULT: $FAILS failure(s) in the default mode"
