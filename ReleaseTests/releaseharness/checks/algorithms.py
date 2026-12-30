"""Optimization-algorithm checks.

Runs every algorithm the program offers once, short and minimizing, on the simple-optimizer
example: the mnemonics are read from the program's ``--help`` (the listing of the algorithms
the library registered), so an algorithm added to the library is run without a change here.
Further checks regenerate the default configuration files and restore an EA checkpoint.
"""

from __future__ import annotations

import time

from ..model import CheckResult, Status, Tier
from ..runner import GUEST_BUILD, GUEST_SRC, JobContext

# Run from the example's own build dir so it finds/creates ./config/GOptimizer.json.
_SIMPLE_DIR = "libs/geneva/examples/01-getting-started/simple-optimizer"
_SIMPLE = "./GSimpleOptimizer"

# Prints "mnemonic: <m>" for every algorithm of the program's --help, through the parser the
# ctest entries use (CMakeModules/GemAlgorithmMnemonics.cmake), so the listing is read one way.
_LIST_MNEMONICS = (
    "set -e\n"
    "script=$(mktemp --suffix=.cmake)\n"
    f"printf '%s\\n' 'include({GUEST_SRC}/CMakeModules/GemAlgorithmMnemonics.cmake)' "
    "'gem_algorithm_mnemonics(${PROGRAM} offered)' "
    "'foreach(m IN LISTS offered)' 'message(NOTICE \"mnemonic: ${m}\")' 'endforeach()' "
    '> "$script"\n'
    f'cmake -DPROGRAM={GUEST_BUILD}/{_SIMPLE_DIR}/{_SIMPLE} -P "$script"\n'
)

# A short run, as every development run: three iterations whatever the stall, minimizing.
_SHORT_RUN = '{ "max_iterations": { "value": 3 }, "max_stall_iterations": { "value": 0 } }'
_MINIMIZE = '{ "max_mode": { "value": "MINIMIZE" } }'


def _run_one(ctx: JobContext, mnemonic: str) -> CheckResult:
    """Runs one algorithm alone in a directory of its own; PASS needs exit 0 and an iteration."""
    started = time.monotonic()
    script = (
        "set -e\n"
        f"d=$(mktemp -d {GUEST_BUILD}/algorithm-{mnemonic}-XXXXXX)\n"
        'cd "$d" && mkdir config\n'
        f"echo '{_MINIMIZE}' > config/GFunctionIndividual.json\n"
        f"echo '{_SHORT_RUN}' > short.json\n"
        f'{GUEST_BUILD}/{_SIMPLE_DIR}/{_SIMPLE} -c threads -a "{mnemonic}(settings=$d/short.json)" > run.log 2>&1 '
        '|| { tail -20 run.log; exit 1; }\n'
        "n=$(sed -n '/^Starting an optimization run/,/^End of optimization reached/p' run.log "
        "| grep -cE '^[0-9]+: \\(?[-+.0-9einf]+' || true)\n"
        '[ "$n" -ge 1 ] || { echo "the run reported no iteration"; tail -20 run.log; exit 1; }\n'
        f'echo "{mnemonic}: $n iterations"\n'
    )
    res = ctx.exec_in_guest(["bash", "-lc", script], workdir=GUEST_BUILD, timeout=120)
    return ctx.record(f"algorithm/{mnemonic}", Tier.SHORT, res, started=started)


def run_all_algorithms(ctx: JobContext) -> list[CheckResult]:
    """Runs every algorithm the program lists once (``algorithm/<mnemonic>``).

    The listing itself is a check (``algorithm/list``): it fails when the program's help names
    no algorithm, so that an empty listing cannot pass as "every algorithm ran".
    """
    tier = Tier.SHORT
    if not ctx.job.spec.build_examples:
        return [ctx.skipped("algorithm/all", tier, "examples not built")]
    if not ctx.should_run(tier):
        return [ctx.skipped("algorithm/all", tier, "skipped")]
    started = time.monotonic()
    res = ctx.exec_in_guest(["bash", "-lc", _LIST_MNEMONICS], workdir=GUEST_BUILD, timeout=120)
    listing = ctx.record("algorithm/list", tier, res, started=started)
    if ctx.dry_run or listing.status is not Status.PASS:
        return [listing]
    mnemonics = [line.split("mnemonic: ", 1)[1].strip()
                 for line in (res.stdout + res.stderr).splitlines() if "mnemonic: " in line]
    if not mnemonics:
        listing.status = Status.FAIL
        listing.message = "the program's --help lists no algorithm"
        return [listing]
    listing.message = f"{len(mnemonics)} algorithms: {', '.join(mnemonics)}"
    return [listing] + [_run_one(ctx, m) for m in mnemonics]


def goptimizer_config_roundtrip(ctx: JobContext) -> CheckResult:
    """Wipe config, let Geneva regenerate defaults, then re-run consuming them.

    GParserBuilder writes a default configuration file when one is missing
    (GParserBuilder::parseConfigFile() in libs/common/src/GParserBuilder.cpp). The round-trip is therefore:
    delete the example's config/ directory, run once (which triggers default
    generation and an immediate optimization run on those defaults), confirm
    the expected JSON files were written, run a second time (which now consumes
    the just-written defaults). Both runs must exit 0.
    """
    tier = Tier.SHORT
    if not ctx.job.spec.build_examples:
        return ctx.skipped("algorithm/goptimizer-config-roundtrip", tier, "examples not built")
    if not ctx.should_run(tier):
        return ctx.skipped("algorithm/goptimizer-config-roundtrip", tier, "skipped")
    started = time.monotonic()
    script = (
        "set -e\n"
        f"cd {GUEST_BUILD}/{_SIMPLE_DIR}\n"
        # Keep the config/ DIRECTORY -- GParserBuilder writes default *files* when
        # they are missing but does not create the directory itself.
        "mkdir -p config && rm -f config/*.json\n"
        # First run: defaults missing -> GParserBuilder regenerates them, then
        # the optimization runs on those just-written values.
        f"{_SIMPLE} >/tmp/cfg_run1.log 2>&1\n"
        'test -s config/GOptimizer.json '
        '|| { echo "GOptimizer.json was not regenerated"; head -20 /tmp/cfg_run1.log; exit 1; }\n'
        'echo "regenerated configs:"; ls config/ | sed "s/^/  /"\n'
        # Second run: consumes the freshly-written defaults (round-trip).
        f"{_SIMPLE} >/tmp/cfg_run2.log 2>&1\n"
        'echo "config round-trip OK (both runs completed against regenerated defaults)"\n'
    )
    res = ctx.exec_in_guest(["bash", "-lc", script],
                            workdir=GUEST_BUILD, timeout=900)
    return ctx.record("algorithm/goptimizer-config-roundtrip", tier, res, started=started)


def checkpoint_identity(ctx: JobContext) -> CheckResult:
    """Save a checkpoint mid-run, restore via `GOptimizer -f`, confirm it continues.

    With the default config Geneva's checkpoint_interval is 0 (never). The check
    therefore: (1) lets the example regenerate its default config, (2) flips
    checkpoint/interval to 1 in the EA config so a checkpoint is written every iteration,
    (3) runs the example so checkpoint files accumulate under ./checkpoints/, (4)
    picks the most recent one, (5) re-runs with ``-f <checkpoint file>`` which makes GOptimizer
    load that checkpoint before the run (GOptimizer::validateCheckpointFitsFirstAlgorithm() in
    libs/geneva/src/GOptimizer.cpp refuses one that the first algorithm did not write, and the
    program then ends with an error). PASS requires both runs to exit 0 and the restore-side
    run not to report that the checkpoint does not fit -- i.e. the serialised state actually
    round-tripped through save/load.
    """
    tier = Tier.SHORT
    if not ctx.job.spec.build_examples:
        return ctx.skipped("algorithm/checkpoint-identity", tier, "examples not built")
    if not ctx.should_run(tier):
        return ctx.skipped("algorithm/checkpoint-identity", tier, "skipped")
    started = time.monotonic()
    script = (
        "set -e\n"
        f"cd {GUEST_BUILD}/{_SIMPLE_DIR}\n"
        # Keep config/ DIRECTORY (GParserBuilder only writes files, not the dir).
        "mkdir -p config && rm -f config/*.json && rm -rf checkpoints\n"
        # Run once to regenerate the default config files.
        f"{_SIMPLE} >/dev/null 2>&1\n"
        # Flip checkpoint/interval inside its block from 0 to 1 (a JSON number) so the
        # algorithm writes a checkpoint every iteration. awk is portable and
        # scoped to the block, so it cannot accidentally touch other "value":
        # "0" entries elsewhere in the JSON.
        "awk 'BEGIN{in_cp=0} "
        '/\"interval\"/{in_cp=1} '
        'in_cp && /\"value\"/{sub(/: *0/, ": 1"); in_cp=0} '
        "{print}' config/GEvolutionaryAlgorithm.json > config/_cp.json && "
        "mv config/_cp.json config/GEvolutionaryAlgorithm.json\n"
        'grep -A8 \\"interval\\" config/GEvolutionaryAlgorithm.json | grep value\n'
        # Save-side run: writes checkpoints to ./checkpoints/.
        "rm -rf checkpoints\n"
        f"{_SIMPLE} >/tmp/cp_save.log 2>&1\n"
        "cps=$(ls -1t checkpoints/ 2>/dev/null | head -1)\n"
        '[ -n "$cps" ] || { echo "no checkpoint files written"; '
        'ls -la checkpoints/ 2>&1; tail -20 /tmp/cp_save.log; exit 1; }\n'
        'echo "saved checkpoint: $cps"\n'
        # Restore-side run: GOptimizer loads the checkpoint via -f before the run.
        f"{_SIMPLE} -f \"checkpoints/$cps\" >/tmp/cp_restore.log 2>&1\n"
        # Reject "does not fit" -- that means the checkpoint failed to round-trip.
        'if grep -q "does not" /tmp/cp_restore.log; then\n'
        '  echo "CHECKPOINT RESTORE REJECTED:"; tail -20 /tmp/cp_restore.log; exit 1\n'
        "fi\n"
        'echo "checkpoint save/restore OK (--checkpoint accepted, restored run completed)"\n'
    )
    res = ctx.exec_in_guest(["bash", "-lc", script],
                            workdir=GUEST_BUILD, timeout=1200)
    return ctx.record("algorithm/checkpoint-identity", tier, res, started=started)
