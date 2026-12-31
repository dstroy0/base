# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
"""harness.py coverage: the check scripts of includes run with GCC's counters on Linux, and the report of the lines and
branches they reach.

    harness.py coverage run [name...]     each check under utils/test/includes and the check of the k-file formats, or
                                          the checks that the call names. The report comes after them.
    harness.py coverage suites            the Unity suites of this repository alone, and the report. A run of every check
                                          has them too.
    harness.py coverage report [--gaps]   the report alone, from the counts that the last run left. With --gaps, each
                                          line and each branch that no check reached.

The report goes to build/sonarqube/coverage.xml, in the generic format of SonarQube, and to
build/sonarqube/coverage_gcc.json, in the format of gcovr.

Some checks hold the code to a library from outside the tree, or to files that a package of Python writes. The harness
finds each library through the linker's own search, and the packages in the Python that runs the harness. A check whose
library or package the machine does not have does not run, and its line says so. With --all, such a check fails the run."""

import argparse
import concurrent.futures
import ctypes
import ctypes.util
import importlib.util
import json
import os
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from utils.tools import findroot  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness_cli  # noqa: E402
import harness_unity  # noqa: E402

ROOT = findroot.root()
CHECKS = os.path.join("utils", "test", "includes")
# The checks of the k-file formats and of the run. They lie beside the checks that need a device, and need none
CHECKS_BESIDE = [os.path.join("utils", "test", "src", "cu", "types", "file_defs", "file_defs_check.sh")]
ENDING = "_check.sh"
LOGS = os.path.join("build", "coverage_logs")
TRACES = [os.path.join("build", "sonarqube", name) for name in ("coverage_gcc.json", "coverage_clang.json")]
# The seconds that a check runs at max, its compile included. The counters make some checks many times slower
CHECK_LIMIT_S = 3600
# the exit code of a check that ran past its limit
STOPPED = 124


def library_path(name):
    """The path of the shared library `name` that the linker finds, or None. A library loaded by its name alone gives its
    path through the map of the process."""
    found = ctypes.util.find_library(name)
    if found is None:
        return None
    ctypes.CDLL(found)
    with open("/proc/self/maps", encoding="utf-8") as maps:
        for line in maps:
            path = line.split(maxsplit=5)[-1].strip()
            if path.startswith("/") and os.path.basename(path).startswith("lib%s.so" % name):
                return path
    return None


def libdeflate_words():
    """The word of the system's libdeflate, as <release>=<path>. The release comes from the file's own version text, since
    the library exports none."""
    path = library_path("deflate")
    if path is None:
        return None
    asked = subprocess.run(["dpkg-query", "-W", "-f", "${Version}", "libdeflate0"], capture_output=True, text=True, check=False)
    release = ".".join(asked.stdout.split("-")[0].split(".")[:2])
    return ["%s=%s" % (release, path)] if release else None


def library_words(name):
    """The path of the library `name` for a check, or None."""
    path = library_path(name)
    return [path] if path else None


def python_words(package):
    """This Python for a check that needs `package`, or None where it has no such package."""
    return [sys.executable] if importlib.util.find_spec(package) else None


# The words of each check that takes some, and what the machine needs for them. Every other check takes no word
WORDS = {
    "array_read": ("nibabel and pynrrd", lambda: python_words("nibabel") and python_words("nrrd")),
    "blosc_replay": ("libblosc", lambda: library_words("blosc")),
    "deflate_libdeflate": ("libdeflate", libdeflate_words),
    "deflate_zlib": ("zlib 1.3.1 in its Python", lambda: [] if zlib.ZLIB_RUNTIME_VERSION == "1.3.1" else None),
    "hdf5_read": ("h5py", lambda: python_words("h5py")),
    "kcr_bytes": ("", lambda: [os.path.join(ROOT, "includes", "codecs", "kcr", "kcr_bytes.c"),
                               os.path.join(ROOT, "includes", "codecs", "lz4", "lz4.c")]),
    "lz4_fast": ("liblz4", lambda: library_words("lz4")),
    "parquet_shard": ("pyarrow", lambda: python_words("pyarrow")),
    "pdf_page": ("pypdfium2", lambda: python_words("pypdfium2")),
    "snappy": ("pyarrow", lambda: python_words("pyarrow")),
    "tiff_values": ("tifffile", lambda: python_words("tifffile")),
    "zstd_libzstd": ("libzstd", lambda: library_words("zstd")),
}


# Each check that another check runs first, by the name of that other. Two builds of one program at once would mix the
# notes of one with the counts of the other
RUN_WITHIN = {"tiff_bridge": "tiff_shard"}


def checks_found():
    """Each check script under CHECKS, and each of CHECKS_BESIDE, by its name without its ending."""
    found = {os.path.basename(path)[: -len(ENDING)]: os.path.join(ROOT, path) for path in CHECKS_BESIDE}
    for top, folders, files in os.walk(os.path.join(ROOT, CHECKS)):
        folders.sort()
        for name in sorted(files):
            if name.endswith(ENDING):
                found[name[: -len(ENDING)]] = os.path.join(top, name)
    return found


def check_ran(name, script, words):
    """The check `name` built and run, its output in LOGS: its exit code, its seconds and its last line."""
    log = os.path.join(ROOT, LOGS, name + ".log")
    begun = time.monotonic()
    with open(log, "wb") as out:
        try:
            code = subprocess.run(["bash", script, *words], cwd=ROOT, stdin=subprocess.DEVNULL, stdout=out,
                                  stderr=subprocess.STDOUT, timeout=CHECK_LIMIT_S, check=False).returncode
        except subprocess.TimeoutExpired:
            code = STOPPED
    with open(log, encoding="utf-8", errors="replace") as retained:
        lines = [line.strip() for line in retained if line.strip()]
    return code, time.monotonic() - begun, lines[-1] if lines else ""


def cmd_run(a):
    if not sys.platform.startswith("linux"):
        print("coverage: the counters of GCC need Linux. On Windows, `harness.py wsl run -- python3 utils/test/harness.py coverage run`")
        return 1
    found = checks_found()
    unknown = [name for name in a.names if name not in found]
    if unknown:
        print("coverage: no check named %s" % ", ".join(unknown))
        return 1
    streams = harness_unity.gcc_coverage_cleared(ROOT)
    # a run of named checks runs no suite. Counts of suites that an older source left would then mix into its report
    harness_unity.clang_coverage_cleared(ROOT)
    for trace in TRACES:
        if os.path.isfile(os.path.join(ROOT, trace)):
            os.remove(os.path.join(ROOT, trace))
    os.environ["ORIOR_COVERAGE"] = "1"
    os.environ["ORIOR_GCOV_STREAMS"] = streams
    os.makedirs(os.path.join(ROOT, LOGS), exist_ok=True)
    chosen = a.names or sorted(found)
    chosen = [name for name in chosen if RUN_WITHIN.get(name) not in chosen]
    absent = []
    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as pool:
        running = {}
        for name in chosen:
            needs, words_of = WORDS.get(name, ("", list))
            words = words_of()
            if words is None:
                absent.append(name)
                print("  %-20s not run: this machine has no %s" % (name, needs), flush=True)
                continue
            running[pool.submit(check_ran, name, found[name], words)] = name
        for one in concurrent.futures.as_completed(running):
            code, seconds, last = one.result()
            name = running[one]
            if code != 0:
                failed.append(name)
            print("  %-20s exit %-3d %4.0f s  %s" % (name, code, seconds, last[:120]), flush=True)
    print("coverage: %d checks ran, %d failed%s, %d not run" % (
        len(running), len(failed), (": " + ", ".join(sorted(failed))) if failed else "", len(absent)), flush=True)
    merged = harness_unity.gcc_streams_merged(ROOT)
    # the suites go through clang, whose counters each program adds to its files at its end
    suites = 0 if a.names else suites_ran()
    reported = report(a.gaps)
    return 1 if (failed or merged or suites or reported or (absent and a.all)) else 0


def suites_ran():
    """The Unity suites of this repository built with clang's counters, then run: 0, or the code of what failed."""
    own = argparse.Namespace(names=[])
    return harness_cli.cmd_cli_coverage_build(own) or harness_cli.cmd_cli_coverage_test(own)


def runs_of(numbers):
    """The sorted `numbers` as (first, last) runs."""
    runs = []
    for number in numbers:
        if runs and (number == runs[-1][1] + 1):
            runs[-1][1] = number
        else:
            runs.append([number, number])
    return runs


def joined_files():
    """The files of the traces, with one record for each line. The counts of a line in two traces add. Those of its
    branches add where both traces have as many branches there."""
    joined = {}
    for trace in TRACES:
        path = os.path.join(ROOT, trace)
        if not os.path.isfile(path):
            continue
        with open(path, encoding="utf-8") as given:
            files = json.load(given)["files"]
        for one in files:
            lines = joined.setdefault(one["file"], {})
            for line in one["lines"]:
                held = lines.setdefault(line["line_number"], line)
                if held is line:
                    continue
                held["count"] += line["count"]
                own, other = held.get("branches", []), line.get("branches", [])
                if len(own) == len(other):
                    for arm, more in zip(own, other):
                        arm["count"] += more["count"]
    return [{"file": path, "lines": list(lines.values())} for path, lines in joined.items()]


def gaps_printed(files):
    """Each line and each branch of `files` that no check reached, the file with the most of them first."""
    rows = []
    for one in files:
        lines = [line for line in one["lines"] if not line.get("gcovr/noncode")]
        missed = sorted({line["line_number"] for line in lines if line["count"] == 0})
        arms = sorted({line["line_number"] for line in lines
                       if (line["count"] != 0) and any(branch["count"] == 0 for branch in line.get("branches", []))})
        if missed or arms:
            rows.append((len(missed) + len(arms), one["file"], missed, arms))
    for _, path, missed, arms in sorted(rows, reverse=True):
        print("%s: %d lines, %d lines with a branch" % (path, len(missed), len(arms)))
        print("  lines    " + " ".join("%d" % first if first == last else "%d-%d" % (first, last) for first, last in runs_of(missed)))
        print("  branches " + " ".join(str(number) for number in arms))


def cmd_suites(a):
    return suites_ran() or report(a.gaps)


def report(gaps):
    code = harness_unity.coverage_report(ROOT)
    if (code == 0) and gaps:
        gaps_printed(joined_files())
    return code


def cmd_report(a):
    return report(a.gaps)


def register(sub):
    """The coverage group's commands added to harness.py's subparsers."""
    group = sub.add_parser("coverage", help="the check scripts run with GCC's counters, and the report of what they reach")
    coverage = group.add_subparsers(dest="command", required=True)
    p = coverage.add_parser("run", help="the checks built and run with counters, then the report")
    p.add_argument("names", nargs="*", help="checks by name, every one where none is named")
    p.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1, help="how many checks run at once")
    p.add_argument("--all", action="store_true", help="fail where a check does not run")
    p.add_argument("--gaps", action="store_true", help="name each line and branch that no check reached")
    p.set_defaults(fn=cmd_run)
    p = coverage.add_parser("suites", help="the Unity suites built with clang's counters and run, then the report")
    p.add_argument("--gaps", action="store_true", help="name each line and branch that nothing reached")
    p.set_defaults(fn=cmd_suites)
    p = coverage.add_parser("report", help="the report from the counts of the last run")
    p.add_argument("--gaps", action="store_true", help="name each line and branch that no check reached")
    p.set_defaults(fn=cmd_report)
