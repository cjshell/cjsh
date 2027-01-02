#!/usr/bin/env python3

# test_ci.py
#
# This file is part of cjsh, CJ's Shell
#
# MIT License
#
# Copyright (c) 2027 Caden Finley
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.

"""Check CI jobs and triggers."""

import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[2]


class WorkflowTests(unittest.TestCase):
    def test_linux_lint(self):
        workflow = (ROOT / ".github/workflows/ci.yml").read_text()
        lint = workflow.split("\n  lint:\n")[1].split("\n  build-sanitizers:")[0]
        self.assertIn("runs-on: ubuntu-24.04", lint)
        for tool in ("clang-format-23", "clang-tidy-23"):
            self.assertIn(tool, lint)

    def test_uninstrumented_dialect_comparisons(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text()
        conformance = ci.split("\n  conformance:\n")[1].split("\n  build-macos:")[0]
        self.assertIn("runner: [ubuntu-24.04]", conformance)
        self.assertIn("cmake --preset release -DCJSH_DIALECTS=all", conformance)
        self.assertIn("CJSH_REQUIRE_DIALECT_REFERENCES: '1'", conformance)
        self.assertIn(r"-R '\.differential(\.|$)'", conformance)
        self.assertIn("cmake --preset minimal -DCJSH_DIALECTS=all", ci)

    def test_compiler_cache_and_conformance_caching(self):
        action = (ROOT / ".github/actions/ccache/action.yml").read_text(encoding="utf-8")
        for needle in (
            "ccache-$VERSION-darwin",
            "ccache-$VERSION-linux-x86_64-musl-static",
            "ccache-$VERSION-linux-aarch64-musl-static",
            "DARWIN_SHA256:",
            "LINUX_X86_64_SHA256:",
            "LINUX_AARCH64_SHA256:",
            "ccache -z",
        ):
            self.assertIn(needle, action)

        ci = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        sanitizers = ci.split("\n  build-sanitizers:\n")[1].split("\n  fuzz-parser:\n")[0]
        self.assertIn("name: Linux Clang ASan and UBSan", sanitizers)
        self.assertIn("uses: ./.github/actions/ccache", sanitizers)
        self.assertIn("key: linux-clang-sanitizers", sanitizers)
        self.assertIn("ctest --preset ci-linux-clang-debug --parallel 4 -E '^build_system_configuration_tests$'", sanitizers)
        self.assertIn("uses: ./.github/actions/store-ccache", sanitizers)

        for job_name, next_job, expected_key in (
            ("runtime-coverage", "lint", "key: coverage"),
            ("fuzz-parser", "conformance", "key: linux-clang-fuzzers"),
            ("conformance", "build-macos", "key: linux-conformance-${{ matrix.dialect }}"),
            ("build-linux-gnu", "build-linux-gnu-arm64", "key: linux-gnu-${{ env.EXPECTED_MACHINE }}"),
            ("build-minimal", None, "key: linux-minimal"),
        ):
            block = ci.split(f"\n  {job_name}:\n")[1]
            if next_job is not None:
                block = block.split(f"\n  {next_job}:\n")[0]
            self.assertIn("uses: ./.github/actions/ccache", block, job_name)
            self.assertIn(expected_key, block, job_name)
            self.assertIn("uses: ./.github/actions/store-ccache", block, job_name)

        for job_name, next_job in (("runtime-coverage", "lint"), ("conformance", "build-macos")):
            block = ci.split(f"\n  {job_name}:\n")[1].split(f"\n  {next_job}:\n")[0]
            self.assertIn("key: conformance-${{ runner.os }}-${{ runner.arch }}-${{ hashFiles('tests/conformance/PINS') }}", block)
            self.assertLess(block.index("Restore pinned conformance suites"), block.index("Prepare pinned conformance suites"))

    def test_merge_queue_caches_reach_master(self):
        # Only the same queue branch can restore a cache that a merge queue run saves.
        action = (ROOT / ".github/actions/ccache/action.yml").read_text(encoding="utf-8")
        saves = re.findall(r"if: (.*)\n +uses: actions/cache(/restore)?@", action)
        self.assertEqual(
            saves,
            [("github.event_name == 'merge_group'", "/restore"), ("github.event_name != 'merge_group'", "")],
        )

        store = (ROOT / ".github/actions/store-ccache/action.yml").read_text(encoding="utf-8")
        self.assertIn("run: ccache -s", store)
        self.assertEqual(store.count("if: github.event_name == 'merge_group'"), 2)
        # A failed hand-over must not block a merge.
        self.assertEqual(store.count("continue-on-error: true"), 2)
        self.assertIn("&& steps.archive.outcome == 'success'", store)
        self.assertIn("name: ccache-${{ inputs.key }}", store)

        ci = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        setups = re.findall(r"uses: \./\.github/actions/ccache\n +with:\n +key: (.+)", ci)
        stores = re.findall(r"uses: \./\.github/actions/store-ccache\n +with:\n +key: (.+)", ci)
        self.assertTrue(setups)
        self.assertEqual(ci.count("uses: ./.github/actions/ccache"), len(setups))
        self.assertEqual(setups, stores)

        refresh = (ROOT / ".github/workflows/compiler-cache.yml").read_text(encoding="utf-8")
        self.assertIn("  push:\n    branches: [master]", refresh)
        # A documentation merge must not cancel the refresh for the code merge before it.
        self.assertNotIn("concurrency:", refresh)
        # Never save entries from a pull request run on master.
        self.assertIn("runs?event=merge_group&head_sha=$commit", refresh)
        self.assertIn("    permissions:\n      actions: read\n      contents: read\n    strategy:", refresh)
        # A documentation merge has no cache, so each later step must wait for a found run.
        steps = refresh.split("    steps:\n")[1].split("      - name: ")[2:]
        self.assertEqual(len(steps), 3)
        for step in steps:
            self.assertIn("\n        if: steps.find.outputs.run\n", step)
        self.assertIn("name: ccache-${{ matrix.key }}", refresh)
        self.assertIn("key: ccache-${{ matrix.key }}-${{ github.sha }}", refresh)

        # These jobs run in the merge queue. Each template needs its values there.
        queue_values = {
            "${{ env.TARGET }}": ["macos-arm64"],
            "${{ env.EXPECTED_MACHINE }}": ["x86_64"],
            "${{ matrix.dialect }}": ["native", "posix"],
        }
        expected = []
        for key in setups:
            template = re.search(r"\$\{\{.*?\}\}", key)
            values = queue_values[template[0]] if template else [""]
            expected += [key.replace(template[0], value) if template else key for value in values]
        matrix = refresh.split("      matrix:\n")[1].split("    steps:\n")[0]
        linux, macos = matrix.split("        include:\n")
        linux_keys = re.findall(r"^ +- (\S+)$", linux, re.MULTILINE)
        macos_keys = re.findall(r"- key: (\S+)\n +runner: macos-", macos)
        self.assertEqual(sorted(linux_keys + macos_keys), sorted(expected))
        self.assertTrue(all(key.startswith("linux-") for key in linux_keys))

    def test_find_the_merge_queue_cache(self):
        refresh = (ROOT / ".github/workflows/compiler-cache.yml").read_text(encoding="utf-8")
        find = refresh.split("        id: find\n")[1].split("      - name: ")[0]
        self.assertIn("BEFORE: ${{ github.event.before }}", find)
        script = textwrap.dedent(find.split("        run: |\n")[1])
        # The stub gives the commits of the push, a queue run for each commit, and an artifact for some runs.
        stub = """#!/bin/sh
            case "$2" in
            repos/o/r/compare/base...head) echo "$COMMITS" ;;
            *"/ci.yml/runs?event=merge_group&head_sha="*) [ "${2##*=}" = direct ] || echo "run-${2##*=}" ;;
            repos/o/r/actions/runs/run-*/artifacts\\?name=ccache-linux-minimal)
                case "$2" in *run-code*) echo 7 ;; esac ;;
            *) exit 1 ;;
            esac
            """
        for commits, run in (
            ("code", "run-code"),
            ("docs", None),
            ("direct", None),
            ("docs code", "run-code"),
            ("docs code2 code1", "run-code2"),
            ("direct docs code", "run-code"),
        ):
            with self.subTest(commits=commits), tempfile.TemporaryDirectory() as directory:
                gh = Path(directory, "gh")
                gh.write_text(stub, encoding="utf-8")
                gh.chmod(0o755)
                output = Path(directory, "output")
                output.touch()
                result = subprocess.run(
                    ["bash", "-e", "-c", script],
                    env={
                        "PATH": f"{directory}:{os.environ['PATH']}",
                        "BEFORE": "base",
                        "COMMITS": commits.replace(" ", "\n"),
                        "GITHUB_OUTPUT": str(output),
                        "GITHUB_REPOSITORY": "o/r",
                        "GITHUB_SHA": "head",
                        "KEY": "linux-minimal",
                    },
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(output.read_text(), f"run={run}\n" if run else "")
                self.assertEqual("::notice::" in result.stdout, run is None)

    def test_fuzzers_get_the_known_inputs(self):
        # libFuzzer runs each seed first, so a regression for a known input fails each time.
        ci = (ROOT / ".github/workflows/ci.yml").read_text(encoding="utf-8")
        job = ci.split("\n  fuzz-parser:\n")[1].split("\n  conformance:\n")[0]
        loop = re.search(r"for corpus in ([a-z ]+); do\n(.*?)\n +done\n", job, re.DOTALL)
        self.assertEqual(loop[1].split(), ["parser", "validation", "pattern"])
        self.assertIn('cp tests/fuzz/corpus/* "build/fuzz-corpus-$corpus/"', loop[2])
        self.assertIn('"build/fuzz-corpus-$name"', job)
        for name in loop[1].split():
            self.assertRegex(job, rf"\n +fuzz {name} \d+ &")

        maintenance = (ROOT / ".github/workflows/maintenance.yml").read_text(encoding="utf-8")
        for name in loop[1].split():
            self.assertRegex(
                maintenance,
                rf"- target: {name}_fuzzer\n +max_len: '\d+'\n +seeded: 'true'\n",
            )

        # libFuzzer cuts a seed at max_len. The fuzzer then does not run the known input.
        limit = int(re.search(r"\n +fuzz pattern (\d+) &", job)[1])
        seeds = list((ROOT / "tests/fuzz/corpus").glob("pattern-*"))
        self.assertTrue(seeds)
        for seed in seeds:
            self.assertLessEqual(seed.stat().st_size, limit, seed.name)

    def test_platform_schedule(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text()
        self.assertNotIn("\n  push:", ci)
        self.assertIn("    - cron: '37 6 * * *'", ci)
        self.assertIn("  workflow_dispatch:", ci)
        # The merge queue runs the same checks as a pull request. A missing trigger blocks every merge.
        self.assertIn("\n  merge_group:\n    types: [checks_requested]\n", ci)
        review = "contains(fromJSON('[\"pull_request\", \"merge_group\"]'), github.event_name)"
        self.assertIn(f"\n  changes:\n    if: {review}\n", ci)
        self.assertIn("BASE: ${{ github.event.pull_request.base.sha || github.event.merge_group.base_sha }}", ci)
        self.assertNotRegex(ci, r"github\.event_name [!=]= 'pull_request'")
        self.assertIn("if: &platform ${{ !cancelled() && !inputs.source_ref && needs.changes.outputs.docs_only != 'true' }}", ci)
        self.assertIn(f"if: &extra ${{{{ !cancelled() && !inputs.source_ref && !{review} }}}}", ci)
        self.assertIn(f"{review} && '120' || '600'", ci)
        for target, condition in (
            ("macos-x86_64", "&extra"),
            ("macos-arm64", "&platform"),
            ("linux-gnu-x86_64", "*platform"),
            ("linux-musl-x86_64", "*platform"),
            ("macos-universal2", "*extra"),
            ("linux-gnu-arm64", "*extra"),
            ("linux-musl-arm64", "*extra"),
            ("windows-wsl2-ubuntu-24.04-x86_64", f"${{{{ !{review} }}}}"),
        ):
            job = ci.split(f"    name: Test {target}\n")[1].split("    runs-on:")[0]
            self.assertIn(f"    if: {condition}", job)

    def test_release_checks(self):
        release = (ROOT / ".github/workflows/release.yml").read_text()
        self.assertIn("uses: ./.github/workflows/ci.yml", release)
        self.assertIn("source_ref: ${{ needs.prepare.outputs.source_ref }}", release)
        self.assertIn("      - checks", release.split("  assemble:\n")[1].split("    runs-on:")[0])

    def test_isocline_sync(self):
        workflow = (ROOT / ".github/workflows/request-isocline.yml").read_text()
        self.assertIn("branches: [master]", workflow)
        self.assertIn("paths: ['cjsh-isocline/**']", workflow)
        self.assertIn("environment: isocline-publish", workflow)
        self.assertIn("github.ref == 'refs/heads/master'", workflow)
        self.assertIn("if: steps.verify.outputs.tag != ''", workflow)
        self.assertIn('HEAD:refs/heads/publish/$TAG', workflow)
        sync = workflow.split("bash tools/prepare-mirror.sh master")[1]
        self.assertIn("git diff --cached --quiet", sync)
        self.assertIn("HEAD:refs/heads/sync/cjsh-", sync)
        self.assertNotIn("refs/heads/main", sync)
        self.assertNotIn("refs/tags/", sync)

    def test_docs_publish_only_static_files(self):
        workflow = (ROOT / ".github/workflows/deploy-docs.yml").read_text()
        build, deploy = workflow.split("\n  deploy:\n")
        self.assertNotIn("contents: write", build)
        self.assertIn("contents: write", deploy)
        self.assertIn("--require-hashes", build)
        self.assertIn("name: docs-site", build)
        self.assertIn("name: docs-site", deploy)
        for command in ("checkout@", "pip install", "mkdocs", "npm "):
            self.assertNotIn(command, deploy)
        self.assertIn("runtime-manifest.sh", build)
        self.assertIn("needs.check.outputs.runtime", deploy)
        self.assertLess(deploy.index("sha256sum"), deploy.index("git init"))

    def assert_signed_alpine_packages(self, text):
        # Alpine deletes old revisions, so an exact version or file stops the build later.
        self.assertRegex(text, r"alpine:[^ @]+@sha256:[a-f0-9]{64}")
        self.assertNotIn("--allow-untrusted", text)
        self.assertNotIn("dl-cdn.alpinelinux.org", text)
        installs = re.findall(r"apk add (.+)", text)
        self.assertEqual(len(installs), 1)
        self.assertRegex(installs[0], r"^--no-cache( [a-z][a-z0-9+-]*)+$")

    def test_playground_packages(self):
        source = ROOT / ".github/scripts/playground"
        dockerfile = (source / "Dockerfile").read_text()
        self.assertNotIn("apt-get update", dockerfile)
        self.assertEqual(dockerfile.count("RUN --network=none"), 1)
        self.assertLess(dockerfile.index("sha256sum -c"),
                        dockerfile.index("apt-get --no-install-recommends -y install /packages/*.deb"))
        self.assert_signed_alpine_packages(dockerfile)
        for arch in ("debian-amd64", "debian-arm64"):
            packages = (source / f"{arch}.sha256").read_text().splitlines()
            self.assertTrue(packages)
            names = set()
            for line in packages:
                self.assertRegex(line, r"^[0-9a-f]{64}  https://[a-z.-]+/[a-zA-Z0-9_+.~/-]+\.deb$")
                name = line.rsplit("/", 1)[1]
                self.assertNotIn(name, names)
                names.add(name)

    def test_playground_downloads(self):
        source = ROOT / ".github/scripts/playground"
        dockerfile = (source / "Dockerfile").read_text()
        # These small servers do not always answer, so a single ADD request is not sufficient.
        self.assertNotRegex(dockerfile, r"ADD [^\n]*\\\n +https://(www\.)?(busybox\.net|seabios\.org)")
        calls = re.findall(r"RUN sh /download\.sh [0-9a-f]{64} (\S+)((?: \\\n +https://\S+)+)",
                           dockerfile)
        self.assertEqual([name for name, _ in calls],
                         ["busybox-1.38.0.tar.bz2", "seabios-1.16.2.tar.gz"])
        for name, urls in calls:
            self.assertGreaterEqual(len(set(re.findall(r"https://([^/]+)/", urls))), 3, name)

        def download(answers):
            """Give one answer for each request: None fails, and text is the content."""
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                for number, answer in enumerate(answers, 1):
                    if answer is not None:
                        (root / f"answer{number}").write_text(answer)
                (root / "wget").write_text(
                    "#!/bin/sh\n"
                    'for last; do :; done; echo "$last" >>"$ROOT/log"\n'
                    'while [ "$1" != -O ]; do shift; done\n'
                    'cat "$ROOT/answer$(grep -c . "$ROOT/log")" >"$2" 2>/dev/null\n'
                )
                (root / "sleep").write_text("#!/bin/sh\n")
                # macOS has no timeout command. The image has one.
                (root / "timeout").write_text('#!/bin/sh\nshift\nexec "$@"\n')
                for name in ("wget", "sleep", "timeout"):
                    (root / name).chmod(0o755)
                result = subprocess.run(
                    ["sh", str(source / "download.sh"), hashlib.sha256(b"good").hexdigest(),
                     str(root / "file"), "first", "second"],
                    env={"PATH": f"{root}:{os.environ['PATH']}", "ROOT": directory},
                    capture_output=True, text=True, timeout=60, check=False,
                )
                saved = (root / "file").read_text() if (root / "file").exists() else None
                return result.returncode, saved, (root / "log").read_text().split()

        self.assertEqual(download(["good"]), (0, "good", ["first"]))
        self.assertEqual(download([None, "good"]), (0, "good", ["first", "second"]))
        self.assertEqual(download(["changed", "good"]), (0, "good", ["first", "second"]))
        self.assertEqual(download([None, None, "good"]), (0, "good", ["first", "second", "first"]))
        status, saved, log = download(["changed"] * 6)
        self.assertNotEqual(status, 0)
        self.assertIsNone(saved)
        self.assertEqual(log, ["first", "second"] * 3)

    def test_playground_runtime_manifest(self):
        script = ROOT / ".github/scripts/playground/runtime-manifest.sh"
        with tempfile.TemporaryDirectory() as directory:
            def manifest():
                return subprocess.run(["bash", str(script), directory], capture_output=True,
                                      text=True, timeout=10)

            root = Path(directory)
            for name in ("busybox-1.38.0.tar.bz2", "busybox-LICENSE", "busybox.config", "bzImage",
                         "initrd.gz", "libv86.mjs", "linux-source.tar.xz", "seabios-1.16.2.tar.gz",
                         "seabios.bin", "seabios.config", "state.v86zst", "v86-LICENSE", "v86-MIT",
                         "v86-fallback.wasm", "v86.wasm"):
                (root / name).write_text(name)
            original = manifest()
            self.assertEqual(original.returncode, 0, original.stderr)
            self.assertRegex(original.stdout.strip(), "^[a-f0-9]{64}$")
            (root / "initrd.gz").write_text("new")
            self.assertNotEqual(manifest().stdout, original.stdout)
            extra = root / ".extra"
            extra.touch()
            self.assertNotEqual(manifest().returncode, 0)
            extra.unlink()
            (root / "v86.wasm").unlink()
            self.assertNotEqual(manifest().returncode, 0)

    def test_linux_release_cpu_timings(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text()
        job = ci.split("\n  build-linux-gnu:\n")[1].split("\n  build-linux-gnu-arm64:\n")[0]
        self.assertIn("runs-on: ubuntu-22.04", job)
        self.assertIn("      - *checkout", job)
        self.assertIn("fetch-depth: 0", ci.split("- &checkout")[1].split("\n\n")[0])
        build, timing = job.split("      - name: Check release CPU timings")
        self.assertIn("cmake --build --preset release-artifact", build)
        check, artifact = timing.split("      - name: Preserve function and release timings")
        self.assertIn("if: env.EXPECTED_MACHINE == 'x86_64'", check)
        self.assertIn("BASE_SHA: ${{ github.event.pull_request.base.sha || github.event.merge_group.base_sha || 'origin/master' }}", check)
        self.assertIn("python3 tests/release_timing_ratchet.py --jobs 4 --output release-timings.csv", check)
        self.assertIn("if: always() && env.EXPECTED_MACHINE == 'x86_64'", artifact)
        self.assertIn("name: function-timings-linux-gnu-x86_64", artifact)
        self.assertIn("path: |\n            function-timings.csv\n            release-timings.csv", artifact)

    def test_musl_workspace(self):
        ci = (ROOT / ".github/workflows/ci.yml").read_text()
        job = ci.split("\n  build-linux-musl:\n")[1].split("\n  build-linux-musl-arm64:\n")[0]
        self.assertIn('-v "$GITHUB_WORKSPACE:/src:ro"', job)
        self.assertLess(job.index("cp -R /src/. /work/"), job.index("cmake --preset release-static"))
        self.assertIn("su-exec cjsh-test", job)

    def test_musl_build_inputs(self):
        workflow = (ROOT / ".github/workflows/release.yml").read_text()
        musl = workflow.split("\n  build-linux-musl:\n")[1].split("\n  assemble:\n")[0]
        self.assert_signed_alpine_packages(musl)

    def test_release_updates_packages(self):
        release = (ROOT / ".github/workflows/release.yml").read_text()
        job = release.split("\n  packages:\n")[1].split("\n\n")[0]
        self.assertIn("    needs: publish\n", job)
        self.assertIn("uses: ./.github/workflows/update-packages.yml", job)
        update = (ROOT / ".github/workflows/update-packages.yml").read_text()
        self.assertIn("repository: [homebrew-tap, packaging]", update)

    def test_dead_code_scan(self):
        maintenance = (ROOT / ".github/workflows/maintenance.yml").read_text()
        job = maintenance.split("\n  dead-code-and-docs:")[1].split("\n  ci-profile:")[0]
        # GCC ignores -Wunreachable-code. Automatic Release builds omit opt-in dialects.
        self.assertIn("-DCMAKE_C_COMPILER=clang ", job)
        self.assertIn("-DCMAKE_CXX_COMPILER=clang++ ", job)
        self.assertIn("-DCJSH_DIALECTS=all ", job)
        self.assertIn('-DCMAKE_CXX_FLAGS="-Wunused -Wunreachable-code"', job)

    def test_master_smoke(self):
        smoke = (ROOT / ".github/workflows/smoke.yml").read_text()
        self.assertIn("  push:\n    branches: [master]", smoke)
        self.assertIn("--target cjsh cjsh_test_runner", smoke)
        self.assertIn("ctest --preset release-artifact --no-tests=error", smoke)

    def test_readme_badge_tracks_master_head(self):
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        self.assertIn(
            "[![Tests](https://img.shields.io/github/check-runs/cjshell/cjsh/master?label=tests)]",
            readme,
        )

    def test_copyright_year_schedule(self):
        workflow = (ROOT / ".github/workflows/copyright-year.yml").read_text(encoding="utf-8")
        self.assertIn("    - cron: '15 0 1 1 *'", workflow)
        self.assertIn("  workflow_dispatch:", workflow)
        self.assertIn("HAS_COPYRIGHT_PR_TOKEN: ${{ secrets.COPYRIGHT_PR_TOKEN != '' }}", workflow)
        self.assertIn("--exclude .github/workflows", workflow)
        self.assertIn("python3 .github/scripts/update-copyright-year.py", workflow)
        self.assertIn('"+refs/heads/$branch:refs/remotes/origin/$branch"', workflow)
        self.assertIn('--force-with-lease="refs/heads/$branch:refs/remotes/origin/$branch"', workflow)
        self.assertIn('--force-with-lease="refs/heads/$branch:"', workflow)
        self.assertIn("gh pr create", workflow)
        self.assertIn("gh pr edit", workflow)

    def test_docs_only(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)

            def git(*args):
                return subprocess.check_output(["git", *args], cwd=root, text=True).strip()

            def docs_only(base):
                return subprocess.check_output(
                    ["sh", ROOT / ".github/scripts/ci-changes.sh", base], cwd=root, text=True
                ).strip()

            git("init", "-q")
            for name in ("README.md", "source.c"):
                (root / name).touch()
            git("add", ".")
            base = git("write-tree")
            (root / "README.md").write_text("Docs")
            (root / "docs").mkdir()
            (root / "docs/guide.md").touch()
            for rel in (
                "cjsh-core/README.md",
                "cjsh-isocline/README.md",
                "tests/README.md",
                "tests/posix/README.md",
                "tests/docs/check.py",
                "tools/README.md",
                ".github/ISSUE_TEMPLATE/bug_report.yml",
                ".github/maintenance/ROUTINES.md",
                ".github/pull_request_template.md",
            ):
                target = root / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text("docs\n")
            git("add", ".")
            self.assertEqual(docs_only(base), "docs_only=true")
            self.assertEqual(docs_only(""), "")
            self.assertEqual(docs_only("0" * 40), "")
            git("rm", "-q", "-f", "README.md")
            self.assertEqual(docs_only(base), "")
            git("restore", "--source", base, "--staged", "--worktree", "README.md")
            git("mv", "source.c", "docs/source.md")
            self.assertEqual(docs_only(base), "")
            (root / "source.c").write_text("int main(void) {}")
            git("add", ".")
            self.assertEqual(docs_only(base), "")
            git("restore", "--source", base, "--staged", "--worktree", "source.c")
            git("rm", "-q", "-f", "docs/source.md")
            (root / "LICENSE").write_text("MIT\n")
            git("add", "LICENSE")
            self.assertEqual(docs_only(base), "")
            git("rm", "-q", "-f", "LICENSE")
            (root / "docs/man").mkdir(parents=True, exist_ok=True)
            (root / "docs/man/cjsh.1").write_text(".TH CJSH 1\n")
            git("add", "docs/man/cjsh.1")
            self.assertEqual(docs_only(base), "")

    def test_external_actions_are_pinned_to_commit_shas(self):
        uses_pattern = re.compile(r"^\s*(?:-\s+)?uses:\s*(\S+)(.*)$")
        pinned_pattern = re.compile(
            r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_./-]+)?@[0-9a-f]{40}$"
        )
        version_comment_pattern = re.compile(r"^\s*#\s*v\d+\.\d+\.\d+\b")

        yaml_files = sorted((ROOT / ".github/workflows").glob("*.yml")) + sorted(
            (ROOT / ".github/actions").rglob("action.yml")
        )
        self.assertGreaterEqual(len(yaml_files), 6)

        external_count = 0
        for path in yaml_files:
            rel = path.relative_to(ROOT).as_posix()
            for line_number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                match = uses_pattern.match(line)
                if not match:
                    continue
                ref, trailing = match.groups()
                if ref.startswith("./"):
                    continue
                external_count += 1
                self.assertRegex(
                    ref,
                    pinned_pattern,
                    f"{rel}:{line_number}: external action must pin a full commit SHA: {ref}",
                )
                self.assertRegex(
                    trailing,
                    version_comment_pattern,
                    f"{rel}:{line_number}: pinned action must include a version comment: {line.strip()}",
                )

        self.assertGreater(external_count, 0)

    def test_dependabot_configuration(self):
        config_path = ROOT / ".github/dependabot.yml"
        self.assertTrue(config_path.is_file(), "Missing .github/dependabot.yml")
        config = config_path.read_text(encoding="utf-8")
        self.assertIn("\nversion: 2\n", config)
        self.assertIn('package-ecosystem: "github-actions"', config)
        self.assertIn('directory: "/"', config)
        self.assertIn('package-ecosystem: "pip"', config)
        self.assertIn('directory: "/docs"', config)
        self.assertIn('interval: "weekly"', config)
        self.assertTrue((ROOT / "docs/requirements.txt").is_file())

    def test_gitattributes_rules(self):
        attributes_file = ROOT / ".gitattributes"
        self.assertTrue(attributes_file.is_file(), "Missing .gitattributes")

        demo_svgs = sorted(
            path.relative_to(ROOT).as_posix() for path in (ROOT / "docs/src/demos").glob("*.svg")
        )
        self.assertGreater(len(demo_svgs), 0)
        self.assertTrue((ROOT / "docs/src/cjsh_recording.svg").is_file())

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.check_call(["git", "init", "-q"], cwd=root)
            (root / ".gitattributes").write_bytes(attributes_file.read_bytes())

            def check_attrs(*paths):
                output = subprocess.check_output(
                    ["git", "check-attr", "text", "eol", "linguist-generated", "--", *paths],
                    cwd=root,
                    text=True,
                )
                parsed = {}
                for line in output.splitlines():
                    path_str, attr, value = line.rsplit(": ", 2)
                    parsed.setdefault(path_str, {})[attr] = value
                return parsed

            lf_paths = [
                "tools/ci.sh",
                "tools/dev-setup.sh",
                "tools/setup-conformance.sh",
                "sample.cjsh",
                "tests/lint.py",
                "tests/fuzz/corpus/sample",
                "tests/shell/resources/sample.txt",
                "tests/conformance/baseline/oils-spec-cjsh-pass.txt",
            ]
            attrs = check_attrs(*lf_paths, "docs/src/cjsh_recording.svg", *demo_svgs)

            for path_str in lf_paths:
                self.assertEqual(attrs[path_str]["text"], "set", path_str)
                self.assertEqual(attrs[path_str]["eol"], "lf", path_str)

            for path_str in (
                "tests/conformance/baseline/oils-spec-cjsh-pass.txt",
                "docs/src/cjsh_recording.svg",
                *demo_svgs,
            ):
                self.assertEqual(attrs[path_str]["linguist-generated"], "set", path_str)

    def test_github_templates_and_ai_policy(self):
        contributing = (ROOT / "CONTRIBUTING.md").read_text(encoding="utf-8")
        self.assertIn("### AI-Assisted and Automated Contributions", contributing)
        self.assertIn(".github/pull_request_template.md", contributing)
        self.assertIn("Follow the build, lint, and test rules in this guide.", contributing)

        pr_template_path = ROOT / ".github/pull_request_template.md"
        self.assertTrue(pr_template_path.is_file(), "Missing .github/pull_request_template.md")
        pr_template = pr_template_path.read_text(encoding="utf-8")
        for heading in (
            "## Linked Issue",
            "## Summary",
            "## Local Checks",
            "## AI Assistance",
        ):
            self.assertIn(heading, pr_template)
        self.assertNotIn("## Checklist", pr_template)
        self.assertNotIn("- [ ]", pr_template)
        self.assertIn("CONTRIBUTING.md", pr_template)

        template_dir = ROOT / ".github/ISSUE_TEMPLATE"
        config_path = template_dir / "config.yml"
        self.assertTrue(config_path.is_file(), "Missing .github/ISSUE_TEMPLATE/config.yml")
        config_text = config_path.read_text(encoding="utf-8")
        self.assertIn("blank_issues_enabled: true", config_text)
        self.assertIn("https://github.com/cjshell/cjsh/security/advisories/new", config_text)
        self.assertIn("https://github.com/cjshell/cjsh/blob/master/CONTRIBUTING.md", config_text)

        expected_forms = {
            "bug_report.yml": "bug",
            "feature_request.yml": "enhancement",
            "documentation.yml": "documentation",
        }
        try:
            import yaml
        except ImportError:
            yaml = None

        if yaml is not None:
            parsed_config = yaml.safe_load(config_text)
            self.assertIsInstance(parsed_config, dict)
            self.assertTrue(parsed_config.get("blank_issues_enabled"))
            self.assertGreaterEqual(len(parsed_config.get("contact_links", [])), 1)

        for filename, expected_label in expected_forms.items():
            form_path = template_dir / filename
            self.assertTrue(form_path.is_file(), f"Missing {form_path.relative_to(ROOT)}")
            text = form_path.read_text(encoding="utf-8")
            self.assertRegex(text, r"(?m)^name:\s+\S+")
            self.assertRegex(text, r"(?m)^description:\s+\S+")
            self.assertRegex(text, rf"(?m)^\s*-\s+{re.escape(expected_label)}\s*$")
            self.assertRegex(text, r"(?m)^body:\s*$")
            if yaml is not None:
                parsed = yaml.safe_load(text)
                self.assertIsInstance(parsed, dict)
                self.assertIn(expected_label, parsed.get("labels", []))
                self.assertGreaterEqual(len(parsed.get("body", [])), 3)


if __name__ == "__main__":
    unittest.main()
