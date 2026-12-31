# base - Copyright (C) 2026 Douglas Quigg (dstroy0) <dquigg123@gmail.com>
# SPDX-License-Identifier: AGPL-3.0-or-later OR LicenseRef-Commercial OR LicenseRef-Educational
"""harness.py verify: each module built by every toolchain on this host, its behavior and its lowering compared.

A module is a folder of includes that holds C sources, by its path from there, such as formats/pdf. A tag is the first
folder of that path, such as formats. For each module chosen, and each toolchain present:

  - `behavior`  the Unity suites of the module, linked with the library that the toolchain built. The checks of a suite
                judge the build of each toolchain by the same values. A module with no suite says so.
  - `ir`        clang only: the sources of the module emitted as LLVM IR and lowered from it. Their instructions must be
                those of the direct compile, function by function. The suites run again on the objects from the IR.
  - `gimple`    gcc only: the optimized GIMPLE of the sources of the module, kept beside the disassembly.
  - `disasm`    every object of the module disassembled with llvm-objdump. Each function has a listing and a count of
                its instructions.
  - `ghidra`    every object of the module decompiled by Ghidra headless in WSL, a .c for each function.

The gcc of Windows is MinGW, whose headers lack calls that the platform makes, and base builds no program with it. A run
on Linux has the rows of gcc: `harness.py wsl run -- python3 utils/test/harness.py verify`.

The toolchains, the disassembly and the call of Ghidra are those of the verify of MMgr (deps/mmgr/test/verify). The
library has the sources of the library of the suites (suite_library.sh), and that build writes their list.

Everything goes into build/verify-<stamp>/<module>/<toolchain>/. The functions.tsv of a module holds the count of
instructions of each function under every toolchain, and the count of Ghidra beside it.
"""

import concurrent.futures
import importlib.util
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from utils.tools import findroot, toolchain_where  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import harness_cli  # noqa: E402
import harness_unity  # noqa: E402

ROOT = findroot.root()
MMGR = os.path.join(ROOT, "deps", "mmgr")
INCLUDES = os.path.join(ROOT, "includes")
SUITES = os.path.join(ROOT, "utils", "test", "includes")

# What the CMake of the library gives each source of MMgr, over the words that every source takes
MMGR_WORDS = ["-DMMGR_OWNERS_IN_THIS_UNIT=1", "-DMMGR_CARCER_REGIONS=16u", "-DMMGR_CARCER_REGION_BYTES=4194304u",
              "-DMMGR_CARCER_LARGE_REGION_BYTES=68157440u"]
# A program of Linux has no C library (platform.sh). Thus no call sets errno, and no function has a stack protector
LINUX_WORDS = ["-fno-math-errno", "-fno-stack-protector"]
# The words of a source for one vector unit, by its name, for clang and gcc and then for cl (verify_arm_asm.sh)
VECTOR_WORDS = {"arm_avx2.c": (["-mavx2"], ["/arch:AVX2"]),
                "arm_avx512.c": (["-mavx512f", "-mavx512bw", "-mavx512vl"], ["/arch:AVX512"])}
# The mark of a source with a default that a program can replace
WEAK_MARK = "EMBED_WEAK_DEFAULT("


def mmgr_verify():
    """The module test/verify/verify.py of MMgr."""
    found = importlib.util.spec_from_file_location("mmgr_verify", os.path.join(MMGR, "test", "verify", "verify.py"))
    module = importlib.util.module_from_spec(found)
    found.loader.exec_module(module)
    return module


def msvc_words(words):
    """The words of clang and gcc in the form that cl takes: the folders, the defines and the headers put first."""
    out = []
    at = 0
    while at < len(words):
        word = words[at]
        if word in ("-I", "-include"):
            at += 1
            out.append(("/I" if word == "-I" else "/FI") + words[at])
        elif word.startswith("-D"):
            out.append("/D" + word[2:])
        at += 1
    return out


class Chain:
    """One toolchain of MMgr's list, with the words that a source of base takes."""

    def __init__(self, given, tools):
        self.given = given
        self.tools = tools
        self.name = given.name
        self.msvc = given.style == "msvc"
        self.archive = None
        # the objects that a link names beside the archive
        self.defaults = []

    def object_of(self, folder, source):
        """The object of `source` in `folder`, under a name from its whole path. Two folders of base can hold sources of one name."""
        path = os.path.relpath(source, ROOT).replace("\\", "/")
        return os.path.join(folder, path.replace("../", "").replace("/", "__") + (".obj" if self.msvc else ".o"))

    def compiled(self, source, out, words, extra=()):
        extra = [*VECTOR_WORDS.get(os.path.basename(source), ([], []))[1 if self.msvc else 0], *extra]
        if self.msvc:
            command = [self.given.cc, "/nologo", "/c", "/std:c11", "/O2", "/Z7", "/W3", "/D_CRT_SECURE_NO_WARNINGS", *self.given.extra]
            # the preprocessor of the standard, which the macros of MMgr need. clang-cl has that one alone
            command += ["/Zc:preprocessor"] if self.name == "msvc" else []
            command += [*msvc_words(words), *extra, "/Fo" + out, source]
        else:
            command = [self.given.cc, "-c", "-std=c11", "-O2", "-g", *self.given.extra, *words, *extra, "-o", out, source]
        return self.tools.run_tool(command, self.given.env)

    def linked(self, objects, out, libraries):
        """The program at `out` from `objects` and the library. `libraries` are those of the system, as clang takes them."""
        if self.msvc:
            named = [word[2:] + ".lib" for word in libraries if word.startswith("-l")]
            # the entry of the program lies in the library, and the linker looks for it by the kind of the program
            command = [self.given.cc, "/nologo", "/Fe" + out, *objects, *self.defaults, self.archive, *named, "/link", "/SUBSYSTEM:CONSOLE"]
        else:
            # the words of a manifest are those of the linker of LLVM, and a program of a test needs no manifest
            named = [word for at, word in enumerate(libraries) if word != "-Xlinker" and (at == 0 or libraries[at - 1] != "-Xlinker")]
            command = [self.given.cc, "-o", out, *objects, self.archive, *named]
            # a call of the compiler's own runtime, such as a division of 128 bits, on a system with no C library
            command += ["-lgcc"] if "-nostdlib" in named else []
        return self.tools.run_tool(command, self.given.env)


def said(result, count=4):
    """The first lines of the errors of a tool, or of all that it said."""
    lines = (result.stdout + result.stderr).strip().splitlines()
    telling = [line for line in lines if any(word in line.lower() for word in ("error", "undefined", "unresolved"))]
    # the last line of a link says that it failed, and the lines before it say why
    return sorted(telling, key=lambda line: "ld returned" in line)[:count] or lines[:count]


def marked(source):
    """Whether `source` holds a default that a program can replace."""
    with open(source, encoding="utf-8", errors="replace") as text:
        return WEAK_MARK in text.read()


def tracked_sources():
    """Each C source of includes that git lists, by its path from there."""
    listed = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard", "--", "*.c"], cwd=INCLUDES, capture_output=True, text=True, check=True)
    return sorted(path for path in listed.stdout.splitlines() if os.path.isfile(os.path.join(INCLUDES, path)))


def modules_found():
    """Each module by its path: its C sources, and the folders of its suites. A suite tests the module at its own path."""
    modules = {}
    for path in tracked_sources():
        modules.setdefault(os.path.dirname(path), ([], []))[0].append(os.path.join(INCLUDES, path))
    for folder in harness_unity.suite_dirs(ROOT, [], (os.path.relpath(SUITES, ROOT),)):
        module = os.path.relpath(os.path.dirname(folder), SUITES).replace("\\", "/")
        modules.setdefault(module, ([], []))[1].append(folder)
    return modules


def modules_chosen(modules, names, tags):
    tagged = sorted({name.split("/")[0] for name in modules})
    for tag in tags or []:
        if tag not in tagged:
            raise SystemExit("verify: no tag %s; the tags are %s" % (tag, ", ".join(tagged)))
    unknown = [name for name in names or [] if name not in modules]
    if unknown:
        raise SystemExit("verify: no module %s; a module is a folder of includes, such as formats/pdf" % ", ".join(unknown))
    chosen = set(names or []) | {name for name in modules if name.split("/")[0] in (tags or [])}
    return sorted(chosen or modules)


def library_sources(target):
    """The sources of the library of the suites, from the list of the objects that its build wrote. Each has the words
    that it takes over those of every source."""
    folder = os.path.join(ROOT, "build", "suites", target)
    own = {os.path.relpath(path, ROOT).replace("\\", "/"): path for top in (INCLUDES, os.path.join(ROOT, "deps", "export", "includes"), os.path.join(ROOT, harness_unity.support_folder(ROOT)))
           for at, _, files in os.walk(top) for path in (os.path.join(at, name) for name in files if name.endswith(".c"))}
    named = {path.replace("/", "__"): found for path, found in own.items()}
    sources = []
    with open(os.path.join(folder, "libsuites.a.objects"), encoding="utf-8") as objects:
        for line in objects:
            path = line.strip()
            leaf = os.path.basename(path)
            if "/bundled_objects/" in path:
                sources.append((os.path.join(folder, "library_bundled.c"), []))
            elif "/mmgr/src/" in path:
                module = path.split("/mmgr/src/")[1].split("/")[0]
                sources.append((os.path.join(MMGR, "src", module, os.path.splitext(leaf)[0]), MMGR_WORDS))
            else:
                # the name of the object holds the path of its source, from the top of the tree or from the drive
                stem = os.path.splitext(leaf)[0]
                match = max((one for one in named if stem == one or stem.endswith("__" + one)), key=len, default=None)
                if match is None:
                    raise SystemExit("verify: no source for the object %s" % path)
                sources.append((named[match], []))
    return sources


def support_words(chain, source, header):
    """What a source of the support of the suites takes first. The support names the attributes of gcc in its header, for
    calls that no program of Windows makes, and cl has no such word."""
    support = os.path.join(ROOT, harness_unity.support_folder(ROOT))
    return ["-include", header] if chain.name == "msvc" and os.path.dirname(source) == support else []


def suite_header(run_root, target):
    """The header that each file of a suite reads first, with the words of harness_unity.py for Unity. The command line
    of cl takes no define with a parameter."""
    lines = ["#define UNITY_INCLUDE_DOUBLE", "#define UNITY_NORETURN _Noreturn", "#define UNITY_OUTPUT_CHAR(a) cli_unity_output_char(a)",
             "#define UNITY_OUTPUT_CHAR_HEADER_DECLARATION cli_unity_output_char(int)"]
    if "linux" in target:
        jump = os.path.join(ROOT, harness_unity.support_folder(ROOT), "suite_jump.h").replace("\\", "/")
        lines += ["#define UNITY_EXCLUDE_SETJMP_H", "#define UNITY_EXCLUDE_MATH_H", '#include "%s"' % jump,
                  "#define UNITY_TEST_PROTECT() (cli_unity_setjmp(cli_unity_jump_frame()) == 0)",
                  "#define UNITY_TEST_ABORT() cli_unity_longjmp(cli_unity_jump_frame(), 1)"]
    lines += ["#if defined(_MSC_VER) && !defined(__clang__)", "#define __attribute__(words_)", "#endif"]
    path = os.path.join(run_root, "suite_words.h")
    with open(path, "w", encoding="utf-8", newline="\n") as out:
        out.write("\n".join(lines) + "\n")
    return path


class Verify:
    """One run: its toolchains, its folders and its failures."""

    def __init__(self, options, tools, objdump):
        self.tools = tools
        self.objdump = objdump
        self.jobs = max(1, options.jobs)
        self.ghidra = not options.no_ghidra
        self.failures = []
        self.root = os.path.join(ROOT, "build", "verify-" + time.strftime("%Y%m%d_%H%M%S"))
        self.target, self.suffix, self.libraries = harness_unity.host_target()
        self.words = harness_unity.compile_words(ROOT) + (LINUX_WORDS if "linux" in self.target else [])
        self.unity = harness_unity.unity_folder(ROOT)
        self.header = None
        self.runners = {}

    def each(self, work, items):
        """`work` on each of `items`, `jobs` of them at once: the answers in the order of the items."""
        with concurrent.futures.ThreadPoolExecutor(max_workers=self.jobs) as pool:
            return list(pool.map(work, items))

    def failed(self, line, result=None):
        self.failures.append(line)
        print("  FAILED %s" % line, flush=True)
        for one in said(result) if result is not None else []:
            print("      " + one[:200], flush=True)

    def library_built(self, chain, sources):
        """The library of the suites built by `chain` into its archive. A source that does not compile is a failure of the
        run. The archive then has the others, and a suite that needs the one left out does not link."""
        folder = os.path.join(self.root, "library", chain.name)
        os.makedirs(folder, exist_ok=True)
        results = self.each(lambda one: chain.compiled(one[0], chain.object_of(folder, one[0]), [*support_words(chain, one[0], self.header), *self.words, *one[1]]), sources)
        broken = [(source, result) for (source, _), result in zip(sources, results) if result.returncode != 0]
        for source, result in broken[:3]:
            self.failed("%s: %s does not compile" % (chain.name, os.path.relpath(source, ROOT)), result)
        if broken:
            self.failed("%s: %d of the %d sources of the library do not compile" % (chain.name, len(broken), len(sources)))
        # cl gives a default its second name in the object of the default, and a link reads that name only where it has the
        # object
        if chain.name == "msvc":
            chain.defaults = [chain.object_of(folder, source) for source, words in sources if not words and marked(source)]
        chain.archive = os.path.join(folder, "libsuites.a")
        listed = chain.archive + ".objects"
        with open(listed, "w", encoding="utf-8", newline="\n") as out:
            out.write("\n".join(path.replace("\\", "/") for path in (chain.object_of(folder, source) for source, _ in sources) if os.path.isfile(path)) + "\n")
        archiver = toolchain_where.where("llvm", "llvm-ar", quiet=True) or "ar"
        archived = self.tools.run_tool([archiver, "rcs", chain.archive, "@" + listed])
        if archived.returncode != 0:
            chain.archive = None
            self.failed("%s: the library is not archived" % chain.name, archived)

    def suite_ran(self, chain, folder, suite, over=(), label=""):
        """The suite built by `chain` and run, with the objects `over` ahead of the library."""
        name = os.path.basename(suite)
        if suite not in self.runners:
            self.runners[suite] = harness_unity.generate_runner(ROOT, suite, self.unity)
        source = self.runners[suite]
        files = [source, os.path.join(suite, harness_unity.GENERATED_RUNNER), os.path.join(self.unity, "src", "unity.c"),
                 *(os.path.join(ROOT, path) for path in harness_unity.support_sources(ROOT))]
        words = ["-include", self.header, *self.words, "-I", os.path.join(self.unity, "src")]
        objects = []
        for one in files:
            objects.append(chain.object_of(folder, one))
            result = chain.compiled(one, objects[-1], words)
            if result.returncode != 0:
                self.failed("%s %s%s: %s does not compile" % (name, chain.name, label, os.path.basename(one)), result)
                return
        program = os.path.join(folder, name + label.replace(" ", "_") + self.suffix)
        result = chain.linked([*objects, *over], program, self.libraries)
        if result.returncode != 0:
            self.failed("%s %s%s: the suite does not link" % (name, chain.name, label), result)
            return
        # a suite names the files of the tree from its folder of the run, which is a folder of build
        run = os.path.join(ROOT, "build", "verify_suites_" + chain.name)
        os.makedirs(run, exist_ok=True)
        emulator = chain.given.runner()
        print("  %s%s:" % (chain.name, label), end="", flush=True)
        _, _, failed = harness_unity.program_ran(name, program, run, harness_unity.suite_env(), emulator=[emulator] if emulator else [])
        if failed:
            self.failures.append("%s %s%s: the suite fails" % (name, chain.name, label))

    def lowered(self, clang, folder, sources):
        """The objects of `sources` lowered from their IR, and the functions that differ from the direct compile."""
        os.makedirs(folder, exist_ok=True)
        objects = []
        differing = []
        for source in sources:
            direct = clang.object_of(os.path.join(self.root, "library", "clang"), source)
            direct = direct if os.path.isfile(direct) else clang.object_of(os.path.join(os.path.dirname(folder), "clang"), source)
            out = clang.object_of(folder, source)
            ll = out + ".ll"
            # The use lists stay in the text, since the code generator breaks ties by them
            clang.compiled(source, ll, self.words, ["-S", "-emit-llvm", "-Xclang", "-emit-llvm-uselists"])
            # The IR is what the optimizer gave, and so the lowering runs the code generator alone
            self.tools.run_tool([clang.given.cc, "-c", "-O2", "-g", "-Xclang", "-disable-llvm-passes", ll, "-o", out])
            if not (os.path.isfile(direct) and os.path.isfile(out)):
                differing.append("%s (no object)" % os.path.basename(source))
                continue
            objects.append(out)
            first = self.tools.disassembled(self.objdump, direct)
            second = self.tools.disassembled(self.objdump, out)
            differing += [function for function in sorted(set(first) | set(second)) if first.get(function) != second.get(function)]
        return objects, differing

    def listed(self, chain, folder, source, counts):
        """The disassembly of the object of `source`, its GIMPLE under gcc, and its C from Ghidra."""
        obj = chain.object_of(os.path.join(self.root, "library", chain.name), source)
        if not os.path.isfile(obj):
            obj = chain.object_of(folder, source)
        if chain.given.gimple:
            gimple = os.path.join(folder, "gimple")
            os.makedirs(gimple, exist_ok=True)
            chain.compiled(source, os.path.join(gimple, os.path.basename(obj)), self.words, ["-fdump-tree-optimized", "-dumpdir", gimple + os.sep])
        listing = self.tools.disassembled(self.objdump, obj)
        with open(os.path.join(folder, os.path.basename(obj) + ".dis"), "w", encoding="utf-8") as out:
            for function, lines in sorted(listing.items()):
                out.write("%s:\n%s\n\n" % (function, "\n".join("    " + line for line in lines)))
        for function, lines in listing.items():
            counts.setdefault(function, {})[chain.name] = len(lines)
        if self.ghidra:
            done, summary = self.tools.ghidra_decompiled(MMGR, obj, os.path.join(folder, "ghidra", os.path.basename(obj)))
            if not done:
                self.failed("%s %s: ghidra did not decompile it" % (os.path.basename(obj), chain.name))
            for function, instructions in summary.items():
                counts.setdefault(function, {})[chain.name + ":ghidra"] = instructions

    def module(self, name, sources, suites, chains):
        print("== %s: %d sources, %s" % (name, len(sources), "%d suites" % len(suites) if suites else "no suite judges its behavior"), flush=True)
        top = os.path.join(self.root, *name.split("/"))
        counts = {}
        for chain in chains:
            folder = os.path.join(top, chain.name)
            os.makedirs(folder, exist_ok=True)
            # a source that the library does not have compiles here, for its listing alone
            library = os.path.join(self.root, "library", chain.name)
            alone = [source for source in sources if not os.path.isfile(chain.object_of(library, source))]
            for source, result in zip(alone, self.each(lambda one, by=chain, into=folder: by.compiled(one, by.object_of(into, one), self.words), alone)):
                if result.returncode != 0:
                    self.failed("%s %s: %s does not compile" % (name, chain.name, os.path.basename(source)), result)
            if chain.archive is not None:
                for suite in suites:
                    self.suite_ran(chain, folder, suite)
            built = [source for source in sources if os.path.isfile(chain.object_of(library, source)) or os.path.isfile(chain.object_of(folder, source))]
            self.each(lambda one, by=chain, into=folder: self.listed(by, into, one, counts), built)
        clang = next((chain for chain in chains if chain.name == "clang"), None)
        if clang is not None and sources:
            objects, differing = self.lowered(clang, os.path.join(top, "clang-ir"), sources)
            print("  clang ir: %s" % ("every function lowers from the IR as the direct compile does" if not differing else
                                      "DIFFERS in %d functions: %s" % (len(differing), ", ".join(differing[:6]))), flush=True)
            if differing:
                self.failures.append("%s: the IR lowers differently from the direct compile in %s" % (name, ", ".join(differing[:6])))
            if clang.archive is not None:
                for suite in suites:
                    self.suite_ran(clang, os.path.join(top, "clang-ir"), suite, over=objects, label=" ir")
        columns = sorted({column for row in counts.values() for column in row})
        os.makedirs(top, exist_ok=True)
        with open(os.path.join(top, "functions.tsv"), "w", encoding="utf-8", newline="\n") as table:
            table.write("function\t%s\n" % "\t".join(columns))
            for function in sorted(counts):
                table.write("%s\t%s\n" % (function, "\t".join(str(counts[function].get(column, "")) for column in columns)))
        other = [function for function, row in counts.items() if len({row.get(chain.name) for chain in chains}) > 1]
        print("  functions %d, instruction counts differing across toolchains in %d" % (len(counts), len(other)), flush=True)


def cmd_verify(a):
    objdump = toolchain_where.where("llvm", "llvm-objdump")
    if objdump is None:
        print("verify: no llvm-objdump is found, and the disassembly needs it")
        return 1
    tools = mmgr_verify()
    harness_unity.lowered_priority()
    modules = modules_found()
    chosen = modules_chosen(modules, a.module, a.tag)
    run = Verify(a, tools, objdump)
    given = tools.toolchains()
    unknown = [name for name in a.toolchain or [] if name not in [one.name for one in given]]
    if unknown:
        raise SystemExit("verify: no toolchain %s; they are %s" % (", ".join(unknown), ", ".join(one.name for one in given)))
    asked = [one for one in given if (not a.toolchain or one.name in a.toolchain) and not (os.name == "nt" and one.name == "gcc")]
    chains = [Chain(one, tools) for one in asked if one.present()]
    absent = [one.name for one in asked if not one.present()]
    print("verify: %d modules, toolchains %s%s" % (len(chosen), ", ".join(chain.name for chain in chains), (", absent " + ", ".join(absent)) if absent else ""), flush=True)
    if not chains:
        return 1
    os.makedirs(run.root, exist_ok=True)
    # the build of the library writes the list of its sources, and the bundle that is one of them
    if harness_cli.suite_library_built(run.target, dict(os.environ)) is None:
        return 1
    sources = library_sources(run.target)
    run.header = suite_header(run.root, run.target)
    if any(modules[name][1] for name in chosen):
        for chain in chains:
            run.library_built(chain, sources)
            if chain.archive is not None:
                print("  %s: the library is built from %d sources" % (chain.name, len(sources)), flush=True)
    for name in chosen:
        run.module(name, *modules[name], chains)
    print("verify: %d modules, %d with no suite; the run is in %s" % (len(chosen), sum(1 for name in chosen if not modules[name][1]), os.path.relpath(run.root, ROOT)), flush=True)
    print("verify: %d failures" % len(run.failures), flush=True)
    for failure in run.failures:
        print("  " + failure, flush=True)
    return 1 if run.failures else 0


def register(sub):
    p = sub.add_parser("verify", help="each module built by every toolchain here: behavior, IR, lowering, disassembly")
    p.add_argument("--module", action="append", help="a module to verify, any number of times: a folder of includes, such as formats/pdf")
    p.add_argument("--tag", action="append", help="the modules under one top folder of includes, such as codecs")
    p.add_argument("--toolchain", action="append", help="a toolchain to verify with, any number of times: every one here by default")
    p.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2), help="how many compilers run at once")
    p.add_argument("--no-ghidra", action="store_true", help="leave out Ghidra's decompile")
    p.set_defaults(fn=cmd_verify)
