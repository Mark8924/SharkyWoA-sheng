"""Exercise the actual composite shell steps without contacting Actions."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

try:
    import yaml
except ImportError:
    yaml = None

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / ".github/scripts"


@unittest.skipUnless(yaml, "Install PyYAML for workflow tests")
class BuildCache(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        action = yaml.safe_load((SCRIPTS / "cache/action.yml").read_text())
        self.steps = {s["id"]: s for s in action["runs"]["steps"]}

    def run_step(self, step, **env):
        output = self.work / "output"
        output.write_text("")
        subprocess.run(["bash", "-eo", "pipefail", "-c", self.steps[step]["run"]],
                       env={**os.environ, **env, "GITHUB_OUTPUT": str(output)},
                       cwd=self.work, check=True)
        return output.read_text().strip()

    def test_key_tracks_gitlinks_recipes_toolchain_and_remote_heads(self):
        def git(repo, *args):
            return subprocess.check_output(["git", "-c", "user.name=Test", "-c", "user.email=t@example.org",
                                            "-c", "commit.gpgsign=false", *args], cwd=repo, text=True).strip()

        remote = self.work / "upstream"
        remote.mkdir()
        for repo in (remote, self.work):
            git(repo, "init", "-q")
            git(repo, "commit", "--allow-empty", "-qm", "base")

        def key(version="clang-18"):
            return self.run_step("key", REPOS=str(remote), VERSION=version, KIND="modular",
                                 CACHE_PATHS="objects", RUNNER_OS="Linux", RUNNER_ARCH="X64")

        def bump():
            git(self.work, "update-index", "--add", "--cacheinfo", "160000",
                git(remote, "rev-parse", "HEAD"), "third-party")
            git(self.work, "commit", "-qm", "bump gitlink")

        bump()
        initial = key()
        self.assertEqual(initial, key())
        git(remote, "commit", "--allow-empty", "-qm", "moving branch")
        moved = key()
        bump()
        bumped = key()
        workflow = self.work / ".github/workflows/build.yml"
        workflow.parent.mkdir(parents=True)
        workflow.write_text("flags: -O2")
        git(self.work, "add", ".github")
        git(self.work, "commit", "-qm", "flags")
        self.assertEqual(len({initial, moved, bumped, key(), key("clang-19")}), 5)
        self.assertEqual(self.steps["restore"]["if"], "github.event_name == 'pull_request'")
        self.assertEqual(self.steps["cache"]["if"], "github.event_name != 'pull_request'")
        for step in ("cache", "restore"):
            self.assertNotIn("restore-keys", self.steps[step]["with"])

    def test_only_complete_exact_hits_skip_compilation(self):
        a, b = self.work / "a.dll", self.work / "b.dll"
        for exact, data, hit in (("true", b"B", True), ("false", b"B", False),
                                 ("true", b"", False), ("", b"B", False)):
            a.write_bytes(b"A")
            b.write_bytes(data)
            result = self.run_step("check", EXACT=exact, FILES="true", PATHS=f"{a}\n{b}")
            self.assertEqual(result, "hit=" + str(hit).lower())
            self.assertEqual((a.exists(), b.exists()), (hit, hit))

    def test_all_umd_gates_are_unconditional(self):
        jobs = yaml.safe_load((ROOT / ".github/workflows/adreno740-ci.yml").read_text())["jobs"]
        for job, config in jobs.items():
            if job in ("host-tests", "build-wddm-kmd-arm64"):
                continue
            with self.subTest(job=job):
                steps = config["steps"]
                cache = next(s for s in steps if s.get("id") == "umd")
                for repo in cache["with"]["repos"].splitlines():
                    self.assertTrue(any(repo in s.get("run", "") for s in steps[:steps.index(cache)]))
                for path in cache["with"]["files"].splitlines():
                    self.assertTrue(path.endswith((".dll", ".json")))
                gates = [s for s in steps if "VERIFY_" in s.get("run", "")]
                self.assertTrue(gates)
                for gate in gates:
                    self.assertNotIn("if", gate)
                self.assertNotIn("if", steps[-1])

    def test_iris_only_skips_known_compile_commands(self):
        with patch.object(sys, "path", [str(SCRIPTS), *sys.path]):
            import component_build
        _, _, steps = component_build.recipe("iris")
        install, build = (body for _, body in steps)
        cached = component_build.iris_cached_step
        self.assertEqual(cached(install), install)
        self.assertEqual(cached(build), build[build.index("ls -la out/iris-mft/"):])
        changed = "new-check\n" + build
        self.assertEqual(cached(changed), changed)
        subprocess.run(["bash", "-n"], input=cached(build), text=True, check=True)

    def test_win_cc_passes_arguments_intact(self):
        for name in ("clang-18", "ccache"):
            exe = self.work / name
            exe.write_text('#!/bin/sh\nprintf "%s\\n" "${0##*/}" "$@"\n')
            exe.chmod(0o755)
        for args, cached in [(["-c", "two words.c"], True), (["-c", "file.S"], False),
                             (["-c", "-ivfsoverlay", "wdk.json", "audio.cpp"], False),
                             (["-c", "-include-pch", "a.pch", "a.c"], False), (["-shared"], False)]:
            output = subprocess.check_output([SCRIPTS / "ccache-clang.sh", *args], text=True,
                                             env={**os.environ, "PATH": f"{self.work}:{os.environ['PATH']}"})
            self.assertEqual(output.splitlines(), (["ccache"] if cached else []) + ["clang-18", *args])
