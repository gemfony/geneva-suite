#!/usr/bin/env bash


################################################################################
#
# This file is part of the Geneva library collection. The following license
# applies to this file:
#
# ------------------------------------------------------------------------------
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#    http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
# ------------------------------------------------------------------------------
#
# Note that other files in the Geneva library collection may use a different
# license. Please see the licensing information in each file.
#
################################################################################
#
# See the NOTICE file in the top-level directory of the Geneva library
# collection for a list of contributors and copyright information.
#
# Runs a program on courtier's launcher with a networked consumer as one server and its clients,
# each a process of its own, on this host (the ctest entries of grid_minimum):
#
#   runServerAndClients.sh <program> <consumer> <clients> <broker-dir|-> [options...]
#
# consumer    websocket: the server listens on a port drawn from 30000-32767, and on another one
#             if that is taken (up to five); mqtt: server and
#             clients meet on the broker whose port <broker-dir>/port names (the tests' broker,
#             tests/mqttTestBroker.sh), under a topic prefix of this run's own
# options     go to the server and to every client
#
# The server waits for its clients before it submits anything (the launcher's --wait_for_clients
# <clients>, at most 60 s): a client that came after the server had finished would wait for it
# forever. The clients are started once the server waits for them -- on that line of its output,
# not after a fixed pause.
# LAST_CLIENT_DELAY  (environment) seconds the last client is started after the others (default 0)
# CLIENT_SIGNAL      (environment) a signal (USR1 or HUP) sent to the first client once the
#                    server has all its clients, as a batch system warns a job before it ends it.
#                    The client halts and ends; the run must still be going when the signal
#                    arrives, and must end as without it (another client finishes it).
# WEBSOCKET_PORT     (environment) the port of the first websocket server instead of a drawn one
# CLIENT_LOGS        (environment) if set, the clients' output is shown at the end as well
# SERVER_SIGNAL      (environment) a signal sent to the server while it waits for its clients,
#                    none of which is started then: the server must end with 0 within 10 s, and
#                    its consumer's end-of-run report must be recorded (a header and one row in
#                    SERVER_REPORT, default records/courtier.csv).
#
# The server must end with 0 within 120 s, the clients within 30 s after it. The script starts
# in, and its programs write into, the current directory (the server's output: server.log, shown
# at the end; client i's: client<i>.log).

set -u
program=$1; consumer=$2; clients=$3; broker_dir=$4; shift 4

# The address of the server: a websocket port is drawn at random, so another program on the host
# may hold it; the server is then started again on another one
choose_address() {
    local port=$((30000 + RANDOM % 2768))
    ((attempt == 0)) && port=${WEBSOCKET_PORT:-$port}
    case $consumer in
        websocket) where=(--websocket_ip 127.0.0.1 --websocket_port "$port") ;;
        mqtt)  where=(--mqtt_ip 127.0.0.1 --mqtt_port "$(cat "$broker_dir/port")"
                      --mqtt_topic_prefix "gridmin$$-$RANDOM") ;;
        *)     echo "runServerAndClients.sh: no networked consumer: $consumer"; exit 2 ;;
    esac
}

for ((attempt = 0; attempt < 5; attempt++)); do
    choose_address
    # Emptied here, not by the redirection below: that one runs in the background, and the loop
    # could read the line it waits for from the server.log of an earlier run before it (a ctest
    # directory is reused), and signal a server that has not yet started
    : > server.log
    timeout 120 "$program" --consumer "$consumer" "${where[@]}" --wait_for_clients "$clients" \
        --client_wait_limit 60 "$@" >> server.log 2>&1 &
    server=$!
    for ((t = 0; t < 300; t++)); do
        grep -q '^Waiting for [0-9]* clients' server.log 2> /dev/null && break
        kill -0 "$server" 2> /dev/null || break
        sleep 0.1
    done
    # Started again only when it ended because its port was taken
    if kill -0 "$server" 2> /dev/null || ! grep -q 'Address already in use' server.log; then
        break
    fi
    wait "$server"
    echo "port taken, the server is started on another one:"; cat server.log
done
if [ -n "${SERVER_SIGNAL:-}" ]; then
    # The program, not the timeout that runs it; it is reaped by timeout, so kill -0 sees its end
    program_pid=$(pgrep -P "$server")
    kill -"$SERVER_SIGNAL" "$program_pid"
    for ((t = 0; t < 100; t++)); do kill -0 "$program_pid" 2> /dev/null || break; sleep 0.1; done
    kill -KILL "$program_pid" 2> /dev/null && echo "the server did not end within 10 s"
    wait "$server"; server_exit=$?
    cat server.log; echo "server exit $server_exit"
    # A stopped server still records its consumer's end-of-run report (into --record_dir, if given)
    report=${SERVER_REPORT:-records/courtier.csv}
    report_ok=0
    if [ "$(wc -l < "$report" 2> /dev/null)" = 2 ] && grep -q "^$consumer," "$report"; then
        report_ok=1; echo "end-of-run report:"; cat "$report"
    else
        echo "no end-of-run report in $report"
    fi
    [ "$server_exit" = 0 ] && [ "$report_ok" = 1 ]; exit
fi
client_pids=()
for ((i = 0; i < clients; i++)); do
    if ((i == clients - 1)); then sleep "${LAST_CLIENT_DELAY:-0}"; fi
    timeout 150 "$program" --consumer "$consumer" --client "${where[@]}" "$@" > "client$i.log" 2>&1 &
    client_pids+=($!)
done
signal_failed=0
if [ -n "${CLIENT_SIGNAL:-}" ]; then
    # The signal must come during the run: once the client is connected, while the server runs
    connected=0
    for ((t = 0; t < 300; t++)); do
        if grep -q '^Waiting for clients: [0-9]* of [0-9]* clients connected' server.log; then
            connected=1; break
        fi
        sleep 0.02
    done
    if ((connected == 0)); then
        signal_failed=1; echo "no client connected within 6 s: SIG$CLIENT_SIGNAL was not sent"
    # The client itself, not the timeout that runs it
    elif kill -"$CLIENT_SIGNAL" "$(pgrep -P "${client_pids[0]}")" && kill -0 "$server"; then
        echo "SIG$CLIENT_SIGNAL sent to a client during the run"
    else
        signal_failed=1; echo "SIG$CLIENT_SIGNAL could not be sent to a client during the run"
    fi
fi

wait "$server"; server_exit=$?
cat server.log
failed=0
for pid in "${client_pids[@]}"; do
    # A client ends when its server has gone; give it 30 s
    for ((t = 0; t < 30 && $(kill -0 "$pid" 2> /dev/null; echo $?) == 0; t++)); do sleep 1; done
    if kill -0 "$pid" 2> /dev/null; then kill "$pid"; failed=1; echo "a client did not end"; fi
    wait "$pid" || failed=1
done
if [ -n "${CLIENT_LOGS:-}" ]; then
    for ((i = 0; i < clients; i++)); do echo "client$i.log:"; cat "client$i.log"; done
fi
echo "server exit $server_exit, clients $([ $failed = 0 ] && echo ok || echo failed)"
[ "$server_exit" = 0 ] && [ "$failed" = 0 ] && [ "$signal_failed" = 0 ]
