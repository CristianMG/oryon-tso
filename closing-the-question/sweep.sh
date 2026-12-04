#!/usr/bin/env bash
# sweep.sh: toggle ACTLR_EL1 bits one at a time on two pinned CPUs and run the
# MP litmus after each toggle. A bit that drives "forbidden" to 0 (with similar
# interleaving counts) is a TSO-mode candidate.
#
# Requirements: root, actlr_probe loaded with allow_write=1, litmus/mp_relaxed
# and litmus/mp_acqrel built (cd ../litmus && make).
#
# Usage: sudo ./sweep.sh W R [BITS...]
#   W, R   writer / reader CPU (same cluster first, then across clusters)
#   BITS   bit numbers to try (default: 0..63). Start small: e.g. 0 1 2 3
# Env:     ROUNDS (default 20000), SKEW (default 2000), LOG (default sweep_<date>.log)
#
# Every step is appended to $LOG and synced to disk before the risky write, so if
# the machine hangs, the last line tells you which bit did it.

set -u
W=${1:?writer cpu}; R=${2:?reader cpu}; shift 2
BITS=("$@"); [ ${#BITS[@]} -eq 0 ] && BITS=($(seq 0 63))
ROUNDS=${ROUNDS:-20000}; SKEW=${SKEW:-2000}
HERE=$(cd "$(dirname "$0")" && pwd)
MP=${MP:-$HERE/../litmus/mp_relaxed}; MPACQ=${MPACQ:-$HERE/../litmus/mp_acqrel}
DBG=/sys/kernel/debug/actlr_probe
LOG=${LOG:-$HERE/sweep_$(date +%Y%m%d_%H%M%S).log}

die() { echo "error: $*" >&2; exit 1; }
log() { echo "$*" | tee -a "$LOG"; sync; }

[ "$(id -u)" -eq 0 ] || die "run as root"
[ -r $DBG/regs ] || die "actlr_probe not loaded (or debugfs not mounted)"
grep -q 'allow_write=1' $DBG/regs || die "load with: insmod actlr_probe.ko allow_write=1"
grep -q 'kernel_at_el2=1' $DBG/regs && die "kernel at EL2 (VHE): not supported"
[ -x "$MP" ] && [ -x "$MPACQ" ] || die "build the litmus first: (cd ../litmus && make)"

actlr_of() { awk -v c="cpu$1" '$1==c { sub("actlr=","",$5); print $5 }' $DBG/regs; }
set_actlr() { echo "$1 $2" > $DBG/actlr || return 1; awk '{sub("readback=","",$3); print $3}' $DBG/actlr; }
mp() { "$1" "$ROUNDS" "$SKEW" "$W,$R" 2>&1; }
summ() {  # prints "interleaved forbidden"
    local out=$1
    local i f
    i=$(echo "$out" | awk '/r0=0 r1=1/ {print $NF}')
    f=$(echo "$out" | awk '/r0=1 r1=0/ {print $4}')
    echo "${i:-?} ${f:-?}"
}

# Deep idle states can power down the core and reset ACTLR on wake.
# Disable all but state0 on the two test CPUs; restore on exit.
declare -a IDLE_RESTORE=()
for c in "$W" "$R"; do
    for s in /sys/devices/system/cpu/cpu$c/cpuidle/state*/disable; do
        [ -e "$s" ] || continue
        case "$s" in */state0/*) continue ;; esac
        IDLE_RESTORE+=("$s:$(cat "$s")")
        echo 1 > "$s"
    done
done
cleanup() {
    echo x > $DBG/restore 2>/dev/null
    for e in "${IDLE_RESTORE[@]}"; do echo "${e##*:}" > "${e%:*}"; done
    log "# cleanup done: ACTLR restored, cpuidle restored"
}
trap cleanup EXIT INT TERM

OW=$(actlr_of "$W"); OR=$(actlr_of "$R")
log "# sweep $(date -Is)  W=$W R=$R rounds=$ROUNDS skew=$SKEW"
log "# $(grep "^cpu$W " $DBG/regs)"
log "# $(grep "^cpu$R " $DBG/regs)"
[ "$OW" = "$OR" ] || log "# note: ACTLR differs between the two CPUs"

b=$(summ "$(mp "$MP")"); a=$(summ "$(mp "$MPACQ")")
log "baseline relaxed interleaved/forbidden: $b   acq_rel: $a"
case "$b" in *" 0") log "# WARNING: baseline relaxed shows 0 forbidden: the test cannot detect TSO here. Stop." ; exit 1 ;; esac

log "# bit  value_W             readback_ok  persisted  relaxed(int forb)  acq_rel(int forb)"
for bit in "${BITS[@]}"; do
    mask=$(( 1 << bit ))
    vw=$(printf '0x%016x' $(( OW ^ mask ))); vr=$(printf '0x%016x' $(( OR ^ mask )))
    log "# bit $bit: writing W=$vw R=$vr"            # synced before the risky write
    rw=$(set_actlr "$W" "$vw") || { log "$bit  write failed on cpu$W"; continue; }
    rr=$(set_actlr "$R" "$vr") || { log "$bit  write failed on cpu$R"; echo x > $DBG/restore; continue; }
    ok=no; [ "$rw" = "$vw" ] && [ "$rr" = "$vr" ] && ok=yes
    s=$(summ "$(mp "$MP")"); q=$(summ "$(mp "$MPACQ")")
    pw=$(actlr_of "$W"); pr=$(actlr_of "$R")
    per=no; [ "$pw" = "$vw" ] && [ "$pr" = "$vr" ] && per=yes
    log "$(printf '%-4s %s  %-11s  %-9s  %-17s  %s' "$bit" "$vw" "$ok" "$per" "$s" "$q")"
    echo x > $DBG/restore
done
log "# done. Candidate = readback_ok=yes, persisted=yes, relaxed forbidden 0 with interleaved comparable to baseline."
