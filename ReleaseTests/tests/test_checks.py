"""Tests of release checks whose verdict depends on what the guest answers (releaseharness.checks).

A fake backend stands in for the container: it answers each command from a list of canned
results, so a check's reading of the answers is tested without a container or a build. Run with
``python3 -B -m unittest discover -s ReleaseTests/tests``.
"""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

from releaseharness.backends.base import CommandResult  # noqa: E402
from releaseharness.checks import algorithms, ctest  # noqa: E402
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
        self.assertIn('-a "nm(', backend.commands[2][-1])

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
