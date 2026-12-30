"""Parallelization-consumer checks.

Runs a simple optimization under each consumer via the example simple-optimizer
(GSimpleOptimizer). The consumer is selected with ``-c``:
  threads   -> GStdThreadConsumerT (multithreaded; the local default)
  websocket -> GWebsocketConsumerT: a server and two clients on localhost, started
           by scripts/startLocalJobs.sh
  mqtt  -> GMqttConsumerT: the same, through a mosquitto broker the check starts
There is no serial consumer any more (one consumer per process; threads is the
local one), so there is no serial check either. The StdThread consumer's thread
count is taken from the JSON config, not a CLI flag, so the threaded check
simply runs the threads consumer to completion.

The MPI consumer is exercised via the example mpi-consumer (GMPIConsumer), launched with
``mpirun`` (rank 0 = server/broker, ranks 1..n = clients) to completion.
"""

from __future__ import annotations

import time

from ..model import CheckResult, Tier
from ..runner import GUEST_BUILD, GUEST_SRC, JobContext

# The example simple-optimizer is the canonical simple optimizer; built under libs/geneva/examples
# (post-Lager-A per-library layout). It writes/reads ./config/GOptimizer.json relative
# to the CWD, so run it from its own build directory where config/ is installed.
_SIMPLE_DIR = "libs/geneva/examples/01-getting-started/simple-optimizer"
_SIMPLE = "./GSimpleOptimizer"

# The example mpi-consumer drives the GMPIConsumerT directly via mpirun (rank 0 = server,
# ranks 1..n = clients); it reads ./config/*.json relative to its build dir.
_MPI_DIR = "libs/geneva/examples/04-mpi/mpi-consumer"
_MPI = "./GMPIConsumer"


def threaded(ctx: JobContext) -> list[CheckResult]:
    """Run with the multithreaded StdThread consumer (threads) to completion."""
    tier = Tier.SHORT
    if not ctx.job.spec.build_examples:
        return [ctx.skipped("consumer/threaded", tier, "examples not built")]
    if not ctx.should_run(tier):
        return [ctx.skipped("consumer/threaded", tier, "skipped")]
    started = time.monotonic()
    res = ctx.exec_in_guest(
        ["bash", "-lc", f"cd {GUEST_BUILD}/{_SIMPLE_DIR} && {_SIMPLE} -c threads"],
        workdir=GUEST_BUILD, timeout=900,
    )
    return [ctx.record("consumer/threaded", tier, res, started=started)]


# A networked run: three iterations of the EA, minimizing; the server waits for both clients
# before it produces anything, so that each of them gets work.
_SHORT_RUN = '{ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } }'
_MINIMIZE = '{ "max_mode": { "value": "MINIMIZE" } }'
_N_CLIENTS = 2


def _server_and_clients(ctx: JobContext, check: str, consumer: str, port: int,
                        prepare: str = "") -> CheckResult:
    """Runs the simple optimizer as a server and two clients through scripts/startLocalJobs.sh.

    PASS needs the server to end with 0 after at least one iteration, and every client to report
    that it processed at least one item. ``prepare`` is shell run first in the run directory
    (for MQTT: starting the broker).
    """
    started = time.monotonic()
    script = (
        "set -e\n"
        f"d=$(mktemp -d {GUEST_BUILD}/consumer-{consumer}-XXXXXX)\n"
        'cd "$d" && mkdir config\n'
        f"echo '{_MINIMIZE}' > config/GFunctionIndividual.json\n"
        f"echo '{_SHORT_RUN}' > short.json\n"
        f"{prepare}"
        "rc=0\n"
        f"GEM_RUN_TIMEOUT=120 {GUEST_SRC}/scripts/startLocalJobs.sh "
        f"{GUEST_BUILD}/{_SIMPLE_DIR}/{_SIMPLE} {_N_CLIENTS} {port} {consumer} "
        f'-- -a "ea(settings=$d/short.json)" --wait_for_clients={_N_CLIENTS} || rc=$?\n'
        "tail -20 output/output_server\n"
        '[ "$rc" = 0 ] || { echo "the server ended with $rc"; exit 1; }\n'
        "n=$(sed -n '/^Starting an optimization run/,/^End of optimization reached/p' output/output_server "
        "| grep -cE '^[0-9]+: \\(?[-+.0-9einf]+' || true)\n"
        '[ "$n" -ge 1 ] || { echo "the server reported no iteration"; exit 1; }\n'
        f"for i in $(seq 1 {_N_CLIENTS}); do\n"
        "  p=$(sed -n 's/.*Processed \\([0-9]*\\) items in total.*/\\1/p' "
        '"output/output_client_$i" | tail -1)\n'
        '  [ "${p:-0}" -gt 0 ] || { echo "client $i processed no item"; '
        'tail -20 "output/output_client_$i"; exit 1; }\n'
        '  echo "client $i processed $p items"\n'
        "done\n"
    )
    res = ctx.exec_in_guest(["bash", "-lc", script], workdir=GUEST_BUILD, timeout=300)
    return ctx.record(check, Tier.SHORT, res, started=started)


def websocket(ctx: JobContext) -> CheckResult:
    """A server and two clients of GWebsocketConsumerT (websocket) on localhost run to the end."""
    if not ctx.job.spec.build_examples:
        return ctx.skipped("consumer/websocket", Tier.SHORT, "examples not built")
    return _server_and_clients(ctx, "consumer/websocket", "websocket", 10517)


# A broker of the check's own, configured as INSTALL describes ("The broker of the MQTT consumer"),
# on a port of its own inside the container. Its configuration lies in /etc/mosquitto: where an
# AppArmor profile confines mosquitto, as on an Ubuntu host (it applies inside the container too),
# mosquitto reads one only from there (INSTALL). The same profile refuses signals from the check's
# shell, so the broker is not ended by it: it ends with the container (podman run --rm), when the
# check's shell, the container's first process, ends.
_MQTT_PORT = 18830
_START_BROKER = (
    f"printf 'listener {_MQTT_PORT} 127.0.0.1\\nallow_anonymous true\\nset_tcp_nodelay true\\n"
    "max_connections -1\\npersistence false\\n' > /etc/mosquitto/geneva-check.conf\n"
    "mosquitto -c /etc/mosquitto/geneva-check.conf > mosquitto.log 2>&1 &\n"
    f"for i in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/{_MQTT_PORT}) 2>/dev/null && break; "
    "sleep 0.1; done\n"
    f"(exec 3<>/dev/tcp/127.0.0.1/{_MQTT_PORT}) 2>/dev/null "
    '|| { echo "the broker did not start"; cat mosquitto.log; exit 1; }\n'
)


def mqtt(ctx: JobContext) -> CheckResult:
    """A server and two clients of GMqttConsumerT on localhost, through a mosquitto of the check's
    own, run to the end."""
    if not ctx.job.spec.build_examples:
        return ctx.skipped("consumer/mqtt", Tier.SHORT, "examples not built")
    return _server_and_clients(ctx, "consumer/mqtt", "mqtt", _MQTT_PORT, prepare=_START_BROKER)


def mpi(ctx: JobContext) -> CheckResult:
    """GMPIConsumerT via the example mpi-consumer, launched with mpirun (only when MPI built).

    Runs one MPI process group to completion: rank 0 is the server/broker, the
    other ranks are clients. ``-np 3`` => 1 server + 2 clients. Flags needed in
    the build container: ``--allow-run-as-root`` (the container runs as root) and
    ``--oversubscribe`` (a build container advertises fewer slots than ranks).
    """
    tier = Tier.LONG
    if not ctx.job.spec.with_mpi:
        return ctx.skipped("consumer/mpi", tier, "MPI not enabled in this build")
    if not ctx.should_run(tier):
        return ctx.skipped("consumer/mpi", tier, "LONG tier skipped in --quick")
    started = time.monotonic()
    cmd = (f"cd {GUEST_BUILD}/{_MPI_DIR} && "
           f"mpirun --allow-run-as-root --oversubscribe -np 3 {_MPI}")
    res = ctx.exec_in_guest(["bash", "-lc", cmd], workdir=GUEST_BUILD, timeout=900)
    return ctx.record("consumer/mpi", tier, res, started=started)
