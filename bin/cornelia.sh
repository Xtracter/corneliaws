#!/bin/bash

# Cornelia Web Server
# (c) CrazedoutSoft 2022 - 2025 Fredrik Roos

usage() {
    echo "Cornelia Web Server - Linux"
    echo
    echo "Usage:"
    echo "  $0 start   [http|ssl|tls|all] [options]"
    echo "  $0 stop    [http|ssl|tls|all]"
    echo "  $0 restart [http|ssl|tls|all] [options]"
    echo "  $0 status  [http|ssl|tls|all]"
    echo "  $0 -h | --help"
    echo
    echo "Default action: status"
    echo "Default mode:   all"
    echo
    echo "CORNELIA_HOME must point to the installation directory."
    if [[ "${1:-1}" == "0" ]]; then
    local home="${CORNELIA_HOME:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"

    echo
    echo "Server command-line options:"
    CORNELIA_HOME="$home" "$home/bin/cornelia_d" --help
    exit $?
fi

exit 1
}

case "${1:-}" in
    -h|--help)
        usage 0
        ;;
esac

if [[ -z "${CORNELIA_HOME:-}" ]]; then
    echo "ERROR: CORNELIA_HOME is not defined."
    exit 1
fi

BIN="$CORNELIA_HOME/bin/cornelia_d"
CONF="$CORNELIA_HOME/conf/corny.conf"
LOG="$CORNELIA_HOME/log"
RUN="$CORNELIA_HOME/run"

mkdir -p "$LOG" "$RUN" || exit 1

banner() {
    echo "***********************************************"
    echo "* Cornelia Web Server                         *"
    echo "* (c) CrazedoutSoft 2022 - 2025 Fredrik Roos    *"
    echo "***********************************************"
    echo
}

is_running() {
    local mode="$1"
    local pidfile="$RUN/cornelia-$mode.pid"
    local pid

    [[ -f "$pidfile" ]] || return 1

    read -r pid < "$pidfile"

    [[ "$pid" =~ ^[0-9]+$ ]] || return 1

    kill -0 "$pid" 2>/dev/null &&
        [[ "$(readlink -f "/proc/$pid/exe")" == \
           "$(readlink -f "$BIN")" ]]
}

start() {
    local mode="$1"
    shift

    local pidfile="$RUN/cornelia-$mode.pid"
    local args=()

    if is_running "$mode"; then
        echo "Cornelia $mode is already running."
        return 0
    fi

    if [[ ! -x "$BIN" ]]; then
        echo "ERROR: Cannot execute $BIN"
        return 1
    fi

    if [[ ! -r "$CONF" ]]; then
        echo "ERROR: Cannot read $CONF"
        return 1
    fi

    case "$mode" in
        http) args=(-http) ;;
        ssl)  args=(-ssl) ;;
        tls)  args=(-tls) ;;
        *)
            echo "Invalid server mode: $mode"
            return 1
            ;;
    esac

    echo "Starting Cornelia $mode..."

    nohup "$BIN" "${args[@]}" "$@" -c "$CONF" \
        >> "$LOG/$mode.log" \
        2>> "$LOG/$mode-error.log" \
        < /dev/null &

    local pid=$!
    echo "$pid" > "$pidfile"

    sleep 1

    if is_running "$mode"; then
        echo "Cornelia $mode started (PID: $pid)"
    else
        echo "ERROR: Cornelia $mode failed to start."
        echo "See $LOG/$mode-error.log"
        rm -f "$pidfile"
        return 1
    fi
}

stop() {
    local mode="$1"
    local pidfile="$RUN/cornelia-$mode.pid"

    if ! is_running "$mode"; then
        echo "Cornelia $mode is not running."
        rm -f "$pidfile"
        return 0
    fi

    local pid
    read -r pid < "$pidfile"

    echo "Stopping Cornelia $mode (PID: $pid)..."

    kill -TERM "$pid" || return 1

    # Wait up to 10 seconds for graceful shutdown.
    for ((i=0; i<10; i++)); do
        if ! is_running "$mode"; then
            rm -f "$pidfile"
            echo "Cornelia $mode stopped."
            return 0
        fi

        sleep 1
    done

    echo "WARNING: Cornelia $mode did not stop."
    echo "PID: $pid"
    return 1
}

status() {
    local mode="$1"

    if is_running "$mode"; then
        local pid
        read -r pid < "$RUN/cornelia-$mode.pid"

        printf "%-8s \033[32m%-12s\033[0m PID: %s\n" \
            "${mode^^}" "RUNNING" "$pid"
    else
        printf "%-8s \033[31m%-12s\033[0m\n" \
            "${mode^^}" "STOPPED"
    fi
}

restart() {
    local mode="$1"
    shift

    stop "$mode" && start "$mode" "$@"
}

#usage() {
#    echo "Usage:"
#    echo "  $0 start   [http|ssl|tls|all] [options]"
#    echo "  $0 stop    [http|ssl|tls|all]"
#    echo "  $0 restart [http|ssl|tls|all] [options]"
#    echo "  $0 status  [http|ssl|tls|all]"
#    exit 1
#}

banner

ACTION="${1:-status}"
MODE="${2:-all}"

case "$ACTION" in
    start|stop|restart|status) ;;
    *) usage ;;
esac

case "$MODE" in
    http|ssl|tls|all) ;;
    *) usage ;;
esac

if [[ $# -ge 2 ]]; then
    shift 2
elif [[ $# -eq 1 ]]; then
    shift
fi

RESULT=0

if [[ "$MODE" == "all" ]]; then
    for protocol in http ssl tls; do
        "$ACTION" "$protocol" "$@" || RESULT=1
    done
else
    "$ACTION" "$MODE" "$@" || RESULT=1
fi

exit "$RESULT"
