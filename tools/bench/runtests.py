#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the bench tests in parallel, one worker process per CPU, 61 at most.   runtests.py

Runs what `python3 -m unittest discover -s tools/bench` runs, and exits nonzero
when a test fails, a test module does not import, or a worker dies.
"""
import io
import os
import sys
import time
import unittest
from concurrent.futures import ProcessPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_WORKERS = 61  # ProcessPoolExecutor refuses more on Windows
WORKERS = min(os.cpu_count() or 1, MAX_WORKERS)


def flatten(suite):
    for item in suite:
        if isinstance(item, unittest.TestSuite):
            yield from flatten(item)
        else:
            yield item


def run_share(first):
    """Run every WORKERS-th test from `first` on: how many ran, how many of those
    were skipped, whether all passed, and unittest's report."""
    tests = list(flatten(unittest.defaultTestLoader.discover(HERE)))
    report = io.StringIO()
    result = unittest.TextTestRunner(stream=report).run(
        unittest.TestSuite(tests[first::WORKERS]))
    return result.testsRun, len(result.skipped), result.wasSuccessful(), report.getvalue()


def main():
    started = time.monotonic()
    with ProcessPoolExecutor(WORKERS) as pool:
        ran, skipped, passed, reports = zip(*pool.map(run_share, range(WORKERS)))

    for ok, report in zip(passed, reports):
        if not ok:
            print(report, file=sys.stderr)
    print(f'Ran {sum(ran)} tests ({sum(skipped)} skipped) in '
          f'{time.monotonic() - started:.1f}s with {WORKERS} workers: '
          f'{"OK" if all(passed) else "FAILED"}')
    return 0 if all(passed) else 1


if __name__ == '__main__':
    sys.exit(main())
