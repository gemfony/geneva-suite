"""Tests of release checks whose verdict depends on what the guest answers (releaseharness.checks).

A fake backend stands in for the container: it answers each command from a list of canned
results, so a check's reading of the answers is tested without a container or a build. Run with
``python3 -B -m unittest discover -s ReleaseTests/tests``.
"""

from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from releaseharness.backends.base import CommandResult  # noqa: E402
from releaseharness import config, matrix, orchestrator  # noqa: E402
from releaseharness.checks import algorithms, benchmarks, consumers, ctest, outoftree  # noqa: E402
from releaseharness.model import BuildSpec, BuildType, Compiler, GuestOS, Job, Status  # noqa: E402
from releaseharness.runner import JobContext, git_mounts  # noqa: E402


class FakeBackend:
    """Answers the n-th command with the n-th of @p answers (exit code, stdout) and keeps the
    commands it was given."""

    name = "fake"

    def __init__(self, answers: list[tuple[int, str]]) -> None:
        self.answers = list(answers)
        self.commands: list[list[str]] = []

    def run(self, guest, spec, argv, *, mounts, workdir, use_gpu=False, timeout=None):
        self.commands.append(argv)
        code, out = self.answers.pop(0)
        return CommandResult(argv=argv, returncode=code, stdout=out, stderr="")


def context(backend: FakeBackend, logs: Path, spec: BuildSpec | None = None) -> JobContext:
    job = Job(guest=GuestOS("guest", "image"),
              spec=spec or BuildSpec(build_type=BuildType.DEBUG, compiler=Compiler.GCC))
    return JobContext(job=job, backend=backend, source_dir=logs, builds_dir=logs,
                      logs_dir=logs, quick=True, dry_run=False)


class AlgorithmsFromTheProgram(unittest.TestCase):
    """Every algorithm the program lists is run once; an empty listing fails."""

    def setUp(self) -> None:
        self._dir = tempfile.TemporaryDirectory(prefix="geneva-harness-checks-")
        self.logs = Path(self._dir.name)

    def tearDown(self) -> None:
        self._dir.cleanup()

    def test_each_listed_algorithm_is_run_once(self) -> None:
        backend = FakeBackend([(0, "mnemonic: ea\nmnemonic: nm\nmnemonic: spso2011\n"),
                               (0, ""), (0, ""), (0, "")])
        results = algorithms.run_all_algorithms(context(backend, self.logs))
        self.assertEqual([r.check for r in results],
                         ["algorithm/list", "algorithm/ea", "algorithm/nm", "algorithm/spso2011"])
        self.assertTrue(all(r.status is Status.PASS for r in results))
        # The program takes an algorithm's settings file only by its name (settings=<file>)
        self.assertIn('-a "nm(settings=', backend.commands[2][-1])

    def test_an_empty_listing_fails(self) -> None:
        results = algorithms.run_all_algorithms(context(FakeBackend([(0, "")]), self.logs))
        self.assertEqual(len(results), 1)
        self.assertIs(results[0].status, Status.FAIL)

    def test_a_failing_algorithm_fails_only_its_own_check(self) -> None:
        backend = FakeBackend([(0, "mnemonic: ea\nmnemonic: nm\n"), (1, "no iteration"), (0, "")])
        results = algorithms.run_all_algorithms(context(backend, self.logs))
        self.assertEqual([r.status for r in results], [Status.PASS, Status.FAIL, Status.PASS])


class StandardTestsCount(unittest.TestCase):
    """The standard tests pass only when Catch2 says that assertions ran, in either summary form."""

    def verdict(self, output: str, code: int = 0):
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            return ctest.run_standard_tests(context(FakeBackend([(code, output)]), Path(name)))

    def test_all_passed_form(self) -> None:
        result = self.verdict("All tests passed (5 assertions in 1 test case)\n")
        self.assertIs(result.status, Status.PASS)
        self.assertIn("5 assertions", result.message)

    def test_failed_as_expected_form(self) -> None:
        result = self.verdict("test cases:     603 |     599 passed | 4 failed as expected\n"
                              "assertions: 1002682 | 1002676 passed | 6 failed as expected\n")
        self.assertIs(result.status, Status.PASS)
        self.assertIn("1002682 assertions", result.message)

    def test_nothing_ran(self) -> None:
        self.assertIs(self.verdict("No tests ran\n").status, Status.FAIL)


class SkippedTestsAreNamed(unittest.TestCase):
    """ctest counts a test that skipped itself as passed; the report names it."""

    def message(self, output: str) -> str:
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            result = ctest.run_ctest(context(FakeBackend([(0, output)]), Path(name)))
        self.assertIs(result.status, Status.PASS)
        return result.message

    def test_skipped_tests_are_named(self) -> None:
        self.assertEqual(
            self.message("100% tests passed, 0 tests failed out of 9\n\n"
                         "The following tests did not run:\n"
                         "\t  3 - Locale_c-locale (Skipped)\n\t  7 - Gpu (Skipped)\n"),
            "9/9 passed, 2 of them skipped: Locale_c-locale, Gpu")

    def test_without_skipped_tests_only_the_count_is_given(self) -> None:
        self.assertEqual(self.message("100% tests passed, 0 tests failed out of 9\n"), "9/9 passed")


class ReleaseMatrix(unittest.TestCase):
    """The full matrix covers what a release must have tested."""

    def test_full_matrix_covers_compilers_build_types_mpi_and_cuda(self) -> None:
        cfg = config.load(Path(__file__).resolve().parent.parent / "config.yaml")
        cells = {(j.spec.compiler.value, j.spec.build_type.value, j.label, j.spec.with_mpi,
                  j.spec.with_cuda) for j in matrix.expand(cfg, full=True)}
        for compiler in ("gcc", "clang"):
            for build_type in ("Debug", "Release"):
                self.assertIn((compiler, build_type, "base", False, False), cells)
            self.assertIn((compiler, "Release", "full", True, False), cells)
            self.assertIn((compiler, "Release", "cuda", False, True), cells)

    def test_quick_matrix_has_no_mpi_and_no_cuda_cell(self) -> None:
        cfg = config.load(Path(__file__).resolve().parent.parent / "config.yaml")
        jobs = matrix.expand(cfg, full=False)
        self.assertTrue(jobs)
        self.assertFalse(any(j.spec.with_mpi or j.spec.with_cuda for j in jobs))

    def test_the_sanitize_cell_is_built_with_clang_only(self) -> None:
        """Guards against a gcc Sanitize cell, which fails on gcc's false report in Boost.Asio."""
        cfg = config.load(Path(__file__).resolve().parent.parent / "config.yaml")
        sanitize = [j.spec.compiler for j in matrix.expand(cfg, full=True)
                    if j.spec.build_type is BuildType.SANITIZE]
        self.assertEqual(sanitize, [Compiler.CLANG])
        only = matrix.expand(cfg, full=True, only_build_types={BuildType.SANITIZE})
        self.assertEqual([j.spec.compiler for j in only], [Compiler.CLANG])

    def test_a_filter_with_alternatives_splits_the_matrix(self) -> None:
        """The cells of a full run split between two hosts by label: none lost, none twice."""
        cfg = config.load(Path(__file__).resolve().parent.parent / "config.yaml")
        jobs = matrix.expand(cfg, full=True)
        rest = matrix.apply_filter(jobs, "label=base|minimal|full")
        gpu = matrix.apply_filter(jobs, "label=cuda")
        self.assertTrue(rest and gpu)
        self.assertFalse(any(j.spec.with_cuda for j in rest))
        self.assertEqual(sorted(j.slug for j in rest + gpu), sorted(j.slug for j in jobs))


class SanitizeCell(unittest.TestCase):
    """Every command of the Sanitize cell runs without ASLR and reads the tree's TSan suppressions."""

    def test_commands_read_the_suppressions_of_the_tree(self) -> None:
        backend = FakeBackend([(0, "All tests passed (1 assertion in 1 test case)\n")])
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            spec = BuildSpec(build_type=BuildType.SANITIZE, compiler=Compiler.CLANG)
            ctest.run_standard_tests(context(backend, Path(name), spec))
        argv = backend.commands[0]
        self.assertEqual(argv[:3], ["setarch", "-R", "env"])
        self.assertEqual(argv[3], "TSAN_OPTIONS=suppressions=/work/src/CMakeModules/TsanSuppressions.txt")
        source = Path(__file__).resolve().parents[2] / "CMakeModules" / "TsanSuppressions.txt"
        self.assertTrue(source.is_file())


def _entry(name: str, labels: list[str], **props) -> dict:
    """A test of a ``ctest --show-only=json-v1`` listing."""
    properties = [{"name": "LABELS", "value": labels},
                  {"name": "WORKING_DIRECTORY", "value": f"/work/build/{name}"}]
    properties += [{"name": key, "value": value} for key, value in props.items()]
    return {"name": name, "command": [f"/work/build/{name}/{name}", "--flag"],
            "properties": properties}


class BenchmarksAsCtestStartsThem(unittest.TestCase):
    """Every XL benchmark entry starts as its ctest entry does; the time limit counts as a start."""

    def setUp(self) -> None:
        self._dir = tempfile.TemporaryDirectory(prefix="geneva-harness-checks-")
        self.logs = Path(self._dir.name)
        self.spec = BuildSpec(build_type=BuildType.RELEASE, compiler=Compiler.GCC,
                              build_benchmarks=True)

    def tearDown(self) -> None:
        self._dir.cleanup()

    def run_check(self, tests: list[dict], answers: list[int]) -> tuple[list, FakeBackend]:
        listing = json.dumps({"kind": "ctestInfo", "tests": tests})
        backend = FakeBackend([(0, listing)] + [(code, "") for code in answers])
        return benchmarks.smoke_start(context(backend, self.logs, self.spec)), backend

    def test_only_xl_benchmark_entries_start_with_their_command_and_directory(self) -> None:
        results, backend = self.run_check(
            [_entry("Bench", ["XL", "benchmark"], ENVIRONMENT=["A=1"]),
             _entry("Short", ["S", "benchmark"]), _entry("Slow", ["XL", "geneva"])], [124])
        self.assertEqual([r.check for r in results], ["benchmark/list", "benchmark/Bench"])
        script = backend.commands[1][-1]
        self.assertIn("cd /work/build/Bench && timeout -k 5 -s INT 60s env A=1 "
                      "/work/build/Bench/Bench --flag", script)

    def test_an_end_by_the_time_limit_or_success_passes_and_any_other_fails(self) -> None:
        results, _ = self.run_check([_entry(n, ["XL", "benchmark"]) for n in "ABC"], [124, 0, 1])
        self.assertEqual([r.status for r in results[1:]], [Status.PASS, Status.PASS, Status.FAIL])

    def test_a_kill_after_the_grace_period_counts_as_stopped_by_the_limit(self) -> None:
        results, _ = self.run_check([_entry("A", ["XL", "benchmark"])], [137])
        self.assertIs(results[1].status, Status.PASS)

    def test_an_entry_whose_fixture_setup_was_stopped_is_not_started(self) -> None:
        results, backend = self.run_check(
            [_entry("Reference", ["XL", "benchmark"], FIXTURES_SETUP=["Line"]),
             _entry("Measure", ["XL", "benchmark"], FIXTURES_REQUIRED=["Line", "Elsewhere"])],
            [124])
        self.assertEqual(len(backend.commands), 2)
        self.assertIs(results[2].status, Status.SKIP)
        self.assertIn("Line", results[2].message)

    def test_a_completed_fixture_setup_lets_its_user_start(self) -> None:
        results, backend = self.run_check(
            [_entry("Reference", ["XL", "benchmark"], FIXTURES_SETUP=["Line"]),
             _entry("Measure", ["XL", "benchmark"], FIXTURES_REQUIRED=["Line"])], [0, 124])
        self.assertEqual(len(backend.commands), 3)
        self.assertIs(results[2].status, Status.PASS)

    def test_a_build_without_benchmark_entries_fails(self) -> None:
        results, _ = self.run_check([_entry("Short", ["S", "benchmark"])], [])
        self.assertEqual(len(results), 1)
        self.assertIs(results[0].status, Status.FAIL)


class CudaCell(unittest.TestCase):
    """A CUDA cell runs only where its container sees a GPU; otherwise it is refused, not passed."""

    def run_cell(self, answers: list[tuple[int, str]]):
        spec = BuildSpec(build_type=BuildType.RELEASE, compiler=Compiler.GCC, with_cuda=True)
        backend = FakeBackend(answers)
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            results = orchestrator._run_job(context(backend, Path(name), spec), _NullLog())
        return results, backend

    def test_without_a_gpu_the_cell_is_refused(self) -> None:
        results, backend = self.run_cell([(9, "NVIDIA-SMI has failed")])
        self.assertEqual(len(backend.commands), 1)
        self.assertEqual([r.check for r in results], ["cuda/gpu-visible"])
        self.assertIs(results[0].status, Status.SKIP)
        self.assertTrue(results[0].message.startswith("refused: no GPU is visible"))

    def test_with_a_gpu_the_build_follows(self) -> None:
        results, backend = self.run_cell([(0, "GPU 0: NVIDIA GeForce RTX 4090 (UUID: GPU-1)"),
                                          (1, "configure failed")])
        self.assertIs(results[0].status, Status.PASS)
        self.assertEqual(results[1].check, "build/configure")

    def test_cuda_cell_configures_the_gpu_features_on(self) -> None:
        text = BuildSpec(build_type=BuildType.RELEASE, compiler=Compiler.GCC,
                         with_cuda=True).gcfg_text()
        for line in ('BUILDCUDABACKEND="on"', 'USECUDARNG="on"', 'SKIPALLCUDA="0"'):
            self.assertIn(line, text)


class _NullLog:
    def warning(self, *args) -> None:
        pass


class NetworkedConsumers(unittest.TestCase):
    """The websocket and MQTT checks run a server and two clients through startLocalJobs.sh."""

    def test_mqtt_starts_its_broker_and_two_clients(self) -> None:
        backend = FakeBackend([(0, "")])
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            result = consumers.mqtt(context(backend, Path(name)))
        script = backend.commands[0][-1]
        self.assertIs(result.status, Status.PASS)
        self.assertIn("mosquitto -c", script)
        self.assertIn("startLocalJobs.sh", script)
        self.assertRegex(script, r"GSimpleOptimizer 2 18830 mqtt ")
        self.assertIn("--wait_for_clients=2", script)


class QuickstartAgainstTheInstallation(unittest.TestCase):
    """The project template is built whole against the installation and its own ctest is run; a failing
    or missing unit test fails the check."""

    def run_check(self, code: int):
        backend = FakeBackend([(code, "")])
        with tempfile.TemporaryDirectory(prefix="geneva-harness-checks-") as name:
            result = outoftree.build_against_install(context(backend, Path(name)))
        return result, backend.commands[0][-1]

    def test_the_whole_project_is_built_and_its_ctest_run(self) -> None:
        result, script = self.run_check(0)
        self.assertIs(result.status, Status.PASS)
        self.assertNotRegex(script, r"make [^\n]*GStarter\n")
        self.assertIn("ctest --output-on-failure --no-tests=error", script)
        self.assertLess(script.index("ctest"), script.index("./GStarter; rc=$?"))

    def test_a_failing_guest_fails_the_check(self) -> None:
        result, _ = self.run_check(8)
        self.assertIs(result.status, Status.FAIL)


class ContainerInit(unittest.TestCase):
    """Every command runs under an init that reaps orphans, so that a killed job's children go."""

    def test_podman_runs_with_init(self) -> None:
        from releaseharness.backends.podman import PodmanBackend
        spec = BuildSpec(build_type=BuildType.DEBUG, compiler=Compiler.GCC)
        result = PodmanBackend(dry_run=True).run(GuestOS("g", "i"), spec, ["true"], mounts=[],
                                                 workdir="/work/build")
        self.assertEqual(result.argv[:4], ["podman", "run", "--rm", "--init"])


class WorktreeRepository(unittest.TestCase):
    """A worktree's repository is mounted, so that the guest's git finds the commit."""

    def test_a_worktree_mounts_its_main_repository_read_only(self) -> None:
        with tempfile.TemporaryDirectory(prefix="geneva-harness-git-") as name:
            root = Path(name)
            gitdir = root / "main" / ".git" / "worktrees" / "wt"
            gitdir.mkdir(parents=True)
            (gitdir / "commondir").write_text("../..\n")
            (root / "wt").mkdir()
            (root / "wt" / ".git").write_text(f"gitdir: {gitdir}\n")
            mounts = git_mounts(root / "wt")
            self.assertEqual(len(mounts), 1)
            self.assertEqual(mounts[0].host, (root / "main" / ".git").resolve())
            self.assertEqual(mounts[0].guest, str(mounts[0].host))
            self.assertTrue(mounts[0].read_only)

    def test_a_checkout_with_its_own_repository_needs_no_mount(self) -> None:
        with tempfile.TemporaryDirectory(prefix="geneva-harness-git-") as name:
            (Path(name) / ".git").mkdir()
            self.assertEqual(git_mounts(Path(name)), [])


if __name__ == "__main__":
    unittest.main()
