"""The build record (harness/build_record.cmake) and its check (build_record.py): a binary is
refused when it isn't the one its recorded sources build now. The records here are written by
the real CMake script (`cmake -P`), as a build writes them; skipped without cmake."""

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
SUITE = os.path.join(HERE, "..")
sys.path.insert(0, SUITE)
SCRIPT = os.path.join(SUITE, "..", "harness", "build_record.cmake")

import build_record  # noqa: E402

CMAKE = shutil.which("cmake")
# mutation_check.py copies this suite's folder alone, without harness/, and marks the copy
# (mutation_check.MARKER). These tests check the harness's CMake script, not the suite, so
# they are left out there; elsewhere a missing script fails them.
IN_MUTANT_COPY = os.path.exists(os.path.join(SUITE, "MUTANT"))


def run_script(binary, sources, *defines):
    inputs = binary + ".inputs"
    with open(inputs, "w") as f:
        f.write("".join(s + "\n" for s in sources))
    state = os.path.join(os.path.dirname(binary), "tandem-build-state")
    subprocess.run([CMAKE, *defines, f"-DINPUTS={inputs}", f"-DSTATE={state}", "-P", SCRIPT],
                   check=True, capture_output=True)


def stamp(binary, sources):
    """What every build of the folder does first, before it compiles anything."""
    run_script(binary, sources, f"-DOBJECTS={os.path.dirname(binary)}")


def record(binary, sources, *defines):
    """What the build does after linking `binary` from `sources`."""
    run_script(binary, sources, f"-DBINARY={binary}", *defines)


def write_record(binary, sources, *defines):
    """A build that links `binary` from `sources`: the stamp, then the record."""
    stamp(binary, sources)
    record(binary, sources, *defines)


def vouched(binary, source):
    """Whether `binary`'s record names `source` as the file is now."""
    with open(binary + ".sources") as f:
        return f"source {build_record.sha256(source)} {source}\n" in f.read()


def put(path, text, mtime=None):
    with open(path, "w") as f:
        f.write(text)
    if mtime is not None:
        os.utime(path, (mtime, mtime))
    return path


def edit(path, text, binary):
    """An edit made after `binary` was last linked: newer than its record, in whole seconds."""
    return put(path, text, mtime=os.stat(binary + ".sources").st_mtime + 2)


@unittest.skipUnless(CMAKE, "needs cmake")
@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without the harness")
class Record(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        self.src = [put(os.path.join(self.d, "main.cpp"), "int main() {}\n"),
                    put(os.path.join(self.d, "with space.hpp"), "#pragma once\n")]
        self.bin = put(os.path.join(self.d, "tandem-fw-native-test"), "binary built from main.cpp\n")
        write_record(self.bin, self.src)

    def test_a_binary_and_its_sources_as_built_match(self):
        self.assertEqual(build_record.problems(self.bin), [])
        self.assertIsNone(build_record.refusal([self.bin]))
        self.assertEqual(build_record.main([self.bin]), 0)

    def test_a_source_put_back_with_its_old_time_is_refused(self):
        # The slip: mutate, build (record), put the original back with its old time. The
        # build system sees nothing newer than the binary, so the binary stays the mutant's.
        old = os.stat(self.src[0]).st_mtime
        edit(self.src[0], "int main() { return 1; }\n", self.bin)
        put(self.bin, "binary built from the mutant\n")
        write_record(self.bin, self.src)
        put(self.src[0], "int main() {}\n", mtime=old)
        why = build_record.problems(self.bin)
        self.assertEqual(len(why), 1)
        self.assertIn("1 source(s) changed", why[0])
        self.assertIn("main.cpp", why[0])
        self.assertIn("--clean-first", build_record.refusal([self.bin]))
        self.assertEqual(build_record.main([self.bin]), 3)

    def test_an_edit_and_rebuild_matches_again(self):
        edit(self.src[1], "#pragma once\nint x;\n", self.bin)
        self.assertNotEqual(build_record.problems(self.bin), [])
        put(self.bin, "binary rebuilt\n")
        write_record(self.bin, self.src)
        self.assertEqual(build_record.problems(self.bin), [])

    def test_a_relink_doesnt_vouch_for_a_file_put_back_with_its_old_time(self):
        # Put back with an older time than the last link, the file isn't compiled again when
        # an unrelated edit relinks the binary: the record doesn't vouch for it.
        old = os.stat(self.src[0]).st_mtime - 100
        os.utime(self.src[0], (old, old))
        put(self.src[0], "int main() { return 1; }\n", mtime=old)
        edit(self.src[1], "#pragma once\nint y;\n", self.bin)
        put(self.bin, "relinked, main.cpp's object unchanged\n")
        write_record(self.bin, self.src)
        self.assertFalse(vouched(self.bin, self.src[0]))
        self.assertIn("main.cpp", build_record.refusal([self.bin]))
        # The same whole second as the link counts as not newer: make compares whole seconds.
        same = int(os.stat(self.bin + ".sources").st_mtime)
        put(self.src[1], "#pragma once\nint z;\n", mtime=same)
        write_record(self.bin, self.src)
        self.assertFalse(vouched(self.bin, self.src[1]))
        self.assertIn("with space.hpp", build_record.refusal([self.bin]))
        # Touched, it is compiled again at the next build, and the record follows.
        edit(self.src[0], "int main() { return 1; }\n", self.bin)
        edit(self.src[1], "#pragma once\nint z;\n", self.bin)
        put(self.bin, "rebuilt\n")
        write_record(self.bin, self.src)
        self.assertIsNone(build_record.refusal([self.bin]))

    def test_a_file_changed_while_the_build_ran_is_not_known_until_touched(self):
        # Changed after the build's stamp, the file was compiled before the change or after
        # it, whatever its time. Its object, newer than the change, keeps the next build from
        # taking it either; touched, it is compiled again and taken.
        stamp(self.bin, self.src)
        t = os.stat(edit(self.src[0], "int main() { return 3; }\n", self.bin)).st_mtime
        objects = os.path.join(self.d, "CMakeFiles", "app.dir")
        os.makedirs(objects)
        put(os.path.join(objects, "main.cpp.o"), "compiled\n", mtime=t + 1)
        put(self.bin, "linked\n")
        record(self.bin, self.src)
        self.assertFalse(vouched(self.bin, self.src[0]))
        self.assertIn("1 source(s) not known as built", build_record.refusal([self.bin]))
        self.assertIn("main.cpp", build_record.refusal([self.bin]))
        write_record(self.bin, self.src)
        self.assertIn("main.cpp", build_record.refusal([self.bin]) or "")
        put(self.src[0], "int main() { return 3; }\n", mtime=t + 3)
        write_record(self.bin, self.src)
        self.assertIsNone(build_record.refusal([self.bin]))

    def test_an_edit_is_taken_whatever_configure_compiled_after_it(self):
        # Objects outside a target's own folder (CMakeFiles/<target>.dir) are configure's
        # compiler checks, not compiles of the sources: rerun after an edit, they don't count.
        t = os.stat(edit(self.src[0], "int main() { return 4; }\n", self.bin)).st_mtime
        check = os.path.join(self.d, "CMakeFiles", "4.0.0", "CompilerIdCXX")
        os.makedirs(check)
        put(os.path.join(check, "CMakeCXXCompilerId.o"), "configure's\n", mtime=t + 1)
        put(self.bin, "rebuilt\n")
        write_record(self.bin, self.src)
        self.assertIsNone(build_record.refusal([self.bin]))

    def test_a_record_without_the_folders_stamp_vouches_for_nothing(self):
        # The stamp is what takes a file into the folder's state; a record written without it
        # (a target that doesn't depend on it) fails closed.
        shutil.rmtree(os.path.join(self.d, "tandem-build-state"))
        put(self.bin, "linked\n")
        record(self.bin, self.src)
        self.assertIn("2 source(s) not known as built", build_record.refusal([self.bin]))

    def test_the_folder_state_counts_another_binarys_record(self):
        # Binaries of one build folder sharing a source, as through a static library: the
        # other's build compiled a change, then the file was put back with an older time, or
        # in the same whole second as the state's entry. A relink of a binary whose own
        # previous record matches the file doesn't vouch for it.
        other = put(os.path.join(self.d, "tandem-fw-native"), "the other binary\n")
        apps = {label: put(os.path.join(self.d, f"app-{n}"), "binary\n") for n, label in enumerate(("older", "same"))}
        for b in [other, *apps.values()]:
            write_record(b, self.src)
        put(self.src[0], "int main() { return 2; }\n", mtime=os.stat(other + ".sources").st_mtime + 2)
        put(other, "relinked with the change\n")
        write_record(other, self.src)
        entry = os.path.join(self.d, "tandem-build-state", hashlib.sha1(self.src[0].encode()).hexdigest())
        for label, b in apps.items():
            with self.subTest(label):
                mtime = os.stat(b + ".sources").st_mtime - 100 if label == "older" else int(os.stat(entry).st_mtime)
                put(self.src[0], "int main() {}\n", mtime=mtime)
                put(b, "relinked\n")
                write_record(b, self.src)
                self.assertFalse(vouched(b, self.src[0]))
                self.assertIn("main.cpp", build_record.refusal([b]))

    def test_another_checkout_holds_the_sources_or_names_those_it_doesnt(self):
        # stagec.py's check of --repo: results name that checkout's revision, so it must hold
        # the files the binary was built from, wherever it was built.
        other = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, other)
        os.makedirs(os.path.join(other, "src"))
        for s in self.src:
            shutil.copy(s, os.path.join(other, os.path.basename(s)))
        self.assertEqual(build_record.differs_at(self.bin, other), [])
        put(os.path.join(other, "main.cpp"), "int main() { return 5; }\n")
        os.remove(os.path.join(other, "with space.hpp"))
        self.assertEqual(build_record.differs_at(self.bin, other), ["main.cpp", "with space.hpp"])
        self.assertEqual(build_record.differs_at(self.bin, self.d), [])
        self.assertEqual(build_record.sources_status(self.bin, other), ("differ", ["main.cpp", "with space.hpp"]))
        self.assertEqual(build_record.sources_status(self.bin, self.d), ("match", []))
        self.assertEqual(build_record.sources_status(self.bin, other, checked=False), ("not checked", []))
        os.remove(self.bin + ".sources")
        self.assertIsNone(build_record.differs_at(self.bin, self.d))
        self.assertEqual(build_record.sources_status(self.bin, self.d), ("not checked", []))

    def test_installed_libraries_outside_the_tree_leave_the_comparison_with_a_checkout_as_it_was(self):
        # -DM5_LIBDEPS_DIR elsewhere: the libraries' files are recorded (a changed one refuses the
        # binary) but no checkout holds them, so they must not move the root the tree's own
        # files are compared from.
        libs = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, libs)
        os.makedirs(os.path.join(libs, "M5Cardputer", "src"))
        keyboard = put(os.path.join(libs, "M5Cardputer", "src", "Keyboard.h"), "{'1', '!'}\n")
        piopm = put(os.path.join(libs, "M5Cardputer", ".piopm"), '{"version": "1.1.1"}\n')
        write_record(self.bin, self.src + [keyboard, piopm], f"-DINSTALLED_UNDER={libs}")
        self.assertEqual(build_record.sources_status(self.bin, self.d), ("match", []))
        # Another checkout, at another depth: the libraries are no nearer to it.
        parent = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, parent)
        other = os.path.join(parent, "nested", "checkout")
        os.makedirs(other)
        for s in self.src:
            shutil.copy(s, os.path.join(other, os.path.basename(s)))
        self.assertEqual(build_record.differs_at(self.bin, other), [])
        put(os.path.join(other, "main.cpp"), "int main() { return 5; }\n")
        self.assertEqual(build_record.sources_status(self.bin, other), ("differ", ["main.cpp"]))
        # Still recorded: an installed file changed with its old time refuses the binary, and the
        # comparison names it where it is.
        put(keyboard, "{'2', '!'}\n", mtime=os.stat(keyboard).st_mtime)
        self.assertIn("Keyboard.h", build_record.refusal([self.bin]))
        self.assertEqual(build_record.differs_at(self.bin, self.d), [keyboard])

    def test_installed_libraries_inside_the_tree_are_compared_as_its_other_files(self):
        libs = os.path.join(self.d, ".pio", "libdeps")
        os.makedirs(os.path.join(libs, "M5GFX"))
        meta = put(os.path.join(libs, "M5GFX", "library.json"), '{"version": "0.3.1"}\n')
        other = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, other)
        os.makedirs(os.path.join(other, ".pio", "libdeps", "M5GFX"))
        for s in self.src:
            shutil.copy(s, os.path.join(other, os.path.basename(s)))
        put(os.path.join(other, ".pio", "libdeps", "M5GFX", "library.json"), '{"version": "0.3.2"}\n')
        for defines in ((), (f"-DINSTALLED_UNDER={libs}",)):
            with self.subTest(defines=defines):
                write_record(self.bin, self.src + [meta], *defines)
                self.assertEqual(build_record.sources_status(self.bin, self.d), ("match", []))
                self.assertEqual(build_record.differs_at(self.bin, other), [os.path.join(".pio", "libdeps", "M5GFX",
                                                                                         "library.json")])

    def test_another_binary_under_the_name_is_refused(self):
        put(self.bin, "some other binary\n")
        self.assertIn("not the one its record was written for", build_record.problems(self.bin)[0])

    def test_a_source_gone_is_refused(self):
        os.remove(self.src[1])
        self.assertIn("gone", build_record.problems(self.bin)[0])

    def test_no_record_or_a_broken_one_is_refused(self):
        os.remove(self.bin + ".sources")
        self.assertIn("no build record", build_record.problems(self.bin)[0])
        for text in ("", "something else\n", "tandem-build-record 1\n",
                     "tandem-build-record 1\nbinary " + "0" * 64 + " b\n",
                     "tandem-build-record 1\nsource " + "0" * 64 + " s\n",
                     "tandem-build-record 1\nbinary " + "0" * 64 + " b\nbinary " + "0" * 64 + " b\nsource "
                     + "0" * 64 + " s\n",
                     "tandem-build-record 1\nbinary " + "0" * 64 + " b\nsource short s\n"):
            with self.subTest(text=text):
                put(self.bin + ".sources", text)
                self.assertNotEqual(build_record.problems(self.bin), [])

    def test_a_record_must_say_what_it_is_and_name_sources(self):
        # Each otherwise valid for this binary: another format's header, or no source lines.
        binary_line = f"binary {build_record.sha256(self.bin)} {self.bin}\n"
        source_line = f"source {build_record.sha256(self.src[0])} {self.src[0]}\n"
        for text in ("tandem-build-record 2\n" + binary_line + source_line, "tandem-build-record 1\n" + binary_line):
            with self.subTest(text=text[:22]):
                put(self.bin + ".sources", text)
                self.assertNotEqual(build_record.problems(self.bin), [])
        put(self.bin + ".sources", "tandem-build-record 1\n" + binary_line + source_line)
        self.assertEqual(build_record.problems(self.bin), [])

    def test_every_binary_is_checked_and_named(self):
        other = put(os.path.join(self.d, "tandem-stagec-oracle"), "oracle\n")
        why = build_record.refusal([self.bin, other])
        self.assertIn("tandem-stagec-oracle", why)
        self.assertNotIn("tandem-fw-native-test:", why)

    def test_usage(self):
        self.assertEqual(build_record.main([]), 2)
        self.assertEqual(build_record.main(["--nope"]), 2)


CC = shutil.which("cc")
PROJECT = """cmake_minimum_required(VERSION 3.20)
project(record C)
include({script})
add_executable(app a.c b.c)
target_include_directories(app PRIVATE ${{CMAKE_CURRENT_SOURCE_DIR}})
tandem_build_record(app DIRS ${{CMAKE_CURRENT_SOURCE_DIR}})
"""


class Build:
    """A real CMake project in a scratch folder, built with Unix Makefiles as the harness is."""

    def start(self, project):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)
        self.src, self.build = os.path.join(self.d, "src"), os.path.join(self.d, "build")
        os.mkdir(self.src)
        self.old = time.time() - 1000  # every source starts well before any build
        self.write("CMakeLists.txt", project.format(script=os.path.abspath(SCRIPT)), self.old)

    def write(self, name, text, mtime=None):
        put(os.path.join(self.src, name), text, mtime)

    def cmake(self, *args):
        r = subprocess.run([CMAKE, *args], capture_output=True, text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-2000:] + r.stderr[-2000:])

    def last_record(self):
        """The time of the latest record the build folder holds, of any binary."""
        return max(os.stat(os.path.join(b, n)).st_mtime for b, _, names in os.walk(self.build) for n in names
                   if n.endswith(".sources"))

    def run_build(self, *extra, fails=False):
        """A build, then every build output moved 10 s into the past, so that an edit made
        now is newer than all of them whatever the file system's time resolution."""
        if fails:
            r = subprocess.run([CMAKE, "--build", self.build, *extra], capture_output=True, text=True, timeout=120)
            self.assertNotEqual(r.returncode, 0, "the build was to fail")
        else:
            self.cmake("--build", self.build, *extra)
        self.age_outputs()

    def age_outputs(self):
        for base, _, files in os.walk(self.build):
            for name in files:
                p = os.path.join(base, name)
                t = os.stat(p).st_mtime - 10
                os.utime(p, (t, t))


@unittest.skipUnless(CMAKE and CC, "needs cmake and a C compiler")
@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without the harness")
class InstalledOutsideTheTree(Build, unittest.TestCase):
    """tandem_build_record's INSTALLED_UNDER on a real build: a library header installed outside
    the project, as the native harness's -DM5_LIBDEPS_DIR elsewhere."""

    def test_the_tree_holds_its_sources_and_a_changed_library_still_refuses(self):
        libs = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, libs)
        os.makedirs(os.path.join(libs, "lib"))
        header = put(os.path.join(libs, "lib", "lib.h"), "#define L 1\n", time.time() - 1000)
        self.start(PROJECT.replace("tandem_build_record(app DIRS ${{CMAKE_CURRENT_SOURCE_DIR}})",
                                   "target_include_directories(app PRIVATE {libs}/lib)\n"
                                   "tandem_build_record(app DIRS ${{CMAKE_CURRENT_SOURCE_DIR}} {libs}/lib "
                                   "INSTALLED_UNDER {libs})").replace("{libs}", libs))
        self.write("a.c", '#include "lib.h"\nint a(void) { return L; }\n', self.old)
        self.write("b.c", "int a(void);\nint main(void) { return a() - 1; }\n", self.old)
        self.cmake("-S", self.src, "-B", self.build, "-G", "Unix Makefiles")
        self.run_build()
        app = os.path.join(self.build, "app")
        with open(app + ".sources") as f:
            self.assertIn(f"installed {build_record.sha256(header)} {header}\n", f.read())
        self.assertIsNone(build_record.refusal([app]))
        self.assertEqual(build_record.sources_status(app, self.src), ("match", []))
        put(header, "#define L 2\n", os.stat(header).st_mtime)
        self.assertIn("lib.h", build_record.refusal([app]))


@unittest.skipUnless(CMAKE and CC, "needs cmake and a C compiler")
@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without the harness")
class RealBuild(Build, unittest.TestCase):
    """The record on a real build (Unix Makefiles, as the harness uses): a file put back with
    its old time, then an unrelated edit that relinks without compiling the file again."""

    def setUp(self):
        self.start(PROJECT)
        self.write("h.h", "#define H 0\n", self.old)
        self.write("a.c", '#include "h.h"\nint a(void) { return 1 + H; }\n', self.old)
        self.write("b.c", "#include <stdio.h>\nint a(void);\nint main(void) { printf(\"%d\\n\", a()); return 0; }\n",
                   self.old)
        self.cmake("-S", self.src, "-B", self.build, "-G", "Unix Makefiles")
        self.app = os.path.join(self.build, "app")

    def make(self, *extra):
        self.run_build(*extra)
        return subprocess.run([self.app], capture_output=True, text=True, check=True).stdout.strip()

    def test_a_file_put_back_then_an_unrelated_edit(self):
        self.assertEqual(self.make(), "1")
        self.assertIsNone(build_record.refusal([self.app]))
        self.write("a.c", '#include "h.h"\nint a(void) { return 2 + H; }\n')
        self.assertEqual(self.make(), "2")
        self.write("a.c", '#include "h.h"\nint a(void) { return 1 + H; }\n', self.old)  # mv of a saved copy
        self.assertEqual(self.make(), "2")
        self.assertIn("a.c", build_record.refusal([self.app]) or "")
        self.write("b.c", "/* unrelated */\n" + open(os.path.join(self.src, "b.c")).read())
        self.assertEqual(self.make(), "2")  # relinked, a.c not compiled again
        self.assertIn("a.c", build_record.refusal([self.app]) or "")
        os.utime(os.path.join(self.src, "a.c"))  # the remedy: touch it
        self.assertEqual(self.make(), "1")
        self.assertIsNone(build_record.refusal([self.app]))

    def test_a_header_put_back_then_an_unrelated_edit(self):
        self.assertEqual(self.make(), "1")
        self.write("h.h", "#define H 10\n")
        self.assertEqual(self.make(), "11")
        self.write("h.h", "#define H 0\n", self.old)
        self.write("b.c", "/* unrelated */\n" + open(os.path.join(self.src, "b.c")).read())
        self.assertEqual(self.make(), "11")
        self.assertIn("h.h", build_record.refusal([self.app]) or "")
        self.assertEqual(self.make("--clean-first"), "1")  # the other remedy: a clean build
        self.assertIsNone(build_record.refusal([self.app]))


SHARED = """cmake_minimum_required(VERSION 3.20)
project(record C)
include({script})
add_library(eng STATIC eng.c)
foreach(t appA appB)
  add_executable(${{t}} main.c)
  target_link_libraries(${{t}} PRIVATE eng)
  tandem_build_record(${{t}} DIRS ${{CMAKE_CURRENT_SOURCE_DIR}})
endforeach()
"""


@unittest.skipUnless(CMAKE and CC, "needs cmake and a C compiler")
@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without the harness")
class SharedLibrary(Build, unittest.TestCase):
    """Two binaries linking one static library, as the harness's four share the engine, the
    board and M5GFX: a build of one compiles a file into the library for both."""

    def setUp(self):
        self.start(SHARED)
        self.write("eng.c", "int eng(void) { return 1; }\n", self.old)
        self.write("main.c", "#include <stdio.h>\nint eng(void);\nint main(void) { printf(\"%d\\n\", eng()); return 0; }\n",
                   self.old)
        self.cmake("-S", self.src, "-B", self.build, "-G", "Unix Makefiles")
        self.apps = [os.path.join(self.build, a) for a in ("appA", "appB")]

    def outputs(self, *extra):
        self.run_build(*extra)
        return [subprocess.run([a], capture_output=True, text=True, check=True).stdout.strip() for a in self.apps]

    def test_a_file_compiled_into_the_library_by_the_other_binarys_build(self):
        self.assertEqual(self.outputs(), ["1", "1"])
        self.assertIsNone(build_record.refusal(self.apps))
        self.write("eng.c", "int eng(void) { return 2; }\n")
        self.assertEqual(self.outputs("--target", "appA"), ["2", "1"])  # the library now holds the mutant
        self.write("eng.c", "int eng(void) { return 1; }\n", self.old)  # mv of a saved copy
        self.assertEqual(self.outputs(), ["2", "2"])  # appB relinked against it, eng.c not compiled
        for app in self.apps:
            self.assertIn("eng.c", build_record.refusal([app]) or "", app)
        os.utime(os.path.join(self.src, "eng.c"))  # the remedy: touch it
        self.assertEqual(self.outputs(), ["1", "1"])
        self.assertIsNone(build_record.refusal(self.apps))

    def newest_object(self):
        return max(os.stat(os.path.join(b, n)).st_mtime
                   for b, _, names in os.walk(self.build) for n in names if n.endswith(".o"))

    def put_back_after_a_build_that_recorded_nothing(self, partial, mtime=None):
        """A full build; then a build that compiles eng.c (touched, unchanged) into the
        library and links no recorded binary; then a defect put back with a time after the
        last record but before that compile (cp -p, tar -x); then a full build. make
        compiles nothing, both binaries relink, and neither record may vouch for them."""
        self.assertEqual(self.outputs(), ["1", "1"])
        eng = os.path.join(self.src, "eng.c")
        os.utime(eng)
        partial()
        mtime = int(self.last_record()) + 1 if mtime is None else mtime()
        self.assertLess(mtime, self.newest_object())
        self.write("eng.c", "int eng(void) { return 2; }\n", mtime)
        self.assertEqual(self.outputs(), ["1", "1"])  # eng.c not compiled again
        for app in self.apps:
            self.assertIn("eng.c", build_record.refusal([app]) or "", app)
        os.utime(eng)  # the remedy: touch it
        self.assertEqual(self.outputs(), ["2", "2"])
        self.assertIsNone(build_record.refusal(self.apps))

    def test_a_file_put_back_after_a_build_of_the_library_alone(self):
        self.put_back_after_a_build_that_recorded_nothing(lambda: self.run_build("--target", "eng"))

    def test_a_file_put_back_after_a_build_that_failed_before_linking(self):
        main = os.path.join(self.src, "main.c")
        with open(main) as f:
            good = f.read()

        def failed():
            self.write("main.c", good + "this is not C\n")
            self.run_build(fails=True)  # the library built, then main.c failed: nothing linked
            self.write("main.c", good)

        self.put_back_after_a_build_that_recorded_nothing(failed)

    def test_a_file_put_back_with_a_time_from_during_a_build_that_recorded_nothing(self):
        # A long build: it started 5 s before it compiled eng.c. A time between the two is
        # as unsafe as one before the build: make compares it with the object, not the start.
        state = os.path.join(self.build, "tandem-build-state")

        def long_build():
            self.run_build("--target", "eng")
            started = self.newest_object() - 5
            for name in os.listdir(state):
                os.utime(os.path.join(state, name), (started, started))

        self.put_back_after_a_build_that_recorded_nothing(long_build, mtime=lambda: int(self.newest_object()) - 2)

    def test_a_file_compiled_although_put_back_then_put_back_as_it_was(self):
        # Put back with a time after its own object but before a later compile of another
        # file, eng.c is compiled again: make compares it with its own object. Put back once
        # more as it was, it isn't. Neither binary may be vouched for until it is touched:
        # what the file held when last compiled is unknown.
        self.assertEqual(self.outputs(), ["1", "1"])
        main = os.path.join(self.src, "main.c")
        with open(main) as f:
            self.write("main.c", "/* unrelated */\n" + f.read())
        self.assertEqual(self.outputs(), ["1", "1"])  # main.c compiled, eng.c not
        eng_object = min(os.stat(os.path.join(b, n)).st_mtime
                         for b, _, names in os.walk(self.build) for n in names if n == "eng.c.o")
        between = int(eng_object) + 2
        self.assertLess(between, self.newest_object())
        self.write("eng.c", "int eng(void) { return 2; }\n", between)
        self.assertEqual(self.outputs(), ["2", "2"])  # compiled again
        for app in self.apps:
            self.assertIn("eng.c", build_record.refusal([app]) or "", app)
        self.write("eng.c", "int eng(void) { return 1; }\n", between)
        self.assertEqual(self.outputs(), ["2", "2"])  # not compiled again
        for app in self.apps:
            self.assertIn("eng.c", build_record.refusal([app]) or "", app)
        os.utime(os.path.join(self.src, "eng.c"))
        self.assertEqual(self.outputs(), ["1", "1"])
        self.assertIsNone(build_record.refusal(self.apps))

    def test_a_clean_build_starts_afresh(self):
        self.assertEqual(self.outputs(), ["1", "1"])
        self.write("eng.c", "int eng(void) { return 2; }\n")
        self.assertEqual(self.outputs("--target", "appA"), ["2", "1"])
        self.write("eng.c", "int eng(void) { return 1; }\n", self.old)
        self.assertEqual(self.outputs("--clean-first"), ["1", "1"])
        self.assertIsNone(build_record.refusal(self.apps))


ELSEWHERE = """cmake_minimum_required(VERSION 3.20)
project(record C)
include({script})
add_subdirectory(tool)
add_executable(app app.c)
tandem_build_record(app DIRS ${{CMAKE_CURRENT_SOURCE_DIR}})
tandem_build_record(tool DIRS ${{CMAKE_CURRENT_SOURCE_DIR}}/tool)
"""
TOOL = """add_library(writer STATIC writer.c)
add_executable(tool main.c)
target_link_libraries(tool PRIVATE writer)
"""


@unittest.skipUnless(CMAKE and CC, "needs cmake and a C compiler")
@unittest.skipIf(IN_MUTANT_COPY, "a mutant's copy of the suite, without the harness")
class TargetDefinedElsewhere(Build, unittest.TestCase):
    """A binary another project's CMake defines, recorded from the harness's: tandem-headless,
    which upstream's platform/headless/CMakeLists.txt defines and the native tree adds as a
    subdirectory. `app` stands for the firmware builds (their records cover the compiler's
    folder, which they don't link), `tool` for tandem-headless, `writer.c` for the package
    compiler. Both ways a headless went stale and the suites passed on cards it compiled."""

    def setUp(self):
        self.start(ELSEWHERE)
        os.mkdir(os.path.join(self.src, "tool"))
        self.write("tool/CMakeLists.txt", TOOL, self.old)
        self.write("tool/writer.c", "int writer(void) { return 1; }\n", self.old)
        self.write("tool/main.c", "#include <stdio.h>\nint writer(void);\nint main(void) { printf(\"%d\\n\", writer()); "
                   "return 0; }\n", self.old)
        self.write("app.c", "int main(void) { return 0; }\n", self.old)
        self.cmake("-S", self.src, "-B", self.build, "-G", "Unix Makefiles")
        self.app, self.tool = os.path.join(self.build, "app"), os.path.join(self.build, "tool", "tool")

    def tool_says(self, *extra):
        self.run_build(*extra)
        return subprocess.run([self.tool], capture_output=True, text=True, check=True).stdout.strip()

    def test_the_compiler_changed_and_only_the_firmware_rebuilt(self):
        self.assertEqual(self.tool_says(), "1")
        self.assertIsNone(build_record.refusal([self.app, self.tool]))
        self.write("tool/writer.c", "int writer(void) { return 2; }\n")
        self.assertEqual(self.tool_says("--target", "app"), "1")  # the tool still holds the old compiler
        self.assertIsNone(build_record.refusal([self.app]))       # the firmware's record matches...
        self.assertIn("writer.c", build_record.refusal([self.tool]) or "")  # ...the tool's doesn't
        self.assertEqual(self.tool_says(), "2")
        self.assertIsNone(build_record.refusal([self.app, self.tool]))

    def test_the_compiler_arrived_with_an_old_time_and_every_folder_was_built(self):
        self.assertEqual(self.tool_says(), "1")
        self.write("tool/writer.c", "int writer(void) { return 2; }\n", self.old)  # cp -p, tar -x, rsync -t
        self.assertEqual(self.tool_says(), "1")  # make compiles nothing
        for binary in (self.app, self.tool):
            self.assertIn("writer.c", build_record.refusal([binary]) or "", binary)
        self.assertEqual(self.tool_says("--clean-first"), "2")
        self.assertIsNone(build_record.refusal([self.app, self.tool]))

    def test_building_the_record_alone_builds_the_tool_first(self):
        # As stage C's mutation check builds a fault's tandem-headless: its record's target.
        self.assertEqual(self.tool_says(), "1")
        self.write("tool/writer.c", "int writer(void) { return 2; }\n")
        self.run_build("--target", "tool-build-record")
        self.assertIsNone(build_record.refusal([self.tool]))
        self.assertEqual(subprocess.run([self.tool], capture_output=True, text=True, check=True).stdout.strip(), "2")

    def test_a_build_of_the_tool_alone_leaves_it_refused_until_a_full_build(self):
        # Its record is written by a target of the harness's own folder, which a build of
        # the tool alone doesn't run: the stale record then fails closed.
        self.assertEqual(self.tool_says(), "1")
        self.write("tool/writer.c", "int writer(void) { return 2; }\n")
        self.assertEqual(self.tool_says("--target", "tool"), "2")
        self.assertIn("not the one its record was written for", build_record.refusal([self.tool]) or "")
        self.assertEqual(self.tool_says(), "2")
        self.assertIsNone(build_record.refusal([self.tool]))

    def test_a_build_of_the_tool_alone_then_a_file_put_back(self):
        # The way tandem-headless's record vouched for a binary without the tree's change: a
        # build of the tool alone compiles writer.c (touched, unchanged) and writes no record;
        # the change then put back with a time after the last record, before that compile, is
        # never compiled; the next full build relinks nothing new and writes the record.
        self.assertEqual(self.tool_says(), "1")
        writer = os.path.join(self.src, "tool", "writer.c")
        os.utime(writer)
        self.assertEqual(self.tool_says("--target", "tool"), "1")
        self.write("tool/writer.c", "int writer(void) { return 2; }\n", int(self.last_record()) + 1)
        self.assertEqual(self.tool_says(), "1")  # writer.c not compiled again
        self.assertIn("writer.c", build_record.refusal([self.tool]) or "")
        os.utime(writer)
        self.assertEqual(self.tool_says(), "2")
        self.assertIsNone(build_record.refusal([self.app, self.tool]))


if __name__ == "__main__":
    unittest.main()
