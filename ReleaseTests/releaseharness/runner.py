"""Job execution: wires a backend, a job and the work area together.

A :class:`JobContext` is passed to each check. Checks issue commands through
``ctx.exec_in_guest(...)`` which routes to the active backend with the standard
mounts (source read-only at ``/work/src``, a writable build dir at ``/work/build``)
and writes per-check logs into the work area.
"""

from __future__ import annotations

import time
from dataclasses import dataclass
from pathlib import Path

from .backends.base import CommandResult, ContainerBackend, Mount
from .logging_util import job_log_path
from .model import BuildType, CheckResult, Job, Status, Tier

# Standard in-guest paths.
GUEST_SRC = "/work/src"
GUEST_BUILD = "/work/build"
# The ThreadSanitizer suppressions of the tree, in the guest
TSAN_SUPPRESSIONS = f"{GUEST_SRC}/CMakeModules/TsanSuppressions.txt"


@dataclass
class JobContext:
    job: Job
    backend: ContainerBackend
    source_dir: Path
    builds_dir: Path
    logs_dir: Path
    quick: bool
    dry_run: bool
    cores: int = 0

    @property
    def parallel(self) -> str:
        """The -j option of make and ctest: the configured cores per cell, else every core."""
        return f"-j{self.cores}" if self.cores > 0 else "-j$(nproc)"

    @property
    def host_build_dir(self) -> Path:
        return self.builds_dir / self.job.slug

    def mounts(self) -> list[Mount]:
        self.host_build_dir.mkdir(parents=True, exist_ok=True) if not self.dry_run else None
        return [
            Mount(host=self.source_dir, guest=GUEST_SRC, read_only=True),
            Mount(host=self.host_build_dir, guest=GUEST_BUILD, read_only=False),
        ] + git_mounts(self.source_dir)


    def exec_in_guest(self, argv: list[str], *, workdir: str = GUEST_BUILD,
                      timeout: int | None = None) -> CommandResult:
        # Sanitizer-instrumented binaries refuse to start under high ASLR entropy
        # ("Please rerun with lower ASLR entropy"). Disable ASLR per-process via
        # `setarch -R` for the whole Sanitize cell (harmless for build commands).
        # This needs the personality() syscall, which the podman backend unblocks
        # with --security-opt seccomp=unconfined for Sanitize builds.
        # Every command of the cell also reads the ThreadSanitizer suppressions of the tree
        # (CMakeModules/TsanSuppressions.txt says which and why): a program the cell starts itself,
        # outside ctest, as a ctest entry does.
        if self.job.spec.build_type is BuildType.SANITIZE:
            argv = ["setarch", "-R", "env", f"TSAN_OPTIONS=suppressions={TSAN_SUPPRESSIONS}", *argv]
        return self.backend.run(
            self.job.guest, self.job.spec, argv,
            mounts=self.mounts(), workdir=workdir,
            # Every command of a CUDA cell gets the GPU: the configure checks the driver's CUDA
            # version, the tests and the example run on the device.
            use_gpu=self.job.spec.with_cuda, timeout=timeout,
        )

    def should_run(self, tier: Tier) -> bool:
        """SHORT checks always run; LONG checks only under --full (not quick)."""
        return tier is Tier.SHORT or not self.quick

    def record(self, check: str, tier: Tier, result: CommandResult,
               *, started: float, skip_reason: str | None = None) -> CheckResult:
        """Turn a backend command result into a CheckResult and persist the log."""
        log_path = job_log_path(self.logs_dir, self.job.slug, check)
        if not self.dry_run:
            try:
                log_path.write_text(
                    f"$ {' '.join(result.argv)}\n\n--- stdout ---\n{result.stdout}\n"
                    f"--- stderr ---\n{result.stderr}\n",
                    encoding="utf-8",
                )
            except OSError:
                pass
        if skip_reason is not None:
            status = Status.SKIP
            message = skip_reason
        elif result.returncode == 127:
            status = Status.ERROR
            message = "command/backend not found"
        elif result.ok:
            status = Status.PASS
            message = ""
        else:
            status = Status.FAIL
            message = (result.stderr or result.stdout).strip().splitlines()[-1:] and \
                (result.stderr or result.stdout).strip().splitlines()[-1] or \
                f"exit {result.returncode}"
        return CheckResult(
            job_slug=self.job.slug, check=check, tier=tier, status=status,
            duration_s=time.monotonic() - started, message=message,
            log_path=str(log_path),
        )

    def skipped(self, check: str, tier: Tier, reason: str) -> CheckResult:
        return CheckResult(job_slug=self.job.slug, check=check, tier=tier,
                           status=Status.SKIP, message=reason)


def git_mounts(source_dir: Path) -> list[Mount]:
    """The repository of a git worktree, read-only at its host path.

    A build takes its commit from git (CMakeModules/GemCommit.cmake). In a worktree, ``.git`` is a
    file naming a directory inside the main checkout's ``.git``, which the mount of the sources
    does not contain; without it the configure finds no commit and stops.
    """
    marker = source_dir / ".git"
    if not marker.is_file():
        return []
    text = marker.read_text(encoding="utf-8").strip()
    if not text.startswith("gitdir:"):
        return []
    gitdir = (source_dir / text.removeprefix("gitdir:").strip()).resolve()
    common = gitdir / "commondir"
    repository = (gitdir / common.read_text().strip()).resolve() if common.is_file() else gitdir
    return [Mount(host=repository, guest=str(repository), read_only=True)]
