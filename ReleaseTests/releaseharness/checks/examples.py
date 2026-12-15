"""Example checks.

The simple optimizer runs with its defaults; the CUDA example runs on the GPU
in the cells that build CUDA. The networked run of an example is the websocket
check of checks/consumers.py.
"""

from __future__ import annotations

import time

from ..model import CheckResult, Status, Tier
from ..runner import GUEST_BUILD, JobContext

# Examples read/write ./config/GOptimizer.json relative to the CWD, so run each from
# its own build directory where the config/ folder is installed.
#
# NOTE: the project template is deliberately NOT built in-tree -- it ships as the
# canonical out-of-tree find_package(Geneva) project (see
# libs/geneva/project-template/README). The in-tree "run an example to completion"
# smoke therefore uses simple-optimizer, the canonical minimal in-tree
# optimizer (the project template's out-of-tree role belongs to the
# outoftree/project-template check).
_SIMPLE_DIR = "libs/geneva/examples/01-getting-started/simple-optimizer"
_SIMPLE = "./GSimpleOptimizer"
_GCUDA_DIR = "libs/geneva/examples/05-gpu/cuda-worker"
_GCUDA = "./GCUDAWorker"


def simple_optimizer(ctx: JobContext) -> CheckResult:
    """simple-optimizer builds (via gemfony-build-all) and runs to completion."""
    tier = Tier.SHORT
    if not ctx.job.spec.build_examples:
        return ctx.skipped("example/simple-optimizer", tier, "examples not built")
    if not ctx.should_run(tier):
        return ctx.skipped("example/simple-optimizer", tier, "skipped")
    started = time.monotonic()
    res = ctx.exec_in_guest(
        ["bash", "-lc", f"cd {GUEST_BUILD}/{_SIMPLE_DIR} && {_SIMPLE}"],
        workdir=GUEST_BUILD, timeout=900)
    return ctx.record("example/simple-optimizer", tier, res, started=started)


def gpu_visible(ctx: JobContext) -> CheckResult:
    """``nvidia-smi -L`` in the cell's container lists a GPU.

    Runs first in a CUDA cell. When no GPU is visible (none on the host, no CDI device spec, a
    driver that does not answer) the cell is refused: this check is reported as skipped with the
    reason, and nothing else of the cell runs, so a CUDA cell never passes without a GPU.
    """
    started = time.monotonic()
    res = ctx.exec_in_guest(["bash", "-lc", "nvidia-smi -L"], workdir=GUEST_BUILD, timeout=60)
    result = ctx.record("cuda/gpu-visible", Tier.SHORT, res, started=started)
    if ctx.dry_run:
        return result
    if result.status is Status.PASS and "GPU" in res.stdout:
        result.message = res.stdout.strip().splitlines()[0]
        return result
    answer = (res.stderr or res.stdout).strip().splitlines()
    result.status = Status.SKIP
    result.message = ("refused: no GPU is visible to the container"
                      f" ({answer[-1] if answer else f'nvidia-smi exit {res.returncode}'});"
                      " the CUDA cell needs one (README, GPU / CUDA passthrough)")
    return result


def cuda(ctx: JobContext) -> CheckResult:
    """The CUDA example cuda-worker evaluates on the GPU (--consumer batch) for two EA iterations."""
    tier = Tier.SHORT
    if not ctx.job.spec.with_cuda:
        return ctx.skipped("example/cuda", tier, "CUDA not built in this cell")
    started = time.monotonic()
    res = ctx.exec_in_guest(
        ["bash", "-lc", f"cd {GUEST_BUILD}/{_GCUDA_DIR} && {_GCUDA} --module ./libGImageIndividual.so "
                        '--consumer batch -a "ea(settings=$PWD/test-settings/ea-2-iterations.json)"'],
        workdir=GUEST_BUILD, timeout=1800)
    return ctx.record("example/cuda", tier, res, started=started)
