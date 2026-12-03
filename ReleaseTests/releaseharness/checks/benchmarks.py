"""Benchmark start checks.

The benchmarks are the XL ctest entries labelled ``benchmark``: runs of many minutes that the
ctest check leaves out. Each is started once as its ctest entry starts it -- command, working
directory and environment read from the build's test list (``ctest --show-only=json-v1``), so
that no benchmark's arguments are kept here a second time -- under a time limit. An entry that
ends with success, or is stopped by the time limit, has started (PASS); any other end is a FAIL.
As in ctest, an entry is not started when the entry that sets up its fixture did not end with
success: a reference run stopped by the time limit has written no reference for its reader.
"""

from __future__ import annotations

import json
import shlex
import time

from ..model import CheckResult, Status, Tier
from ..runner import GUEST_BUILD, JobContext

# Per-entry wall-clock limit (seconds): enough to prove a healthy start.
_LIMIT_S = 60
# The exit codes of timeout(1) when the limit stopped the command: 124 when the command ended on the
# interrupt, 128 + 9 when it was still running after the grace period and was killed.
_STOPPED_BY_LIMIT = (124, 137)


def benchmark_entries(test_list: str) -> list[tuple[str, dict, list[str]]]:
    """(name, properties, command) of the XL entries labelled ``benchmark`` of a
    ``ctest --show-only=json-v1`` listing, in ctest's order."""
    entries = []
    for test in json.loads(test_list)["tests"]:
        props = {p["name"]: p["value"] for p in test.get("properties", [])}
        if {"benchmark", "XL"} <= set(props.get("LABELS", [])) and test.get("command"):
            entries.append((test["name"], props, test["command"]))
    return entries


def start_script(props: dict, command: list[str]) -> str:
    """The shell command that starts an entry as ctest does, stopped after _LIMIT_S."""
    env = ["env", *props["ENVIRONMENT"]] if props.get("ENVIRONMENT") else []
    argv = ["timeout", "-k", "5", "-s", "INT", f"{_LIMIT_S}s", *env, *command]
    return (f"cd {shlex.quote(props.get('WORKING_DIRECTORY', GUEST_BUILD))} && "
            f"{shlex.join(argv)} </dev/null")


def smoke_start(ctx: JobContext) -> list[CheckResult]:
    """Starts every benchmark once as its ctest entry does (``benchmark/<entry>``); the listing
    (``benchmark/list``) fails when the build registers none."""
    tier = Tier.SHORT
    if not ctx.job.spec.build_benchmarks:
        return [ctx.skipped("benchmark/smoke-start", tier, "benchmarks not built")]
    if not ctx.should_run(tier):
        return [ctx.skipped("benchmark/smoke-start", tier, "skipped")]
    started = time.monotonic()
    res = ctx.exec_in_guest(["bash", "-lc", "ctest -L benchmark --show-only=json-v1"],
                            workdir=GUEST_BUILD, timeout=120)
    listing = ctx.record("benchmark/list", tier, res, started=started)
    if ctx.dry_run or listing.status is not Status.PASS:
        return [listing]
    entries = benchmark_entries(res.stdout)
    if not entries:
        listing.status, listing.message = Status.FAIL, "the build registers no XL benchmark entry"
        return [listing]
    listing.message = f"{len(entries)} entries: {', '.join(name for name, _, _ in entries)}"

    results = [listing]
    not_set_up: dict[str, str] = {}  # fixture -> the entry that did not set it up
    for name, props, command in entries:
        missing = [f for f in props.get("FIXTURES_REQUIRED", []) if f in not_set_up]
        if missing:
            results.append(ctx.skipped(f"benchmark/{name}", tier,
                                       f"not started: {not_set_up[missing[0]]}, which sets up "
                                       f"its fixture {missing[0]}, did not run to the end"))
            not_set_up.update(dict.fromkeys(props.get("FIXTURES_SETUP", []), name))
            continue
        t0 = time.monotonic()
        run = ctx.exec_in_guest(["bash", "-lc", start_script(props, command)],
                                workdir=GUEST_BUILD, timeout=_LIMIT_S + 60)
        result = ctx.record(f"benchmark/{name}", tier, run, started=t0)
        if run.returncode == 0:
            result.message = "ran to the end"
        elif run.returncode in _STOPPED_BY_LIMIT:
            result.status = Status.PASS
            result.message = f"started, stopped by the time limit of {_LIMIT_S} s"
        if run.returncode != 0:
            not_set_up.update(dict.fromkeys(props.get("FIXTURES_SETUP", []), name))
        results.append(result)
    return results
