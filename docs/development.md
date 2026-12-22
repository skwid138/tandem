# Development and CI

How the project is built and checked, how to run each CI job on your own machine, and why the firmware build in CI is set up the way it is. The working agreement (TDD, commits, pull requests, privacy) is in [CONTRIBUTING.md](../CONTRIBUTING.md).

## What runs where

| Workflow | Runs on | What it checks |
|---|---|---|
| [`ci.yml`](../.github/workflows/ci.yml) (**CI**) | every pull request; pushes to `main` | engine, host storage, headless runner and desktop simulator (Linux and macOS), sanitizers, firmware host tests, the content validator on three Python versions, and the workflows themselves |
| [`secret-scan.yml`](../.github/workflows/secret-scan.yml) | every pull request; pushes to `main` | gitleaks over the new commits, through the maintainer's shared reusable workflow |
| [`firmware.yml`](../.github/workflows/firmware.yml) (**firmware**) | every pull request and push to `main`; manual dispatch | a change classification; when the change can affect the firmware, the PlatformIO firmware build of all four environments (game, diagnostics and their compiled-content counterparts), its image and symbol gates, a byte-identical rebuild and the engine guard's negative test; when the change can affect the firmware, the adventures or the native harness, the informational native firmware tests; always, the `firmware gate` verdict (see [Firmware in CI](#firmware-in-ci)) |

### Check names

These are the exact names GitHub shows, for use as required status checks. Since 2026-12-12 (22:58Z) the "Protect Main" ruleset requires ten: the nine from `build and test (Linux, GCC)` to `gitleaks / gitleaks`, and `firmware gate`, which the owner added after it had passed on pull requests and on `main`. `firmware changes` and `firmware build (PlatformIO, Linux)` stay unrequired:

| Check | Job | Runs |
|---|---|---|
| `build and test (Linux, GCC)` | `ci.yml` `desktop` | CMake build of everything with GCC 15 on Ubuntu 26.04 and SDL2 2.32 from apt; all CTest tests, including the walkthroughs, the simulator under SDL's dummy video driver, the font table check and the content validation of the reference adventures (`content/example`, `content/lighthouse`) |
| `build and test (macOS, Apple clang)` | `ci.yml` `desktop` | the same on macOS 26 with Apple clang and Homebrew's `sdl2-compat` |
| `sanitizers (Linux, Clang, ASan and UBSan)` | `ci.yml` `sanitizers` | engine, host and headless runner tests built with AddressSanitizer (leak detection on) and UndefinedBehaviorSanitizer, every finding fatal; Clang 21, the image's default `clang++` |
| `firmware host tests (Linux, GCC)` | `ci.yml` `firmware-host` | `firmware/cardputer/host-tests` (CTest), and every `firmware/cardputer/scripts/test_*.py`: the image check, the engine guard, the wrong-device gate that runs before flash writes (against a fake esptool), the factory backup check every flash write requires (against a fake esptool and a synthetic 8 MiB flash), the SD card check (against a fake `diskutil`), the card manifest, the status summary and the stack bound's method (against a fake objdump). Each must end in a plain `OK`; a skip, an expected failure or no tests fails the job |
| `content validator (Python 3.12)` | `ci.yml` `validator` | in `tools/validate`: `uv sync --locked`, ruff, ruff format, mypy, pytest, and the validator on `content/example` |
| `content validator (Python 3.13)` | `ci.yml` `validator` | the same on 3.13 |
| `content validator (Python 3.14)` | `ci.yml` `validator` | the same on 3.14 |
| `CI tooling (actionlint, gate tests)` | `ci.yml` `tooling` | actionlint (with shellcheck) on every workflow, and the test gate's own tests |
| `gitleaks / gitleaks` | `secret-scan.yml` | the secret scan |
| `firmware changes` | `firmware.yml` `changes` | [`firmware_gate.py`](../.github/scripts/firmware_gate.py) `classify`: build or skip, and whether the native firmware tests run, each with its reason, and every changed path in the summary |
| `firmware build (PlatformIO, Linux)` | `firmware.yml` `build` | the firmware build of `cardputer`, `cardputer-diag`, `cardputer-d2` and `cardputer-d2-diag`, only when `firmware changes` decided to build; **not** for a required check, because it is skipped otherwise |
| `native firmware tests (Linux, GCC)` | `firmware.yml` `native` | the native firmware harness (`firmware/native-experiment`) through CTest: its scenarios against tandem-headless, stage C on both content backends and the unit tests, with GCC 15 and SDL2 from apt, when `firmware changes` decided to build or a change touched adventure content or the harness; **informational**: not in the `firmware gate`'s needs and not for a required check |
| `firmware gate` | `firmware.yml` `gate` | always: passes only if the classification succeeded and was honoured (a required build succeeded, or an unneeded one was skipped). **This is the firmware check to require**, and the ruleset has required it since 2026-12-12, after it had passed on pull requests and on `main` |

**Why the gate job exists.** A required check from a workflow filtered by path never reports on a pull request that doesn't touch those paths, so GitHub would wait for it forever. So the firmware workflow has no path filter. It runs on every pull request, decides for itself, and reports one stable check, `firmware gate`, that is always there.

**The classification is conservative** (`firmware_gate.py`, tested in `test_firmware_gate.py`):
- **What it skips:** only a change whose every path is documentation (`docs/`, any `*.md`, `LICENSE`) or adventure content (`content/`), which the firmware build never reads. Anything else builds, including `.github/`, build scripts, `.gitignore` and engine tests.
- **How it compares:** a pull request is compared from the merge base of its base and head (GitHub's "Files changed"); a push, from the commit before it. The checkout has the whole history, and renames count as a deletion plus an addition.
- **It builds whenever in doubt:** an unusable base (a new branch, a force push, all zeros), an empty diff, or any other event.
- **What fails the gate:** a git failure (an error, not a decision); a failed or cancelled classification; a required build that failed, was cancelled or was skipped.
- **When it runs again:** a pull request is classified again when it is opened, pushed, reopened or edited. Editing covers retargeting to another base; editing only the description re-runs it too.
- **No merge queue support:** the workflow has no `merge_group` trigger. If a merge queue ever requires `firmware gate`, add one first, or the queue will wait for a check that never comes.
- **The build also asserts the engine guard's pre-link check ran** for every environment it builds (four since the compiled-content environments joined), by finding its line in the build log, so a PlatformIO change that dropped the action would fail the build.

### Nothing is reported as passed that didn't run

CTest exits 0 when a test is skipped or disabled, and when an optional test was never registered (the content validation test needs `uv`; the font table check needs Python 3). pytest exits 0 with skipped tests. So every job that runs tests hands the JUnit report to [`.github/scripts/junit_gate.py`](../.github/scripts/junit_gate.py), which:

- fails on any failed, skipped, disabled or not-run test, including a doctest case skipped inside a test that CTest counts as passed;
- fails when a test the job lists with `--require` is missing from the report, which is how a test that was silently not registered is caught;
- reads doctest's summary line and fails closed on one it can't read in full (doctest's `--no-skipped-summary` drops the skipped count) or on a run with no test case; a test listed with `--doctest` must also show that summary, because doctest's `--minimal` prints nothing when everything passes;
- fails closed on anything it doesn't recognise: an unknown status, counts that disagree with the listed tests, an empty or unreadable report;
- writes every test it saw, and what the job leaves to another job on purpose (`--note`), to the job's summary page.

Its tests (`.github/scripts/test_junit_gate.py`) include an end-to-end run against a real CTest; CI sets `REQUIRE_CMAKE=1` so that test can never skip there. A targeted mutation check (each guarded condition broken in a scratch copy, 2026-12-10) first found two conditions no test covered; tests were added. After the doctest checks were added, all 22 mutants fail the suite.

The required test names (`--require`, `--doctest`) are listed in `ci.yml`, and the native firmware tests' in `firmware.yml`. Renaming or removing one of those tests means updating that workflow in the same change. A new test needs no change: it is gated as soon as it is registered, and so is a new `firmware/cardputer/scripts/test_*.py`.

## Running the checks locally

Every command runs from the repository root and is zsh- and bash-safe.

### Build and test (macOS or Linux)

Requirements: CMake 3.20 or newer (CI's report flags need 3.21), a C++17 compiler, SDL2, Python 3 and [uv](https://docs.astral.sh/uv/). macOS: Xcode Command Line Tools, then `brew install cmake sdl2-compat uv`. Debian or Ubuntu: `sudo apt-get install build-essential cmake libsdl2-dev python3`, and uv from its installer or your package manager.

```sh
cmake -S . -B build -DTANDEM_BUILD_TESTS=ON -DTANDEM_BUILD_SIMULATOR=ON
cmake --build build -j
ctest --test-dir build --output-on-failure --no-tests=error --test-output-size-passed 1048576 --output-junit ctest-junit.xml
python3 -I .github/scripts/junit_gate.py build/ctest-junit.xml --require validate_example_content --require tandem_font_table_up_to_date
```

The last command is the CI gate (in CI it also requires one test from each component; see `ci.yml`). Without `uv` on `PATH`, CMake prints `uv not found: the content validation test is not registered`, and the gate then fails on the missing `validate_example_content` instead of reporting success.

### Sanitizers

Apple clang supports ASan and UBSan too (leak detection is a Linux feature):

```sh
cmake -S . -B build-san -DTANDEM_BUILD_SIMULATOR=OFF -DCMAKE_BUILD_TYPE=Debug "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
cmake --build build-san -j
ctest --test-dir build-san --output-on-failure --exclude-regex '^validate_'
```

### Firmware host tests

```sh
cmake -S firmware/cardputer/host-tests -B build-fw-tests
cmake --build build-fw-tests -j
ctest --test-dir build-fw-tests --output-on-failure
python3 -I firmware/cardputer/scripts/test_image_check.py
python3 -I firmware/cardputer/scripts/test_engine_guard.py
python3 -I firmware/cardputer/scripts/test_device_gate.py
python3 -I firmware/cardputer/scripts/test_factory_backup.py
python3 -I firmware/cardputer/scripts/test_card_check.py
python3 -I firmware/cardputer/scripts/test_card_manifest.py
python3 -I firmware/cardputer/scripts/test_status_summary.py
python3 -I firmware/cardputer/scripts/test_stack_bound.py
```

### Content validator

```sh
cd tools/validate
uv sync --locked
uv run --locked ruff check .
uv run --locked ruff format --check .
uv run --locked mypy
uv run --locked pytest -rs
```

To try another Python, set it for the session first, for example `export UV_PYTHON=3.14`, then run the same commands. `uv` downloads that Python if it isn't installed.

### Native firmware tests

Requirements: CMake 3.21 or newer (for `--output-junit` and `--test-output-size-*`), SDL2's development files, Python 3.9 or newer, and the firmware's pinned libraries, installed without the toolchains (`pio pkg install -e cardputer --skip-dependencies`; see the [native harness README](../firmware/native-experiment/README.md#build)). Compilers: verified with Apple clang 21 on macOS; CI's native job builds with GCC 15.2 on Ubuntu 26.04. GCC 12.2 can't build the unchanged engine (`engine/src/loader.cpp` line 152, a `constexpr std::initializer_list`; this predates the harness). Then:

```sh
cmake -S firmware/native-experiment -B build-fw-native -DCMAKE_BUILD_TYPE=Debug
cmake --build build-fw-native -j 4
ctest --test-dir build-fw-native --output-on-failure --no-tests=error --test-output-size-passed 1048576 --test-output-size-failed 1048576 --output-junit ctest-junit.xml
python3 -I .github/scripts/junit_gate.py build-fw-native/ctest-junit.xml --require native_scenarios --require native_harness_unit_tests --require native_stage_c_unit_tests --require native_stage_c_toml --require native_stage_c_d2
```

What each test runs, and what is never registered: the [native harness README](../firmware/native-experiment/README.md#tests-and-ci).

### Workflows and the gate

```sh
actionlint
REQUIRE_CMAKE=1 python3 -I -m unittest discover -s .github/scripts -p 'test_*.py'
```

actionlint picks up `.github/actionlint.yaml`, which only silences its unknown-label error for `ubuntu-26.04` (a GitHub-hosted label newer than actionlint 1.7.12).

## Workflow security

- `permissions: contents: read` at the top of every workflow; no job asks for more. The repository's default token is read-only as well.
- Every action is pinned to a full commit SHA, with its version in a comment, and Dependabot proposes updates weekly ([`.github/dependabot.yml`](../.github/dependabot.yml): GitHub Actions and the validator's `uv.lock`).
- `actions/checkout` runs with `persist-credentials: false`. No workflow uses a secret, publishes anything, or uploads an artifact.
- Downloads are checked: uv against setup-uv's bundled SHA-256 (`require-checksums: true`), actionlint against its release checksum, and PlatformIO Core with its Python dependencies against the hashes in [`firmware/cardputer/requirements-pio.txt`](../firmware/cardputer/requirements-pio.txt) (`--require-hashes`), since what it installs feeds the package cache that `main`'s runs share. The PlatformIO registry checks its own packages.
- A new push to a pull request cancels that pull request's older run. Every other run (each push to `main`, each manual dispatch) gets a concurrency group of its own (`github.run_id`), so it is never cancelled. A shared group for `main` would not do: GitHub keeps at most one pending run per group and cancels the one it replaces, and `queue: max`, which lifts that, can't be combined with `cancel-in-progress` and isn't known to actionlint 1.7.12 [V: [workflow syntax, `concurrency`](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#concurrency), 2026-12-10].
- Runner images are pinned by label (`ubuntu-26.04`, `macos-26`), so a move of `ubuntu-latest` can't silently change the compiler. Moving to a new image is a deliberate edit. Labels and compilers: [actions/runner-images](https://github.com/actions/runner-images#available-images) README and `images/ubuntu/toolsets/toolset-2604.json` (GCC 15.2 as `g++`, Clang 21 as `clang++`) at commit `1937559d`, 2026-12-10 [V]; Ubuntu 26.04's `libsdl2-dev` is SDL 2.32.10 [V: packages.ubuntu.com, 2026-12-10].

### Code scanning (CodeQL)

The owner turned on GitHub's CodeQL **default setup** on 2026-12-12. It is a repository setting, not a workflow in this repository, and not a required check. As configured since 2026-12-13 [V: the repository's code-scanning API, read 2026-12-14]: GitHub Actions, C/C++ and Python (Actions was added on 2026-12-13), the default query suite, a weekly schedule; C/C++ is analysed with `build-mode: none`, so CodeQL reads the sources without building them, and its results can be less precise than a traced build's.

- **The first analysis** ran on `main` at `9efbdfd`, before PR #14's merge: it scanned 104 of 105 C++ files and 1 of 1 C file, and Python. It found one alert, a potential use after free (`cpp/use-after-free`) in the vendored `third_party/doctest/doctest.h`, in `String::operator+=`. Whether it is a true positive is not settled [?]: the flagged read follows the line that replaces the freed pointer [I]. doctest runs only in host tests and is never in the firmware. The alert is the owner's to dismiss or keep, and the header stays as vendored ([PROVENANCE](../third_party/PROVENANCE.md)).
- **Whole-tree analyses of the merged code** exist since 2026-12-13: the weekly run analysed `main` at `e3cae1a`, and the push of `911f512` (PR #16's merge) was analysed in C/C++, Python and Actions. Each C/C++ analysis has one result and the Python and Actions analyses none: the doctest alert above is still the only open alert, at `third_party/doctest/doctest.h` line 3705 at `911f512` [V: the code-scanning API, read 2026-12-14]. Upstream, [doctest issue 842](https://github.com/doctest/doctest/issues/842) reports the same code; it was closed as not planned on 2025-12-31, after a contributor's comment that it looks like a false positive [V: the issue, read 2026-12-14]. The latest release, [v2.5.3](https://github.com/doctest/doctest/releases/tag/v2.5.3) (2026-07-06), has the same `String::operator+=` apart from formatting [V, compared 2026-12-14], so upgrading likely wouldn't change the alert [I].
- **What a pull request's analysis covers:** it extracts the whole tree but reports only what lies in the pull request's changes: on PR #16 it said "Persisted 89 diff range(s) across 14 file(s)" and found nothing there, in C/C++ or Python [V: its run log].

## Firmware in CI

**Decision (2026-12-10):** build the firmware in CI on Linux, build only, in its own workflow. Nothing is uploaded.

**Amended (2026-12-11, pre-hardware closeout):**
- The workflow runs on every pull request and push to `main`, and builds when its own classification says the change can affect the firmware.
- `firmware gate` always reports, so it can be required ([Check names](#check-names)).
- Each build also proves the engine guard (closeout N3). With the libraries installed, it points the engine link at a copy of `engine/` outside the checkout, and the build must refuse it before compiling.
- The build itself stays unrequired.

**Amended (2026-12-19, compiled role packages):**
- The same job also builds the compiled-content environments, `cardputer-d2` and `cardputer-d2-diag`, so their image and symbol gates run on every change that can affect the firmware. They differ from the default environments only by `TANDEM_COMPILED_ROLES` and the `-d2` version suffix ([firmware README](../firmware/cardputer/README.md)).
- The engine guard's pre-link check must have run four times. The report lists the four images.
- Not added, to keep the job small: a second clean build of the `cardputer-d2` image (the reproducibility settings are the same for every environment, and `cardputer` is rebuilt), another runner, or a job of its own. Job and check names are unchanged, so the required checks stay as they are.
- Two more environments compile the framework and the engine twice more; the packages and the cache are shared. Expect a few more minutes per build [I; the first runs will tell].

**Amended (2026-12-21, native firmware tests):**
- A `native` job runs the native firmware harness (`firmware/native-experiment`: the firmware's own sources on a virtual board) through CTest on Linux GCC: the scenarios, stage C fast on the TOML and compiled-content test builds, and the unit tests, reported through `junit_gate.py` with every test name required.
- **When it runs:** its own decision, `native` from `firmware_gate.py classify`. It runs whenever the build runs, and for any changed path it reads (`NATIVE_READS`: the engine, `platform/host`, `platform/headless`, `third_party`, the firmware, its workflow job and `junit_gate.py`), so narrowing what the build reads can't stop it. That includes a change that touches only adventure content (`content/`: the scenarios and stage C play `content/example` and `content/lighthouse`) or the harness (`firmware/native-experiment/`). Documentation alone runs neither. The PlatformIO build reads nothing under `firmware/native-experiment/` (`platformio.ini`, its extra scripts and the engine's `library.json` name nothing there), so a harness-only change no longer builds the firmware; the build still runs for everything it reads.
- **Informational:** it is not in the `firmware gate`'s needs, so a failure never blocks a merge. After some weeks without an unexplained failure, the owner decides whether the gate should need it.
- **A flaky test:** a CTest test runs a whole suite, and nothing selects single cases, so a nondeterministic failure takes that whole CTest test out of CI until it is fixed: `ctest -E <name>` in the job and its `--require` dropped, in the same change, with a tracking issue.
- It builds no firmware image and installs only the pinned libraries (`pio pkg install -e cardputer --skip-dependencies`: no toolchains), so it neither restores nor saves the PlatformIO cache. Its build folder is never cached.
- Never in CI: the mutation checks, the suites' negative controls and stage C deep; they run on demand before a check changes.
- Cost: on the development Mac the library install takes about 50 s, the build about 10 s and the tests about 140 s [V, 2026-12-22]. On a runner the job took 271 s per workflow run, and a pull request gets one run per push: the library install 51 s, SDL2 11 s, the build 40 s and the tests 157 s, with GCC 15.2.0 and CMake 4.5.1 [V, 2026-12-22, [run 51031604219](https://github.com/skwid138/tandem/actions/runs/51031604219)]. It runs beside the firmware build (363 s in that run), and the gate doesn't wait for it.

Why build it at all:

- Every PlatformIO build runs the firmware's own safety gates: the app-only image check, the Launcher slot budget and the audit that no flash-write, NVS, SD-format, Wi-Fi or Bluetooth start-up code is linked ([firmware README](../firmware/cardputer/README.md#what-every-build-checks)). CI is the only place they run automatically.
- The device compiles the engine with a different compiler and standard library (GCC 14 for Xtensa, libstdc++, C++20) than the desktop. That has broken the device build once already while every desktop check passed ([research notes](research/embedded-platform.md), the `std::quoted` clash at `6d97dfe`) [V].

Cost and size:

- The pinned packages for Linux are about 1.2 GB to download: the Xtensa toolchain 330 MB, the RISC-V toolchain 585 MB (the platform requires it), the ESP32-S3 libraries 86 MB, esptool 86 MB, the framework 49 MB, plus two debuggers [V: PlatformIO registry API, 2026-12-10, for the listed sizes; debugger sizes I]. Installed, they take about 5.4 GB on disk on the development Mac, more than half of it the RISC-V toolchain [V, measured]. PlatformIO's own download cache (`.cache/platformio/.cache`, about 1.2 GB) is left out of the GitHub cache.
- The workflow caches the installed packages (keyed on `platformio.ini`), roughly 1–1.5 GB compressed [I]. GitHub keeps 10 GB of caches per repository by default and removes entries not used for 7 days, so this workflow, which runs only on some changes, will often start cold. A pull request's cache belongs to its merge ref; it can read `main`'s cache but never write it [V: [Dependency caching reference](https://docs.github.com/en/actions/reference/workflows-and-actions/dependency-caching), 2026-12-10].
- Time: in the maintainer's comparable lab workflow, restoring a 1.09 GB PlatformIO cache took 12–19 s on Linux and a cold install of the packages about 2 minutes [V: GitHub Actions runs of that workflow, 2026-12-04 to 2026-12-08]. This firmware is smaller than that lab's, so a run should take about 5–10 minutes cold and less with the cache, including the second build [I; the first real runs will tell].
- Money: standard GitHub-hosted runners are free in public repositories [V: [GitHub Actions billing](https://docs.github.com/en/billing/concepts/product-billing/github-actions), 2026-12-10].

Reproducibility:

- PlatformIO Core 6.2.0 and its 22 dependencies are locked with hashes in `firmware/cardputer/requirements-pio.txt`, resolved for every platform from `requirements-pio.in` as of 2026-12-10T18:00Z, which reproduces the venv the recorded firmware builds used, package for package. Dependabot doesn't watch this lock: PlatformIO is pinned on purpose, together with the research notes. Refresh it by hand, with the command at the top of the file and a new `--exclude-newer` date, when PlatformIO is upgraded or one of its dependencies has a security fix.
- `scripts/reproducible.py` sets `SOURCE_DATE_EPOCH` to the commit time and maps build paths, and the version string `X.Y.Z+g<commit>` is part of the image. The workflow builds the `cardputer` image twice from clean on the same runner and fails unless the two are byte-identical. It also fails on a `.dirty` version.
- A CI digest is **not** expected to match the digests recorded on the development Mac: a pull request builds GitHub's merge commit, so the version string differs, and toolchain packages for other hosts embed their own paths [S: the maintainer's cardputer-lab `research/meshcore-builds/README.md`]. CI therefore checks rebuild stability on Linux, not equality with the Mac.

Why the build itself is not a required check, and not more:

- *(Written when no firmware check was required. Since 2026-12-12 `firmware gate` is required, and it fails when a needed build fails, so the outage below now blocks the merge of a firmware-affecting pull request until the workflow is re-run. Documentation and content changes still skip the build.)* It depends on the PlatformIO registry, PyPI and GitHub being reachable; an outage there says nothing about the change, and should not block a merge.
- A path-filtered workflow can't be a required check (see [Check names](#check-names)): hence the always-reporting `firmware gate`.
- No macOS firmware build: the digests already differ by host, macOS runners are slower to start, and the development Mac builds the firmware anyway.
- No artifacts: a downloadable `firmware.bin` from CI would look like a release. Writing firmware to a device stays an owner action ([hardware validation plan](hardware-validation-plan.md)).

Limits: until the first real runs, everything about this workflow on GitHub (download times, cache size, the Linux rebuild being byte-identical) was expected, not measured [I]. **Measured since (2026-12-12):** on the push of `e3cae1a` to `main` ([run 49030664806](https://github.com/skwid138/tandem/actions/runs/49030664806)) the cache missed, the build job took about 4.5 minutes and saved a 1.15 GB cache (`platformio-Linux-X64-4e9e9a7e…`); the next run restored it and built in about 3 minutes ([run 49030941616](https://github.com/skwid138/tandem/actions/runs/49030941616)). Both rebuilt the game byte-identically on the runner [V].
