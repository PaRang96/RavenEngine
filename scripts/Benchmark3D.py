"""Generate and measure the 3D benchmark through the stock executable. RavenHost drives its window on each OS."""

import argparse
import csv
from itertools import product
import json
import math
import re
from pathlib import Path
import runpy
import shutil
import statistics
import subprocess
import tempfile
import time

import RavenHost as host
from RavenHost import check
from RavenSnapshot import copy_source_tree


ROOT = Path(__file__).resolve().parent.parent
SMOKE = runpy.run_path(str(ROOT / "scripts/Test-Live3D.py"))
SCENES = {
    100: "5f708ee7-8927-4b46-9434-20a5392eb2c4",
    500: "675da478-1d28-4440-8d75-4bccd9942c31",
    2000: "84d2e14b-30ba-4158-b3e4-dcfad32b35e0",
    4000: "b61438cc-321d-41da-b9ec-1d17b34d7357",
}
# Stress scenes (docs/GpuDrivenDesign.md, G6) are generated into each benchmark snapshot, never into Content.
STRESS = {
    10000: "3c5e1f0a-7d2b-4e61-9a84-1b0c6f2d9e31",
    50000: "8a41d7c2-5b9e-4f03-b6d1-2e7f90c4a358",
    100000: "d29f6b14-0c83-4a7e-8f52-6b1e3a9d07c4",
}
SCENE_IDS = {**SCENES, **STRESS}
# The sprite budget scenes (docs/RenderingContentDesign.md, B1): 10k quads and a control without
# them, generated into the snapshot like the stress scenes.
SPRITES = {
    10000: "5b0e9c3a-2f61-4d8e-a7c4-93e1d6f0b215",
    0: "c6f2a8d1-4e97-4b3c-8d05-7a1e9f3b6c42",
}
# Every generated scene also carries the Gallery's four transparency-demo sprites.
DEMO_SPRITES = 4
# The M8 showcase scenes (docs/VisualQualityDesign.md, V0), measured at the display's native resolution.
SHOWCASE = {
    "Overlook": "4a40e415-d516-4327-b91a-e9929d85f293",
    "Hall": "3c98e81c-66cb-472d-96a2-cf97d1bf1e36",
}
# The Battle scene's two cameras (docs/CrowdsDesign.md, CR0), generated into each report and never into Content.
BATTLE = {
    "high": "b1d5a0a4-6b0e-4c52-9a3f-5b7e0c2f41d8",
    "close": "e7c94f1b-28d6-4f7a-8e05-91a3d6b8c270",
    "middle": "5d0f3a92-c81e-4b67-9d24-7a6be1f0c935",
}
# The budget is for these two; `middle` is for looking at the crowd (--view middle measures it all the same).
BATTLE_MEASURED = ("high", "close")
BATTLE_UNITS = 5000
BATTLE_UNITS_WIDE = 10000
# Frozen units keep their places, so the meshes in view change by under 0.1% while the camera stands still; a key or a
# mouse drag that reaches the window moves it.
BATTLE_VIEW_DRIFT = .01
# The Battle scene's frame budget on slow frames, in ms (ROADMAP.md, Crowds). A GPU row adds up its passes within
# each frame; passes no row names, a new one included, count in the last row. Occlusion culling's passes are part of
# the depth and scene they cut (docs/CrowdsDesign.md, section 21).
BATTLE_GPU_BUDGET = (
    ("Skinning", ("Skinning",), .8),
    ("Depth and scene", ("Depth", "Occlusion", "Late depth", "Scene"), 5.5),
    ("Sun shadows", ("Shadows",), 2.0),
    ("GI: voxel copy", ("Voxels",), .5),
    ("GI: probes and reflections", ("Probes", "Screen probes", "Screen probe filter", "Probe light", "Reflections"), 2.0),
)
BATTLE_GPU_REST = 2.0
# Named passes a renderer leaves out, by the engine's switch that turns them off (and only then): occlusion culling's
# with --occlusion off, GI's gather's with --screen-probes off.
BATTLE_GPU_OPTIONAL = {"occlusion": {"Occlusion", "Late depth"}, "screen_probes": {"Screen probes", "Screen probe filter"}}
BATTLE_GPU_TOTAL = 14.0
BATTLE_CPU_BUDGET = (
    ("Simulation", lambda row: row["gameplay_ns"], 3.5),
    ("Animation", lambda row: row["animation_ns"], 1.0),
    ("Transforms and render-world sync", lambda row: row["scene_gather_ns"] - row["animation_ns"], 1.0),
    ("Preparation and recording", lambda row: row["render_prepare_ns"] + row["record_submit_ns"], 1.5),
)
BATTLE_CPU_REST = 1.0
BATTLE_CPU_TOTAL = 8.0
# The frame itself: the slowest 5% start within the first, the slowest 1% within the second (ROADMAP.md, Crowds, Exit).
BATTLE_FRAME = 16.6
# The budget is measured at this frame-rate cap (owner, 2026-12-28): on the laptop the CPU and the GPU share one power
# limit, and a GPU drawing frames as fast as it can halves the CPU's clock, so the CPU rows would read the throttle.
BATTLE_MAX_FPS = 75
BATTLE_FRAME_WORST = 20.0
# The frame and the two whole-frame rows must always pass. Of the rows that share a whole out, a quarter, rounded down,
# may go over their own budget (owner, 2026-12-28): the rows say where to look, the wholes say what players get.
BATTLE_ROWS_OVER = .25
# The Characters exit (docs/CharactersDesign.md, sections 3 and 6), generated into each report and never into Content:
# decision 1's 50 heavy characters; the same in the middle of the battle, for the record; and 5,000 crowd
# units that all play a graph, against as many that play one clip.
CHARACTERS = {
    "Cast": "9b7e2f54-3c08-4d6a-b1f7-50e8c4a2d913",
    "Cast-battle": BATTLE["middle"],
    "Graph-crowd": "27c5d9e1-84fa-4b32-9e60-d3a1f7b80c46",
    "Clip-crowd": "e1b86f02-5d7a-4c93-a4f8-6c09d2e7315b",
}
CHARACTER_FRAME = 16.6
CHARACTER_FRAME_WORST = 20.0
CHARACTER_ANIMATION = 1.0
CHARACTER_SKINNING = .8
# What the 5,000 graphs add to one simulation step.
GRAPH_STEP = .3
EXTENT = 1280, 720
RATE = .65
RELEASE = host.RELEASE
COMPARISON_COUNTS = (100, 500, 2000)
# A benchmark frame never takes a second, so a larger GPU time is a broken timestamp.
LONGEST_GPU_FRAME_NS = 1e9
# With fewer of the window's frames timed, the missing ones could hide the slow frames p95 reports.
GPU_SAMPLE_RATIO = .9


def runtime(root=ROOT, preset=RELEASE):
    return root / "out/build" / preset / "RavenEngine"


# The Samples game root owns the benchmark scenes and their generator (docs/DataModelDesign.md, FD-17).
CONTENT = "Games/Samples/Content"


def generate():
    for count in SCENES:
        subprocess.run([str(host.executable(runtime(), "SamplesTool")), "create-benchmark",
                        str(ROOT / CONTENT / f"Levels/Benchmark-{count}.ravenscene"), str(count)], check=True)


def read_frames(path):
    with path.open(newline="") as file:
        return [{key: float(value) if key in ("delta_seconds", "benchmark_phase", "gpu_ns", "gpu_cull_ns")
                 or key.startswith("gpu_pass_") else int(value)
                 for key, value in row.items()} for row in csv.DictReader(file) if row["drawable"] == "1"]


def distribution(values):
    values = sorted(values)
    check(values, "No timing samples")
    return {f"p{pct}": round(values[math.ceil(len(values) * pct / 100) - 1] / 1e6, 4)
            for pct in (50, 95, 99)}


def written_distribution(values):
    """The distribution of the times the GPU wrote, or None when it wrote none: the trace holds NaN for a time whose
    timestamps the driver never delivered."""
    written = [value for value in values if not math.isnan(value)]
    return distribution(written) if written else None


def gpu_times(frames, window):
    """The GPU time of each frame of window that has one. A later row of frames carries it, once the frame's slot is
    reused."""
    timestamps = {row["gpu_frame_ns"]: row["gpu_ns"] for row in frames if row["gpu_frame_ns"]}
    gpu = [timestamps[row["start_ns"]] for row in window if row["start_ns"] in timestamps]
    # NaN fails this comparison too.
    check(all(0 < value <= LONGEST_GPU_FRAME_NS for value in gpu), "A GPU timestamp is implausible")
    check(len(gpu) >= GPU_SAMPLE_RATIO * len(window),
          f"Only {len(gpu)} of {len(window)} measured frames have a GPU timestamp")
    return gpu


def launch_facts(directory):
    """What the renderer logged that it ran on: the adapter, its driver, the present mode and the drawable size. The
    last swapchain counts, since placing the window recreates it."""
    log = (directory / "run.log").read_text(encoding="utf-8", errors="replace")
    adapters = re.findall(r"Selected GPU: (.*)", log)
    check(adapters, "The renderer logged no selected GPU")
    swapchains = re.findall(r"Swapchain created: (\d+) x (\d+), .*present=(\w+)", log)
    check(swapchains, "The renderer logged no swapchain")
    adapter = adapters[0]
    width, height, present = swapchains[-1]
    return {"adapter": adapter, "driver": adapter.partition(" (")[2].removesuffix(")"), "present": present,
            "drawable": (int(width), int(height))}


def native_launch_facts(directory, display, present):
    """launch_facts of a run that had to fill display in the requested present mode."""
    facts = launch_facts(directory)
    check(facts["present"] == present, "Wrong presentation mode selected")
    check(facts["drawable"] == display.pixels, "The renderer did not use the selected display resolution")
    return facts


def sample(label, facts, row):
    """One run's entry in results.json: its label, what it ran on and its measurements."""
    return {"run": label, **{key: facts[key] for key in ("adapter", "driver", "present")}, **row}


def rate(previous, current):
    delta = min(current["delta_seconds"], .1)
    check(delta > 0, "The benchmark clock was reset")
    return math.remainder(current["benchmark_phase"] - previous["benchmark_phase"], 2 * math.pi) / delta


def render_sizes(frames, window):
    """The size the scene was rendered at when the run ended, and every size of window when it changed inside it."""
    def size(row):
        return [row["render_width"], row["render_height"]]

    result = {"render_resolution": size(frames[-1])}
    sizes = []
    for row in window:
        if size(row) not in sizes:
            sizes.append(size(row))
    if len(sizes) > 1:
        result["render_resolutions"] = sizes
    return result


def render_scale(text):
    """A --render-scale value the engine accepts, kept as written."""
    try:
        valid = text == "auto" or .5 <= float(text) <= 1
    except ValueError:
        valid = False
    if not valid:
        raise argparse.ArgumentTypeError(f"'{text}' is neither auto nor a number from 0.5 to 1")
    return text


def render_scale_options(scale):
    # Passed only when given: the default measures what a player gets, and builds without the option still run.
    return ["--render-scale", scale] if scale else []


def configure_app(app, count, watching, animated):
    app.resize(*EXTENT)
    app.marker(f"Loaded level 'Benchmark-{count}.ravenscene'".encode())
    app.marker(b"Watching shaders in" if watching else b"using staged content")
    if not animated:
        app.tap("Space")


# F7's order (Private/Core/GameSession.cpp), kept by Test-Live3D.py.
VIEWS = SMOKE["VIEWS"]
# The views drawn without the depth prepass, so without occlusion culling's second camera list
# (VulkanFrameRenderer::UsesDepthPrepass; docs/CrowdsDesign.md, section 21).
VIEWS_WITHOUT_PREPASS = {"unlit", "normals", "voxels", "LODs"}


def select_view(app, view):
    # F7 cycles the render views from shaded (docs/HotReloadDesign.md, H3).
    for _ in range(VIEWS.index(view)):
        count = app.count(b"Render view: ") + 1
        app.tap("F7")
        app.marker(b"Render view: ", count)
    check(view == "shaded" or f"Render view: {view}".encode() in app.log.read_bytes(), f"Could not select the {view} view")


def profile(executable, directory, count, animated, watching, seconds, capture=False, place=None, view="shaded",
            options=(), all_visible=True):
    args = ["--scene", SCENE_IDS[count], *options]
    if not watching:
        args.append("--no-watch")
    with SMOKE["run_sample"](executable, directory, args, capture=capture) as app:
        if place:
            place(app)
            app.marker(f"Loaded level 'Benchmark-{count}.ravenscene'".encode())
            if not animated:
                app.tap("Space")
            app.marker(b"Watching shaders in")
        else:
            configure_app(app, count, watching, animated)
        select_view(app, view)
        time.sleep(1.5)
        if capture:
            app.screenshot("benchmark")
        start = host.trace_clock_ns()
        time.sleep(seconds)
        end = host.trace_clock_ns()
        if place:
            place(app)
        time.sleep(.15)  # Give the last measured slot time to deliver its timestamp pair.
    frames = read_frames(directory / "frames.csv")
    window = [row for row in frames if start <= row["start_ns"] < end and row["presented_ns"]]
    check(len(window) >= (4 if capture else 20), "Too few presented frames for a timing distribution")
    # The field layout shows part of the grid, so only the wall checks that every mesh is drawn.
    visible = {row["visible_meshes"] for row in window}
    check(visible == {count} if all_visible else 0 < min(visible) <= count + 1,
          f"Unexpected visible mesh count for {count}")
    calls = {row["draw_calls"] for row in window}
    check(len(calls) == 1 and min(calls) > 0, "Draw count drifted during the workload")
    rates = [rate(a, b) for a, b in zip(window, window[1:])]
    check(all(math.isclose(value, RATE if animated else 0, abs_tol=.004) for value in rates),
          "The selected animation mode did not produce the expected motion")
    gpu = gpu_times(frames, window)
    culls = {row["gpu_frame_ns"]: row.get("gpu_cull_ns", 0) for row in frames if row["gpu_frame_ns"]}
    cull = [culls[row["start_ns"]] for row in window if row["start_ns"] in culls]
    intervals = [b["start_ns"] - a["start_ns"] for a, b in zip(window, window[1:])]
    stages = {
        "ecs": lambda row: row["gameplay_ns"],
        "world_transforms": lambda row: row["world_ns"],
        "other_scene_gather": lambda row: row["scene_gather_ns"] - row["world_ns"],
        "renderer_prepare": lambda row: row["render_prepare_ns"],
        "record_submit": lambda row: row["record_submit_ns"],
        # The part of record_submit that copies the frame's records into the upload ring (CQ2-RFRAME-04).
        "record_upload": lambda row: row["record_upload_ns"],
        "frame_fence": lambda row: row["fence_wait_ns"],
        "image_acquire": lambda row: row["acquire_wait_ns"],
        "queue_present": lambda row: row["present_wait_ns"],
        "frame_work": lambda row: row["work_ns"],
    }
    result = {name: distribution(stage(row) for row in window) for name, stage in stages.items()}
    waits = [row["fence_wait_ns"] + row["acquire_wait_ns"] + row["present_wait_ns"] for row in window]
    preparation = [row["work_ns"] - wait for row, wait in zip(window, waits)]
    result.update({"meshes": count, "view": view, "draw_calls": next(iter(calls)),
                   "animation": "animated" if animated else "static",
                   "watching": watching, "frames": len(window), "frame": distribution(intervals),
                   "fps": round(len(intervals) * 1e9 / sum(intervals), 2), "display_waits": distribution(waits),
                   "gpu_cull": written_distribution(cull),
                   "cpu_preparation": distribution(preparation),
                   "cpu_under_5_ms_percent": round(100 * sum(x < 5_000_000 for x in preparation) / len(window), 2),
                   "intervals_at_most_6_06_ms_percent": round(100 * sum(x <= 6_060_606 for x in intervals)
                                                           / len(intervals), 2),
                   "gpu": distribution(gpu), "gpu_samples": len(gpu), "start_ns": start, "end_ns": end})
    result.update(render_sizes(frames, window))
    (directory / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def measure(report, seconds, repeats, options=()):
    content = ROOT / CONTENT
    staged = runtime() / CONTENT
    inputs = ["Project.ravenproject", "Meshes/Cube.fbx", "Meshes/Sphere.fbx",
              "Textures/UVGrid.png", "Textures/UVGridAlternate.png"]
    inputs.extend(f"Levels/Benchmark-{count}.ravenscene" for count in COMPARISON_COUNTS)
    for relative in inputs:
        check((content / relative).read_bytes() == (staged / relative).read_bytes(),
              f"Source and staged benchmark content differ for {relative}. Build {RELEASE} to restage it.")
    cases = list(product(COMPARISON_COUNTS, (False, True), (True, False)))
    results = []
    for repeat in range(repeats):
        for count, animated, watching in (cases if repeat % 2 == 0 else cases[::-1]):
            label = f"{repeat + 1}-{count}-{'animated' if animated else 'static'}-{'watch' if watching else 'no-watch'}"
            result = profile(host.executable(runtime(), "RavenEngine"), report / label, count, animated, watching, seconds,
                             options=options)
            results.append(sample(label, launch_facts(report / label), result))
            print(f"{label}: {result['draw_calls']} draws, frame p95 {result['frame']['p95']:.3f} ms, "
                  f"world p95 {result['world_transforms']['p95']:.3f} ms", flush=True)
    return results


def build_snapshot(report, edit=None, preset=RELEASE, stress=None, animation="scattered", layout="wall", lights=0,
                   shadowed=0):
    source = report / "source"
    source.mkdir()
    copy_source_tree(ROOT, source)
    if edit:
        edit(source)
    with (report / "build.log").open("wb") as output:
        subprocess.run(["cmake", "--preset", preset], cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
        build = ["cmake", "--build", f"out/build/{preset}", "--parallel", "4"]
        subprocess.run(build, cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
        if stress in STRESS:
            # The snapshot's own scene tool writes the scene; the rebuild stages it with the project.
            level = f"Levels/Benchmark-{stress}.ravenscene"
            subprocess.run([str(host.executable(runtime(source, preset), "SamplesTool")), "create-benchmark",
                            str(source / CONTENT / level), str(stress), animation, layout, str(lights),
                            str(shadowed)],
                           stdout=output, stderr=subprocess.STDOUT, check=True)
            with (source / CONTENT / "Project.ravenproject").open("a", encoding="utf-8", newline="\n") as project:
                project.write(f'scene {STRESS[stress]}\n')
            subprocess.run(build, cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
    return source


def sprite_snapshot(report):
    source = report / "source"
    source.mkdir()
    copy_source_tree(ROOT, source)
    with (report / "build.log").open("wb") as output:
        subprocess.run(["cmake", "--preset", RELEASE], cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
        build = ["cmake", "--build", f"out/build/{RELEASE}", "--parallel", "4"]
        subprocess.run(build, cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
        with (source / CONTENT / "Project.ravenproject").open("a", encoding="utf-8", newline="\n") as project:
            for count, scene in SPRITES.items():
                level = f"Levels/Sprites-{count}.ravenscene"
                subprocess.run([str(host.executable(runtime(source), "SamplesTool")), "create-sprite-benchmark",
                                str(source / CONTENT / level), str(count)],
                               stdout=output, stderr=subprocess.STDOUT, check=True)
                project.write(f'scene {scene}\n')
        subprocess.run(build, cwd=source, stdout=output, stderr=subprocess.STDOUT, check=True)
    return source


def sprite_profile(executable, directory, count, seconds):
    with SMOKE["run_sample"](executable, directory, ["--scene", SPRITES[count], "--no-watch"]) as app:
        app.resize(*EXTENT)
        app.marker(f"Loaded level 'Sprites-{count}.ravenscene'".encode())
        time.sleep(1.5)
        start = host.trace_clock_ns()
        time.sleep(seconds)
        end = host.trace_clock_ns()
        time.sleep(.15)
    frames = read_frames(directory / "frames.csv")
    window = [row for row in frames if start <= row["start_ns"] < end and row["presented_ns"]]
    check(len(window) >= 20, "Too few presented frames for a timing distribution")
    check({row["sprites"] for row in window} == {count + DEMO_SPRITES}, f"Unexpected sprite count for {count}")
    gpu = gpu_times(frames, window)
    waits = [row["fence_wait_ns"] + row["acquire_wait_ns"] + row["present_wait_ns"] for row in window]
    intervals = [b["start_ns"] - a["start_ns"] for a, b in zip(window, window[1:])]
    calls = sorted({row["draw_calls"] for row in window})
    result = {"sprites": count, "frames": len(window), "draw_calls": calls,
              "fps": round(len(intervals) * 1e9 / sum(intervals), 2),
              "cpu_preparation": distribution(row["work_ns"] - wait for row, wait in zip(window, waits)),
              "scene_gather": distribution(row["scene_gather_ns"] for row in window),
              "renderer_prepare": distribution(row["render_prepare_ns"] for row in window),
              "record_submit": distribution(row["record_submit_ns"] for row in window),
              "gpu": distribution(gpu), "gpu_samples": len(gpu)}
    (directory / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def showcase_profile(executable, directory, name, seconds, place, options, scene=None):
    with SMOKE["run_sample"](executable, directory, ["--scene", scene or SHOWCASE[name], "--no-watch", *options]) as app:
        place(app)
        app.marker(f"Loaded level '{name}.ravenscene'".encode())
        time.sleep(1.5)
        start = host.trace_clock_ns()
        time.sleep(seconds)
        end = host.trace_clock_ns()
        place(app)
        time.sleep(.15)  # Give the last measured slot time to deliver its timestamp pair.
    frames = read_frames(directory / "frames.csv")
    window = [row for row in frames if start <= row["start_ns"] < end and row["presented_ns"]]
    check(len(window) >= 20, "Too few presented frames for a timing distribution")
    gpu = gpu_times(frames, window)
    waits = [row["fence_wait_ns"] + row["acquire_wait_ns"] + row["present_wait_ns"] for row in window]
    intervals = [b["start_ns"] - a["start_ns"] for a, b in zip(window, window[1:])]
    result = {"scene": name, "frames": len(window), "draw_calls": sorted({row["draw_calls"] for row in window}),
              "visible_meshes": sorted({row["visible_meshes"] for row in window}),
              "fps": round(len(intervals) * 1e9 / sum(intervals), 2), "frame": distribution(intervals),
              "cpu_preparation": distribution(row["work_ns"] - wait for row, wait in zip(window, waits)),
              "gpu": distribution(gpu), "gpu_samples": len(gpu), "passes": pass_times(directory, frames, window), **render_sizes(frames, window),
              "start_ns": start, "end_ns": end}
    (directory / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def pass_rows(directory, frames, window):
    """For each frame of window that has GPU times, each render-graph pass's time by the name the renderer logged."""
    names = re.findall(r"Render graph passes: (.*)", (directory / "run.log").read_text(encoding="utf-8", errors="replace"))
    check(names, "The renderer logged no pass names")
    columns = {name.strip(): f"gpu_pass_{index}_ns" for index, name in enumerate(names[-1].split(","))}
    timed = {row["gpu_frame_ns"]: row for row in frames if row["gpu_frame_ns"]}
    rows = [timed[row["start_ns"]] for row in window if row["start_ns"] in timed]
    return [{name: row[column] for name, column in columns.items()} for row in rows]


def pass_times(directory, frames, window):
    """Each render-graph pass's GPU time over window, by the names the renderer logged, so a new pass (global
    illumination next) is compared with the frame it joins. A pass with no written time is None."""
    rows = pass_rows(directory, frames, window)
    check(rows, "No frame has GPU pass times")
    return {name: written_distribution(row[name] for row in rows) for name in rows[0]}


def scene_runtime(report, commands, scenes):
    """A copy of the built Release runtime with more scenes: each command is a tool's name and its arguments, run on the
    copy's content. The build runs first, so the copy is never older than the sources."""
    built = runtime()
    stage = report / "runtime"
    with (report / "build.log").open("wb") as output:
        subprocess.run(["cmake", "--build", "--preset", RELEASE], cwd=ROOT, stdout=output, stderr=subprocess.STDOUT, check=True)
        shutil.copytree(built, stage, ignore=shutil.ignore_patterns("*.pdb", "*.ilk", "*.lib", "*.exp", "CMakeFiles",
                                                                    "GameBuild", "Generated"))
        for tool, *arguments in commands(stage / CONTENT):
            subprocess.run([str(host.executable(built, tool)), *map(str, arguments)], stdout=output, stderr=subprocess.STDOUT, check=True)
        with (stage / CONTENT / "Project.ravenproject").open("a", encoding="utf-8", newline="\n") as project:
            project.writelines(f"scene {scene}\n" for scene in scenes)
    return stage


def battle_runtime(report, frozen, wide=False):
    options = (["frozen"] if frozen else []) + (["wide"] if wide else [])
    return scene_runtime(report, lambda content: [("SamplesTool", "create-battle", content / f"Levels/Battle-{view}.ravenscene",
                                                   view, *options) for view in BATTLE], BATTLE.values())


def characters_runtime(report):
    def commands(content):
        model = content / "Meshes/Cast.gltf"
        yield "SamplesTool", "create-cast-model", model
        yield "RavenSceneTool", content, "import-model", "Meshes/Cast.gltf"
        yield "SamplesTool", "create-cast-graph", content / "Animation/Cast.ravenanim"
        yield "SamplesTool", "create-cast", content / "Levels/Cast.ravenscene"
        yield "SamplesTool", "create-battle", content / "Levels/Cast-battle.ravenscene", "middle", "cast"
        yield "SamplesTool", "create-graph-crowd", content / "Levels/Graph-crowd.ravenscene"
        yield "SamplesTool", "create-clip-crowd", content / "Levels/Clip-crowd.ravenscene"

    return scene_runtime(report, commands, CHARACTERS.values())


def battle_budget(directory, result, switches):
    """The budget table of one Battle run: (group, row, distribution, budget on slow frames), the frame first.
    switches holds each of BATTLE_GPU_OPTIONAL's switches as the run gave it, None for the engine's default (on)."""
    frames = read_frames(directory / "frames.csv")
    window = [row for row in frames if result["start_ns"] <= row["start_ns"] < result["end_ns"] and row["presented_ns"]]
    passes = pass_rows(directory, frames, window)
    named = {name for _, names, _ in BATTLE_GPU_BUDGET for name in names}
    # A renamed pass would otherwise move its time to the last row unseen; a switch's passes are left out only where
    # the run turns it off, and must then be gone.
    seen = set(passes[0] if passes else ())
    off = {name for switch, names in BATTLE_GPU_OPTIONAL.items() if switches.get(switch) == "off" for name in names}
    missing = named - off - seen
    check(passes and not missing, "A pass the Battle budget names is missing: " + ", ".join(sorted(missing)))
    check(not off & seen, "Passes ran that their switch turned off: " + ", ".join(sorted(off & seen)))
    # A pass without a time is NaN, and the next timed pass includes its time.
    total = lambda row, names: sum(row[name] for name in names if name in row and not math.isnan(row[name]))
    table = [("Frame", "Interval", result["frame"], BATTLE_FRAME)]
    table += [("GPU", label, distribution(total(row, names) for row in passes), budget)
              for label, names, budget in BATTLE_GPU_BUDGET]
    table.append(("GPU", "Everything else", distribution(total(row, set(row) - named) for row in passes), BATTLE_GPU_REST))
    table.append(("GPU", "Whole frame", result["gpu"], BATTLE_GPU_TOTAL))
    work = lambda row: row["work_ns"] - row["fence_wait_ns"] - row["acquire_wait_ns"] - row["present_wait_ns"]
    table += [("CPU", label, distribution(stage(row) for row in window), budget) for label, stage, budget in BATTLE_CPU_BUDGET]
    table.append(("CPU", "Everything else", distribution(work(row) - sum(stage(row) for _, stage, _ in BATTLE_CPU_BUDGET)
                                                         for row in window), BATTLE_CPU_REST))
    table.append(("CPU", "Whole frame", result["cpu_preparation"], BATTLE_CPU_TOTAL))
    memory = max(row["gpu_memory_bytes"] for row in window)
    return table, memory, battle_balance(result, window, work)


def battle_balance(result, window, work):
    """How a typical frame's work is split between the GPU, the main thread and the shared workers (docs/CrowdsDesign.md,
    sections 17 and 19): a standing row, with no budget, so a later milestone sees work move between them."""
    interval = result["frame"]["p50"]
    jobs = [row["jobs_ns"] for row in window if "jobs_ns" in row]
    balance = {"interval_ms": interval, "gpu_ms": result["gpu"]["p50"], "main_ms": distribution(map(work, window))["p50"],
               "workers_ms": distribution(jobs)["p50"] if jobs else None}
    balance["sets_the_rate"] = "GPU" if balance["gpu_ms"] >= result["cpu_preparation"]["p50"] else "CPU"
    return balance


def row_over(group, label, times, budget):
    return times["p95"] > budget or (group == "Frame" and times["p99"] > BATTLE_FRAME_WORST)


def battle_passes(table):
    """(passes, rows over, rows that may be over): the frame and the wholes pass, and few enough rows are over."""
    whole = lambda group, label: group == "Frame" or label == "Whole frame"
    wholes = all(not row_over(*row) for row in table if whole(*row[:2]))
    parts = [row for row in table if not whole(*row[:2])]
    over = sum(row_over(*row) for row in parts)
    allowed = math.floor(BATTLE_ROWS_OVER * len(parts))
    return wholes and over <= allowed, over, allowed


def print_balance(balance):
    share = lambda ms: f"{ms:.2f} ms ({ms / balance['interval_ms']:.0%} of the frame)"
    workers = balance["workers_ms"]
    print(f"Balance, typical frame of {balance['interval_ms']:.2f} ms: GPU {share(balance['gpu_ms'])}, main thread "
          f"{share(balance['main_ms'])}, workers " +
          (f"{workers:.2f} ms ({workers / balance['interval_ms']:.1f} threads' worth)" if workers is not None else "not recorded") +
          f"; the {balance['sets_the_rate']} sets the frame rate", flush=True)


def print_battle(view, result, table, memory):
    print(f"\nBattle, {view} view at {' x '.join(map(str, result['render_resolution']))}: {result['fps']:.1f} FPS, {result['frames']} frames, "
          f"{max(result['visible_meshes']):,} meshes seen in {max(result['draw_calls']):,} draws, "
          f"{memory / 2 ** 30:.2f} GiB of graphics memory")
    print(f"{'ms':<38}{'typical':>9}{'slow 5%':>9}{'slow 1%':>9}{'budget':>9}")
    for group, label, times, budget in table:
        print(f"{group + ': ' + label:<38}{times['p50']:>9.2f}{times['p95']:>9.2f}{times['p99']:>9.2f}{budget:>9.1f}"
              f"{'  over' if row_over(group, label, times, budget) else ''}", flush=True)
    passes, over, allowed = battle_passes(table)
    print(f"{'Passes' if passes else 'Misses'}: {over} rows over their own budget, {allowed} may be; "
          "the frame and both whole frames must be inside", flush=True)


STEP_ROW = "CPU, clips and graphs, frames with a step"


def characters_table(name, directory, result):
    """The rows of one Characters run: (row, distribution, limit on slow frames or None)."""
    frames = read_frames(directory / "frames.csv")
    window = [row for row in frames if result["start_ns"] <= row["start_ns"] < result["end_ns"] and row["presented_ns"]]
    # Not every frame has a step.
    steps = distribution(row["animation_step_ns"] for row in window if row["animation_step_ns"] > 0)
    held = name == "Cast"
    return [("Frame", result["frame"], CHARACTER_FRAME if held else None),
            ("GPU, whole frame", result["gpu"], None),
            ("GPU, skinning", result["passes"]["Skinning"], CHARACTER_SKINNING if held else None),
            ("CPU, whole frame", result["cpu_preparation"], None),
            ("CPU, animation", distribution(row["animation_ns"] for row in window), CHARACTER_ANIMATION if held else None),
            (STEP_ROW, steps, None),
            ("CPU, simulation", distribution(row["gameplay_ns"] for row in window), None)]


def run_characters(args, report):
    check_duration(args)
    display = host.fastest_display()
    executable = host.executable(characters_runtime(report), "RavenEngine")
    samples, steps = [], {}
    for trial in range(1, args.repeats + 1):
        for name in args.scene or CHARACTERS:
            for case, options, place in cases(display, ["auto-fifo"], trial):
                directory = report / f"{name}-{case}"
                # The cast in the battle is held to the battle's budget, so it runs at the battle's frame cap.
                cap = ["--max-fps", str(BATTLE_MAX_FPS)] if CHARACTERS[name] == BATTLE["middle"] else []
                row = showcase_profile(executable, directory, name, args.seconds, place,
                                       [*options, "--anti-aliasing", "taa", "--quality", "high", "--sharpening", "0.5", "--gi", "on",
                                        *render_scale_options("1"), *cap], scene=CHARACTERS[name])
                check(row["render_resolution"] == list(display.pixels), "The scene was not rendered at every pixel")
                table = characters_table(name, directory, row)
                steps.setdefault(name, []).append(next(times for label, times, _ in table if label == STEP_ROW))
                samples.append({**sample(f"{name}-{case}", native_launch_facts(directory, display, "fifo"), row),
                                "rows": [{"row": label, "ms": times, "limit_ms": limit} for label, times, limit in table]})
                print(f"\n{name} at {' x '.join(map(str, row['render_resolution']))}: {row['fps']:.1f} FPS, {row['frames']} frames")
                print(f"{'ms':<42}{'typical':>9}{'slow 5%':>9}{'slow 1%':>9}{'limit':>9}")
                for label, times, limit in table:
                    over = limit and (times["p95"] > limit or (label == "Frame" and times["p99"] > CHARACTER_FRAME_WORST))
                    print(f"{label:<42}{times['p50']:>9.2f}{times['p95']:>9.2f}{times['p99']:>9.2f}{limit or '':>9}"
                          f"{'  over' if over else ''}", flush=True)
    added = None
    if "Graph-crowd" in steps and "Clip-crowd" in steps:
        mean = lambda name, pct: statistics.mean(times[pct] for times in steps[name])
        added = {pct: round(mean("Graph-crowd", pct) - mean("Clip-crowd", pct), 3) for pct in ("p50", "p95")}
        print(f"\n5,000 graphs add {added['p50']:.2f} ms to a typical step and {added['p95']:.2f} ms to a slow one; "
              f"the limit is {GRAPH_STEP}{'  over' if added['p95'] > GRAPH_STEP else ''}")
    return {"label": args.label, "display": display.name, "hz": display.hz, "resolution": list(display.pixels),
            "graphs_add_ms": added, "samples": samples}


def sprite_budget(report, seconds, repeats):
    source = sprite_snapshot(report)
    samples = []
    for repeat in range(repeats):
        for count in (SPRITES if repeat % 2 == 0 else list(SPRITES)[::-1]):
            label = f"{repeat + 1}-sprites-{count}"
            row = sprite_profile(host.executable(runtime(source), "RavenEngine"), report / label, count, seconds)
            samples.append({"run": label, **row})
            print(f"{label}: {row['fps']:.1f} FPS, CPU preparation p50 {row['cpu_preparation']['p50']:.3f} ms, "
                  f"GPU p50 {row['gpu']['p50']:.3f} ms, draws {row['draw_calls']}", flush=True)
    def median(count, key, pct):
        return statistics.median(row[key][pct] for row in samples if row["sprites"] == count)
    loaded, control = max(SPRITES), min(SPRITES)
    summary = {key: {pct: round(median(loaded, key, pct) - median(control, key, pct), 4) for pct in ("p50", "p95")}
               for key in ("cpu_preparation", "scene_gather", "renderer_prepare", "record_submit", "gpu")}
    print("10k sprites cost (median of runs, loaded minus control): " + json.dumps(summary), flush=True)
    return {"samples": samples, "cost_of_10k_sprites_ms": summary}


def hot_reload(report, count):
    source = build_snapshot(report, stress=count)
    path = source / "Games/Samples/Source/Rotators.cpp"
    original = path.read_bytes()
    rule = b"ContinuousRotationSpeed = 1.0f;"
    check(original.count(rule) == 1, "The benchmark's compatible speed edit moved")
    directory = report / "reload"
    activation = b"Game module activated, generation "
    try:
        with SMOKE["run_sample"](host.executable(runtime(source), "RavenEngine"), directory,
                                 ("--scene", SCENE_IDS[count])) as app:
            configure_app(app, count, True, True)
            time.sleep(2)
            expected = app.count(activation) + 1
            saved = SMOKE["save"](path, original.replace(rule, b"ContinuousRotationSpeed = 2.0f;"))
            app.marker(activation, expected, timeout=60)
            time.sleep(1.5)
    finally:
        if path.read_bytes() != original:
            SMOKE["save"](path, original)

    frames = read_frames(directory / "frames.csv")
    pairs = list(zip(frames, frames[1:]))
    transitions = [(a, b) for a, b in pairs if b["start_ns"] >= saved and a["game_generation"] != b["game_generation"]]
    check(len(transitions) == 1, "The live rule edit should activate exactly one new generation")
    a, b = transitions[0]
    check(b["presented_ns"] and b["visible_meshes"] == count, "The first updated pose was not presented")
    check(math.isclose(rate(a, b), 2 * RATE, abs_tol=.004), "The first frame after reload did not retain the pose")
    before = [rate(old, new) for old, new in pairs if saved - 500_000_000 <= new["start_ns"] <= saved]
    after = [rate(old, new) for old, new in pairs if old["start_ns"] >= b["start_ns"]]
    check(len(before) >= 10 and len(after) >= 10, "Missing rotor samples before or after reload")
    check(all(math.isclose(value, RATE, abs_tol=.004) for value in before), "Unexpected original speed")
    check(all(math.isclose(value, 2 * RATE, abs_tol=.004) for value in after), "Unexpected replacement speed")
    check(not any(row["scene_replaced"] for row in frames), "The reload replaced the authored scene")
    longest = max(new["start_ns"] - old["start_ns"] for old, new in pairs
                  if old["start_ns"] <= b["presented_ns"] and new["start_ns"] >= saved)
    return {"meshes": count, "before_generation": a["game_generation"], "after_generation": b["game_generation"],
            "before_rate_rad_s": statistics.median(before), "after_rate_rad_s": statistics.median(after),
            "previous_phase_rad": a["benchmark_phase"], "first_updated_phase_rad": b["benchmark_phase"],
            "first_transition_rate_rad_s": rate(a, b), "save_to_present_ms": (b["presented_ns"] - saved) / 1e6,
            "longest_frame_ms": longest / 1e6}


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    modes.add_parser("generate")
    runs = modes.add_parser("measure")
    runs.add_argument("label")
    runs.add_argument("--seconds", type=float, default=4)
    runs.add_argument("--repeats", type=int, default=3)
    reload = modes.add_parser("reload")
    reload.add_argument("--meshes", type=int, choices=SCENE_IDS, default=500)
    validate = modes.add_parser("validate")
    validate.add_argument("--meshes", type=int, choices=SCENE_IDS, default=2000)
    scale = modes.add_parser("scale")
    scale.add_argument("label")
    scale.add_argument("--case", action="append", choices=("auto-fifo", "auto-mailbox", "intel-fifo", "nvidia-mailbox"))
    scale.add_argument("--seconds", type=float, default=4)
    scale.add_argument("--repeats", type=int, default=3)
    scale.add_argument("--meshes", type=int, choices=(4000, *STRESS), default=4000)
    scale.add_argument("--static", action="store_true", help="Pause the rotators (M3 100k static target)")
    scale.add_argument("--view", choices=VIEWS, default="shaded", help="Render view selected with F7 before measuring")
    scale.add_argument("--max-fps", type=int, default=0, help="Frame-rate cap passed to the host (0: none)")
    scale.add_argument("--anti-aliasing", choices=("taa", "smaa", "none"), default="taa",
                       help="The engine's --anti-aliasing mode (docs/VisualQualityDesign.md, V-C)")
    scale.add_argument("--quality", choices=("low", "medium", "high"), default="high",
                       help="The engine's --quality tier (docs/VisualQualityDesign.md, T15)")
    scale.add_argument("--sharpening", default="0.5",
                       help="The engine's --sharpening after TAA, 0 to 1 (docs/VisualQualityDesign.md, V10)")
    scale.add_argument("--gi", choices=("on", "off"),
                       help="The engine's --gi switch: off measures the same build without GI (docs/GlobalIlluminationDesign.md, G7); "
                       "passed only when given, so builds from before GI still run")
    scale.add_argument("--lights", type=int, default=0,
                       help="Stress scenes: point lights over the near part of the grid (docs/VisualQualityDesign.md, V6)")
    scale.add_argument("--shadowed", type=int, default=0,
                       help="Stress scenes: how many of those lights cast shadows; the eight nearest in view draw them (V6b)")
    scale.add_argument("--layout", choices=("wall", "field"), default="wall",
                       help="Stress scenes: an upright grid in view (wall), or a grid on the ground under a high camera, "
                            "casting sun shadows (field)")
    scale.add_argument("--animation", choices=("scattered", "contiguous", "all"), default="scattered",
                       help="Which stress objects rotate and where they sit in the scene file")
    showcase = modes.add_parser("showcase", help="The M8 showcase scenes at the display's native resolution (V0)")
    showcase.add_argument("label")
    showcase.add_argument("--scene", action="append", choices=tuple(SHOWCASE))
    showcase.add_argument("--seconds", type=float, default=4)
    showcase.add_argument("--repeats", type=int, default=3)
    showcase.add_argument("--anti-aliasing", choices=("taa", "smaa", "none"), default="taa",
                          help="The engine's --anti-aliasing mode (docs/VisualQualityDesign.md, V-C)")
    showcase.add_argument("--quality", choices=("low", "medium", "high"), default="high",
                          help="The engine's --quality tier (docs/VisualQualityDesign.md, T15)")
    showcase.add_argument("--edit", action="store_true",
                          help="Measure in the editor's edit mode (docs/EditorDesign.md, measurement 2)")
    showcase.add_argument("--sharpening", default="0.5",
                          help="The engine's --sharpening after TAA, 0 to 1 (docs/VisualQualityDesign.md, V10)")
    showcase.add_argument("--gi", choices=("on", "off"),
                          help="The engine's --gi switch: off measures the same build without GI (docs/GlobalIlluminationDesign.md, G7); "
                          "passed only when given, so builds from before GI still run")
    battle = modes.add_parser("battle", help="The Battle scene against its frame budget, in FIFO at the display's native "
                              "resolution, high, every pixel rendered (docs/CrowdsDesign.md, CR0)")
    battle.add_argument("label")
    battle.add_argument("--view", action="append", choices=tuple(BATTLE))
    battle.add_argument("--seconds", type=float, default=20)
    battle.add_argument("--repeats", type=int, default=1)
    battle.add_argument("--repeat-check", type=int, metavar="TICKS", help="Fight this many ticks twice and compare the "
                        "whole scene after each (docs/GameServicesDesign.md, FD-48), instead of measuring")
    battle.add_argument("--frozen", action="store_true", help="The units stand still without skeletons: drawing alone")
    battle.add_argument("--wide", action="store_true", help="10,000 units instead of 5,000: for the record, the budget "
                        "is not for them")
    battle.add_argument("--hero-pixels", type=float, help="The engine's --hero-pixels: how tall on screen a unit has a "
                        "pose of its own (0 gives every unit one)")
    battle.add_argument("--lod-error", type=float, help="The engine's --lod-error: pixels a simpler LOD may stray, "
                        "0 for every mesh in full (docs/CrowdsDesign.md, CR2); the tier's own when not given")
    battle.add_argument("--occlusion", choices=("on", "off"), help="The engine's --occlusion: whether the camera leaves "
                        "out what its depth hides (docs/CrowdsDesign.md, section 21); on when not given")
    battle.add_argument("--screen-probes", help="The engine's --screen-probes: the pixels along each side of the tiles GI's "
                        "gather places a screen probe in, 8, 16, 24 or 32, or off for the probe grids alone "
                        "(docs/GlobalIlluminationDesign.md, GI-G step 6); the tier's own when not given")
    battle.add_argument("--max-fps", type=int, default=BATTLE_MAX_FPS, help="The engine's --max-fps: on the laptop the CPU and GPU share "
                        "one power limit, so a GPU running free slows the CPU (docs/CrowdsDesign.md, section 20); 0 for none")
    characters = modes.add_parser("characters", help="The Characters exit: 50 heavy characters, the same in the battle, and "
                                  "5,000 units with graphs, in FIFO at the display's native resolution")
    characters.add_argument("label")
    characters.add_argument("--scene", action="append", choices=tuple(CHARACTERS))
    characters.add_argument("--seconds", type=float, default=20)
    characters.add_argument("--repeats", type=int, default=1)
    edits = modes.add_parser("gi-edits", help="How fast global illumination follows an edit "
                             "(docs/GlobalIlluminationDesign.md, G8, measurement 4)")
    edits.add_argument("label")
    edits.add_argument("--edit", action="append", choices=tuple(GI_EDITS))
    edits.add_argument("--settle", type=float, default=4, help="Seconds before and after the edit")
    edits.add_argument("--repeats", type=int, default=2)
    sprites = modes.add_parser("sprites", help="The 10k-sprite budget scene against its control (M6B B1)")
    sprites.add_argument("label")
    sprites.add_argument("--seconds", type=float, default=4)
    sprites.add_argument("--repeats", type=int, default=3)
    for mode in (runs, scale, showcase):
        mode.add_argument("--render-scale", type=render_scale,
                          help="The engine's --render-scale, auto or 0.5 to 1 (docs/VisualQualityDesign.md); "
                               "passed only when given, so the default measures the engine's own")
    return parser.parse_args()


def check_duration(args):
    check(args.seconds >= 1 and args.repeats >= 1, "Measure at least one run of one second or longer")


def run_measure(args, report):
    check_duration(args)
    # These runs give no placement options, so their window opens on the main display.
    display = host.main_display()
    return {"label": args.label, "display": display.name, "hz": display.hz, "resolution": EXTENT,
            "seconds": args.seconds, "repeats": args.repeats,
            "samples": measure(report, args.seconds, args.repeats, render_scale_options(args.render_scale))}


def run_sprites(args, report):
    check_duration(args)
    return {"label": args.label, "resolution": EXTENT, **sprite_budget(report, args.seconds, args.repeats)}


def cases(display, selected, trial):
    """Each selected adapter and present mode for one trial, its launch options filling display at native
    resolution, and a check that the window does."""

    def check_placement(app):
        host.place_window(app.window, display)
        check(app.window.fills(display), "The benchmark window must fill the selected display at native resolution")

    placement = host.placement_options(display)
    for setting in selected if trial % 2 else reversed(selected):
        adapter, presentation = setting.split("-", 1)
        # Auto and nvidia use the default discrete-first selection; intel asks for the integrated GPU.
        gpu = ["--gpu", "integrated"] if adapter == "intel" else []
        yield f"{trial}-{setting}", [*gpu, "--present", presentation, *placement], check_placement


def run_showcase(args, report):
    check_duration(args)
    display = host.fastest_display()
    source = build_snapshot(report)
    samples = []
    for trial in range(1, args.repeats + 1):
        for name in (args.scene or list(SHOWCASE)):
            for case, options, place in cases(display, ["auto-fifo"], trial):
                row = showcase_profile(host.executable(runtime(source), "RavenEngine"), report / f"{name}-{case}", name,
                                       args.seconds, place, options + ["--anti-aliasing", args.anti_aliasing, "--quality", args.quality,
                                                  "--sharpening", args.sharpening, *(["--gi", args.gi] if args.gi else []),
                                                  *(["--edit"] if args.edit else []),
                                                  *render_scale_options(args.render_scale)])
                facts = native_launch_facts(report / f"{name}-{case}", display, case.rpartition("-")[2])
                samples.append(sample(f"{name}-{case}", facts, row))
                print(f"{name} {case}: {row['fps']:.1f} FPS, GPU p50 {row['gpu']['p50']:.3f} ms, "
                      f"p95 {row['gpu']['p95']:.3f} ms, CPU preparation p95 {row['cpu_preparation']['p95']:.3f} ms",
                      flush=True)
    return {"label": args.label, "display": display.name, "hz": display.hz, "edit": args.edit,
            "resolution": list(display.pixels), "samples": samples}


def run_battle(args, report):
    check_duration(args)
    display = host.fastest_display()
    executable = host.executable(battle_runtime(report, args.frozen, args.wide), "RavenEngine")
    if args.repeat_check:
        with (report / "repeat.log").open("w+", encoding="utf-8") as output:
            result = subprocess.run([str(executable), "--no-watch", "--scene", BATTLE["high"], "--determinism-check", str(args.repeat_check)],
                                    cwd=executable.parent, stdout=output, stderr=subprocess.STDOUT)
            output.seek(0)
            verdict = [line.strip() for line in output if "Determinism check" in line]
        check(result.returncode == 0 and verdict, f"The battle did not repeat: {' '.join(verdict[-1:])} See {report / 'repeat.log'}")
        print(verdict[-1], flush=True)
        return {"label": args.label, "repeated_ticks": args.repeat_check}
    units = BATTLE_UNITS_WIDE if args.wide else BATTLE_UNITS
    samples = []
    for trial in range(1, args.repeats + 1):
        for view in args.view or BATTLE_MEASURED:
            for case, options, place in cases(display, ["auto-fifo"], trial):
                directory = report / f"{view}-{case}"
                # The budget is for every pixel, so a scale that follows the frame rate must not hide a miss.
                row = showcase_profile(executable, directory, f"Battle-{view}", args.seconds, place,
                                       [*options, "--anti-aliasing", "taa", "--quality", "high", "--sharpening", "0.5", "--gi", "on",
                                        *([] if args.lod_error is None else ["--lod-error", str(args.lod_error)]),
                                        *([] if args.occlusion is None else ["--occlusion", args.occlusion]),
                                        *([] if args.hero_pixels is None else ["--hero-pixels", str(args.hero_pixels)]),
                                        *([] if args.screen_probes is None else ["--screen-probes", args.screen_probes]),
                                        *(["--max-fps", str(args.max_fps)] if args.max_fps else []),
                                        *render_scale_options("1")], scene=BATTLE[view])
                check(row["render_resolution"] == list(display.pixels), "The battle was not rendered at every pixel")
                seen = row["visible_meshes"]
                # The armies move, so only a frozen scene tells whether someone moved the camera.
                check(not args.frozen or max(seen) - min(seen) <= BATTLE_VIEW_DRIFT * max(seen),
                      f"The {view} camera moved during the run ({min(seen):,} to {max(seen):,} meshes in view): "
                      "leave the mouse and keyboard alone and run it again")
                check(view != "high" or max(seen) >= units, "The high view must begin with every unit in it")
                table, memory, balance = battle_budget(directory, row, {"occlusion": args.occlusion, "screen_probes": args.screen_probes})
                facts = native_launch_facts(directory, display, "fifo")
                passes, over, allowed = battle_passes(table)
                samples.append({**sample(f"{view}-{case}", facts, row), "gpu_memory_bytes": memory,
                                "passes": passes, "rows_over": over, "rows_over_allowed": allowed, "balance": balance,
                                "budget": [{"group": group, "row": label, "ms": times, "budget_ms": budget}
                                           for group, label, times, budget in table]})
                print_battle(view, row, table, memory)
                print_balance(balance)
    return {"label": args.label, "display": display.name, "hz": display.hz, "resolution": list(display.pixels),
            "units": units, "frozen": args.frozen, "lod_error": args.lod_error, "occlusion": args.occlusion,
            "max_fps": args.max_fps, "screen_probes": args.screen_probes,
            "hero_pixels": args.hero_pixels, "samples": samples}


def run_reload(args, report):
    result = hot_reload(report, args.meshes)
    print(json.dumps(result, indent=2), flush=True)
    return result


def run_scale(args, report):
    check_duration(args)
    display = host.fastest_display()
    source = build_snapshot(report, stress=args.meshes, animation=args.animation, layout=args.layout, lights=args.lights,
                            shadowed=args.shadowed)
    selected = args.case or ["auto-fifo"]
    samples = []
    for trial in range(1, args.repeats + 1):
        for name, options, place in cases(display, selected, trial):
            if args.max_fps:
                options += ["--max-fps", str(args.max_fps)]
            options += ["--anti-aliasing", args.anti_aliasing, "--quality", args.quality, "--sharpening", args.sharpening,
                        *(["--gi", args.gi] if args.gi else []), *render_scale_options(args.render_scale)]
            row = profile(host.executable(runtime(source), "RavenEngine"), report / name, args.meshes, not args.static, True,
                          args.seconds, place=place, view=args.view, options=options,
                          all_visible=args.layout == "wall")
            _, adapter, mode = name.split("-", 2)
            facts = native_launch_facts(report / name, display, mode)
            check(adapter == "auto" or facts["adapter"].lower().startswith(adapter), "Wrong GPU selected")
            # One indirect command per LOD of each lit mesh (the cube has one, the sphere two), one for the
            # opaque demo sprites and one draw for the blended ones (G5, B0 contract 4, Crowds CR2); the
            # wireframe view draws the lit commands a second time as lines (H3), and occlusion culling draws the
            # commands once for each of the camera's two lists (docs/CrowdsDesign.md, section 21).
            lists = 1 if args.view in VIEWS_WITHOUT_PREPASS else 2
            commands = 3 * (2 if args.view == "wireframe" else 1) + 1
            check(row["draw_calls"] == lists * commands + 1, "Unexpected benchmark draw count")
            samples.append(sample(name, facts, row))
            print(f"{name}: {row['fps']:.1f} FPS, {row['cpu_under_5_ms_percent']:.1f}% CPU under 5 ms", flush=True)
    return {"label": args.label, "view": args.view, "animation": args.animation, "layout": args.layout,
            "max_fps": args.max_fps, "display": display.name, "hz": display.hz,
            "resolution": list(display.pixels), "samples": samples}


def run_validate(args, report):
    debug = runtime(preset=host.DEBUG)
    if args.meshes in STRESS:
        debug = runtime(build_snapshot(report, preset=host.DEBUG, stress=args.meshes), host.DEBUG)
    result = profile(host.executable(debug, "RavenEngine"), report / "vulkan",
                     args.meshes, True, False, 4 if args.meshes == 4000 else 2, capture=True)
    print(f"The {args.meshes:,}-mesh Debug render passed Vulkan validation.", flush=True)
    return result


# Global illumination's response to an edit (docs/GlobalIlluminationDesign.md, G6 and G8, measurement 4): the
# GI scenes, each edit a designer's change made while the game runs. Keys are the Samples' light edits
# (Games/Samples/Source/LightEdits.cpp); "glow-off" saves the test room's glowing material with no light.
GI_SCENES = {**SHOWCASE, "TestRoom": "e86cdb2f-93c2-45f0-ad91-dc280b57c9d4"}
GLOW = "Materials/Glow.ravenmaterial"
GI_EDITS = {
    "lights-off": ("Hall", "L", b"Local lights off"),
    "lights-moved": ("Hall", "J", b"Local lights moved"),
    "sun-turned": ("Overlook", "K", b"Sun turned"),
    "glow-off": ("TestRoom", None, b"Replaced material"),
}
# The screenshot layer saves a frame about 20 frames after it queues it, so the edit's frame is read from the
# engine's log: the last frame queued before the engine logged the edit.
QUEUED = re.compile(rb"Queued screeshot for frame: (\d+)")
# TAA cycles eight jitter positions, so a frame is compared only with frames a multiple of eight away; every
# second frame is captured.
JITTER = 8
STRIDE = 2
PPM_HEADER = re.compile(rb"P6\s+\d+\s+\d+\s+\d+\s")


def image_values(path):
    """Every eighth pixel's channels of a screenshot, enough for a mean difference."""
    data = path.read_bytes()
    pixels = data[PPM_HEADER.match(data).end():]
    return [pixels[channel::24] for channel in range(3)]


def mean_difference(a, b):
    return sum(abs(x - y) for channels in zip(a, b) for x, y in zip(*channels)) / sum(len(c) for c in a)


def captures(directory):
    return sorted((int(path.stem), path) for path in (directory / "frames").glob("*.ppm"))


def engine_edit_frame(log, marker):
    queued = None
    for line in log.read_bytes().splitlines():
        if marker in line:
            break
        if match := QUEUED.search(line):
            queued = int(match.group(1))
    else:
        queued = None
    check(queued is not None, f"The engine never logged the edit ({marker.decode()}) after a queued frame")
    return queued


def gi_edit_profile(executable, directory, source, scene, key, marker, settle):
    with SMOKE["run_sample"](executable, directory, ["--scene", GI_SCENES[scene], "--quality", "high"], capture=True,
                             screenshot_frames=f"0-1000000-{STRIDE}") as app:
        log = app.log
        app.resize(*EXTENT)
        app.marker(f"Loaded level '{scene}.ravenscene'".encode())
        select_view(app, "indirect light")
        time.sleep(settle)
        for number, path in captures(directory)[:-2 * JITTER]:
            path.unlink(missing_ok=True)
        edited = captures(directory)[-1][0]
        if key:
            app.tap(key)
        else:
            glow = source / CONTENT / GLOW
            SMOKE["save"](glow, re.sub(rb"(?m)^emissive-luminance \S+", b"emissive-luminance 0", glow.read_bytes()))
        time.sleep(settle)
    frames = captures(directory)
    engine_edit = engine_edit_frame(log, marker)
    before = [(n, image_values(p)) for n, p in frames if n <= edited][-JITTER // STRIDE:]
    after = [(n, image_values(p)) for n, p in frames if n > edited]
    settled = after[-JITTER // STRIDE:]
    phase = lambda n, group: next(values for m, values in group if (n - m) % JITTER == 0)
    noise = statistics.mean(mean_difference(values, phase(n, settled)) for n, values in after[-2 * JITTER // STRIDE:-JITTER // STRIDE])
    change = statistics.mean(mean_difference(values, phase(n, settled)) for n, values in before)
    check(change > 4 * noise, f"{scene}: the edit changed too little to time ({change:.3f} against noise {noise:.3f})")
    # The first frame that shows the edit, then each later frame's distance from the settled image.
    first = next(n for n, values in after if mean_difference(values, phase(n, before)) > max(3 * noise, change / 10))
    left = {n - first: mean_difference(values, phase(n, settled)) for n, values in after if n >= first}
    settle_frames = next((frame for frame, value in sorted(left.items()) if value <= max(change / 10, 2 * noise)), None)
    for number, path in frames:
        path.unlink(missing_ok=True)
    return {"scene": scene, "edit": key or "glow-off", "change": round(change, 3), "noise": round(noise, 3),
            "first_changed_frame_after_edit": first - engine_edit,
            "left": {str(frame): round(value, 3) for frame, value in sorted(left.items()) if frame <= 32},
            "frames_to_10_percent": settle_frames}


def run_gi_edits(args, report):
    source = build_snapshot(report)
    executable = host.executable(runtime(source), "RavenEngine")
    samples = []
    for trial in range(1, args.repeats + 1):
        for name in args.edit or list(GI_EDITS):
            scene, key, marker = GI_EDITS[name]
            row = gi_edit_profile(executable, report / f"{name}-{trial}", source, scene, key, marker, args.settle)
            samples.append({"run": f"{name}-{trial}", **row})
            print(f"{name} {trial}: change {row['change']:.2f} of 255, first shown {row['first_changed_frame_after_edit']} "
                  f"frames after the edit, within 10% after {row['frames_to_10_percent']} more", flush=True)
            # Each run edits the snapshot's glowing material; the next starts from the original.
            if key is None:
                (source / CONTENT / GLOW).write_bytes((ROOT / CONTENT / GLOW).read_bytes())
    return {"label": args.label, "resolution": EXTENT, "samples": samples}


MODES = {"measure": run_measure, "sprites": run_sprites, "showcase": run_showcase, "reload": run_reload,
         "battle": run_battle, "characters": run_characters, "scale": run_scale, "validate": run_validate, "gi-edits": run_gi_edits}


def main():
    host.require_driver()
    args = parse_arguments()
    if args.mode == "generate":
        generate()
        return
    report = Path(tempfile.mkdtemp(prefix=f"benchmark-{args.mode}-", dir=ROOT / "out"))
    print(f"Benchmark evidence: {report}", flush=True)
    result = MODES[args.mode](args, report)
    (report / "results.json").write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
