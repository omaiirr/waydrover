#!/usr/bin/env bash
# Shim integration test.
#
# Phase A (positive): run udp_sender under drover.so with WAYDROVER_EXE set
#   to the sender; receiver must see packet+0x00+0x01+payload+payload.
# Phase B (wrong exe): WAYDROVER_EXE points elsewhere; the shim must stay
#   inactive and the receiver sees the plain payloads only.
# Phase C (zygote): sender argv carries --type=zygote; shim must stay
#   inactive even though the exe matches.
set -u

SENDER="$1"
RECEIVER="$2"
SHIM_SRC="$3"

run_phase() {
    # $1 = phase name, $2 = mode (trick|plain), $3 = WAYDROVER_EXE,
    # $4 = extra sender arg (may be empty), $5 = expect trick in log (1|0)
    local name="$1" mode="$2" gate="$3" extra="$4" expect_log="$5"
    local TMP
    TMP="$(mktemp -d)"
    cp "$SHIM_SRC" "$TMP/drover.so"
    printf 'MARKER' > "$TMP/drover-packet.bin"
    cat > "$TMP/waydrover.ini" <<EOF
[drover]
trigger = 74
packet = $TMP/drover-packet.bin
delay_ms = 10
log = 1
EOF

    if [ "$mode" = plain ]; then
        "$RECEIVER" "$TMP/port" plain > "$TMP/receiver.out" 2>&1 &
    else
        "$RECEIVER" "$TMP/port" > "$TMP/receiver.out" 2>&1 &
    fi
    local receiver_pid=$!

    for _ in $(seq 1 50); do
        [ -s "$TMP/port" ] && break
        sleep 0.1
    done
    local port
    port="$(cat "$TMP/port" 2>/dev/null)"
    if [ -z "$port" ]; then
        echo "FAIL[$name]: receiver never published a port"
        cat "$TMP/receiver.out" 2>/dev/null
        rm -rf "$TMP"
        return 1
    fi

    # shellcheck disable=SC2086
    LD_PRELOAD="$TMP/drover.so" WAYDROVER_CONFIG="$TMP/waydrover.ini" \
        WAYDROVER_EXE="$gate" \
        "$SENDER" 127.0.0.1 "$port" 2 $extra || {
        echo "FAIL[$name]: sender exited nonzero"
        kill "$receiver_pid" 2>/dev/null
        rm -rf "$TMP"
        return 1
    }

    wait "$receiver_pid"
    local status=$?
    cat "$TMP/receiver.out"
    if [ "$status" -ne 0 ]; then
        echo "FAIL[$name]: receiver reported mismatch"
        [ -f "$TMP/waydrover.log" ] && cat "$TMP/waydrover.log"
        rm -rf "$TMP"
        return 1
    fi
    if [ "$expect_log" = 1 ]; then
        grep -q "udp: first datagram" "$TMP/waydrover.log" || {
            echo "FAIL[$name]: shim log missing trigger line"
            cat "$TMP/waydrover.log" 2>/dev/null
            rm -rf "$TMP"
            return 1
        }
    else
        if grep -q "udp: first datagram" "$TMP/waydrover.log" 2>/dev/null; then
            echo "FAIL[$name]: shim fired despite gating"
            cat "$TMP/waydrover.log" 2>/dev/null
            rm -rf "$TMP"
            return 1
        fi
    fi
    echo "phase $name: OK"
    rm -rf "$TMP"
    return 0
}

SENDER_CANON="$(readlink -f "$SENDER")"

run_phase positive trick "$SENDER_CANON" "" 1 || exit 1
run_phase wrong-exe plain "/nonexistent/other-client" "" 0 || exit 1
run_phase zygote plain "$SENDER_CANON" "--type=zygote" 0 || exit 1

echo "shim integration: OK"
