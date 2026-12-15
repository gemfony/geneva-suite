"""Geneva release-test harness package.

Runs the release checks (the modules of ``releaseharness.checks``; README.md
lists what each checks) across a matrix of guest operating systems, compilers
and build types, inside containers, and produces a pass/fail report.
"""

__all__ = ["config", "matrix", "model", "report", "logging_util"]
