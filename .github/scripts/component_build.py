"""Run the pinned submodule build recipes in disposable copies.

These jobs do not support workflow_call. Only their literal shell steps are
supported here. Checkout, setup-dotnet and artifact handling belong to the caller.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess

import yaml

ROOT = Path(__file__).resolve().parents[2]
RECIPES = {
    "iris": ("drivers/QcomIris", "ci.yml", "build-iris-mft-arm64x-x86"),
    "uefi": ("uefi/UEFI-sheng", "ci.yml", "build-uefi"),
    "winui3": ("drivers/NovatekTouch", "winui3-ci.yml", "publish"),
}


def recipe(component):
    path, workflow, job = RECIPES[component]
    source = ROOT / path
    config = yaml.safe_load((source / ".github/workflows" / workflow).read_text(encoding="utf-8"))
    build = config["jobs"][job]
    steps = []
    for step in build["steps"]:
        if step.get("uses") in ("actions/checkout@v4", "actions/setup-dotnet@v4", "actions/upload-artifact@v4"):
            continue
        if set(step) != {"name", "run"} or "${{" in step["run"]:
            raise ValueError(f"Unsupported {component} build step: {step.get('name')}")
        steps.append((step["name"], step["run"]))
    if not steps:
        raise ValueError(f"No shell steps in {workflow}")
    return source, build.get("env", {}), steps


def iris_cached_step(body):
    # The pinned recipe combines two compile-and-link commands with PE checks.
    # Skip only the reviewed prefix. Any new or edited command before the
    # boundary (including a new verification) falls back to the full recipe.
    compile_only, marker, checks = body.partition("ls -la out/iris-mft/")
    if marker and hashlib.sha256(compile_only.encode()).hexdigest() == (
        "46d656a514a4e9d6deb93500f1dc51d7e4061fd9061d2f77ef8ed6921e4b28d5"
    ):
        return marker + checks
    return body


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("component", choices=RECIPES)
    args = parser.parse_args()
    source, env, steps = recipe(args.component)
    work = Path(os.environ["RUNNER_TEMP"]) / args.component
    # UEFI's checkout uses path: winuefi. The other workflows run at repo root.
    dest = work / "winuefi" if args.component == "uefi" else work
    # Restoring the two DLLs may already have created iris/out/iris-mft.
    iris_hit = args.component == "iris" and os.environ.get("IRIS_CACHE_HIT") == "true"
    shutil.copytree(source, dest, ignore=shutil.ignore_patterns(".git"),
                    dirs_exist_ok=args.component == "iris")
    for name, body in steps:
        print(f"::group::{name}", flush=True)
        if args.component == "winui3":
            script = work / "build.ps1"
            script.write_text("$ErrorActionPreference = 'Stop'\n" + body +
                              "\nif ($LASTEXITCODE) { exit $LASTEXITCODE }\n", encoding="utf-8")
            cmd = ["pwsh", "-NoProfile", "-File", str(script)]
        else:
            cmd = ["bash", "-e", "-c", iris_cached_step(body) if iris_hit else body]
        subprocess.run(cmd, cwd=work, env={**os.environ, **env}, check=True)
        if args.component == "iris":
            # GITHUB_PATH takes effect at the next Actions step, not in this process.
            env["PATH"] = "/opt/llvm-mingw/bin:" + os.environ["PATH"]
        print("::endgroup::", flush=True)


if __name__ == "__main__":
    main()
