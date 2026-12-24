"""The 3D smoke test: a body-only edit of the Samples game builds from a copy of its game root, a failed game build
keeps the last good module, and Raven3DSmoke (scripts/Smoke3D.cpp) runs the game on the engine session with that
module under Vulkan validation. --default-launch runs the live check (Test-Live3D.py) instead."""

import argparse
import hashlib
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import uuid

import RavenHost as host
from RavenHost import check

ROOT = Path(__file__).resolve().parent.parent
# The live check owns the rule for which log lines are problems.
diagnostics = runpy.run_path(str(ROOT / "scripts/Test-Live3D.py"))["diagnostics"]
ORIGINAL_RULE = "return collected == total;"
CHANGED_RULE = "return collected + 1 >= total;"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def isolate_recipe(recipe, runtime, game_source, game_build, variant):
    """The generated game build recipe, pointed at a copied game root, its own build folder and output folder."""
    replacements = (
        (f"set(game_root [==[{(ROOT / 'Games/Samples').as_posix()}]==])", f"set(game_root [==[{game_source.as_posix()}]==])"),
        (f"set(build_directory [==[{(runtime / 'GameBuild/Samples').as_posix()}]==])",
         f"set(build_directory [==[{game_build.as_posix()}]==])"),
        (f"-DRAVEN_GAME_OUTPUT={runtime.as_posix()}]==]", f"-DRAVEN_GAME_OUTPUT={variant.as_posix()}]==]"),
    )
    for old, new in replacements:
        recipe = recipe.replace(old, new)
        check(new in recipe, "Could not isolate the generated game build recipe.")
    return recipe


def build_game(recipe_file, log):
    with log.open("wb") as output:
        return subprocess.run(["cmake", "-P", str(recipe_file)], stdout=output, stderr=subprocess.STDOUT).returncode


def main():
    host.require_driver()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("preset", nargs="?", choices=host.PRESETS, default=host.DEBUG)
    parser.add_argument("--default-launch", action="store_true", help="Run the live check (Test-Live3D.py) instead")
    args = parser.parse_args()
    if args.default_launch:
        sys.exit(subprocess.run([sys.executable, str(ROOT / "scripts/Test-Live3D.py"), args.preset]).returncode)

    build = ROOT / "out/build" / args.preset
    runtime = build / "RavenEngine"
    check((build / "CMakeCache.txt").exists(), f"Configure {args.preset} first (cmake --preset {args.preset}).")
    check(subprocess.run(["cmake", "--build", str(build), "--target", "Raven3DSmoke"]).returncode == 0,
          f"Could not build the {args.preset} smoke test.")

    scratch = ROOT / "out/validation/smoke-3d" / f"{args.preset}-{uuid.uuid4().hex}"
    source, variant, game_build, probe = (scratch / name for name in ("source", "variant", "game-build", "probe"))
    for folder in (source, variant, probe):
        folder.mkdir(parents=True)
    print(f"Smoke artifacts are under {scratch}", flush=True)

    # The engine contract stays the repository's; a body-only edit of the Samples game builds from a copy of its
    # game root (docs/DataModelDesign.md, FD-17).
    shutil.copytree(ROOT / "Games/Samples", source / "Samples")
    recipe = (runtime / "GameBuild/Samples/BuildGame.cmake").read_text(encoding="utf-8")
    recipe_file = scratch / "BuildGame.cmake"
    recipe_file.write_text(isolate_recipe(recipe, runtime, source / "Samples", game_build, variant), encoding="utf-8")

    game_source = source / "Samples/Source/Interaction.cpp"
    body = game_source.read_bytes()
    check(ORIGINAL_RULE.encode() in body, "The collection rule used by this smoke test moved.")
    edited = body.replace(ORIGINAL_RULE.encode(), CHANGED_RULE.encode())
    game_source.write_bytes(edited)
    module = variant / host.game_module("Samples")
    check(build_game(recipe_file, scratch / "edited-build.log") == 0 and module.exists(),
          f"The edited game module did not build. See {scratch / 'edited-build.log'}.")
    built = digest(module)
    try:
        game_source.write_bytes(b"#error intentional smoke build failure\n" + edited)
        failed = scratch / "failed-build.log"
        check(build_game(recipe_file, failed) != 0 and digest(module) == built,
              "A failed game build did not preserve the last successful module.")
        check(b"intentional smoke build failure" in failed.read_bytes(),
              f"The build failed before reaching the intentional compiler error. See {failed}.")
    finally:
        game_source.write_bytes(edited)

    env = dict(os.environ, VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation", VK_LAYER_VALIDATE_SYNC="1")
    log = scratch / "smoke.log"
    with log.open("wb") as output:
        status = subprocess.run([str(host.executable(runtime, "Raven3DSmoke")), str(probe), str(module)], env=env,
                                stdout=output, stderr=subprocess.STDOUT).returncode
    text = log.read_bytes()
    sys.stdout.write(text.decode(errors="replace"))
    check(status == 0 and not diagnostics(text, False),
          f"3D smoke failed. See {log}.")


if __name__ == "__main__":
    main()
