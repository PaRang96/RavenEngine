"""Exercise the stock 3D executable in a disposable source snapshot. RavenHost drives its window on each OS."""

import argparse
import contextlib
import csv
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import uuid

import RavenHost as host
from RavenHost import check
from RavenSnapshot import copy_source_tree


# Current validation layers leave the message ID out of the text, so every line the engine's debug messenger
# logs counts, not only those naming a VUID or SYNC-HAZARD.
DIAGNOSTIC = rb"\[ERROR\]|VUID-|SYNC-HAZARD|Validation (?:Error|Warning)|VulkanDebugMessenger\.cpp|Cannot play audio"
# In validated runs, which break nothing on purpose, engine warnings count too (a full texture table once hid in
# a passing SMAA run, V10), except the fixed-step drop, which says only that a Debug frame under validation was
# slow. The main run's reload checks warn on purpose, so it scans only the lines above.
EXPECTED_WARNING = rb"Fixed step dropped"
# MoltenVK creates the bindless set beyond its guaranteed size (docs/MacOSBuild.md, Vulkan drivers). The layer's
# one report about it is expected only when the engine logged that this driver is below the limit. A report starts
# with "[ERROR]" from the engine's messenger, or with "Validation Error" where the layer prints for itself (Release).
BELOW_LIMIT = rb"descriptors exceed this driver's guaranteed"
KNOWN_ERROR = rb"VUID-vkCreateDescriptorSetLayout-support-09582"
REPORT_START = rb"\[ERROR\]|Validation Error"


def diagnostics(text, warnings):
    lines = text.splitlines()
    reports = sum(1 for line in lines if KNOWN_ERROR in line and re.search(REPORT_START, line))
    expected = BELOW_LIMIT in text and reports <= 1
    return [line for line in lines if not (expected and KNOWN_ERROR in line)
            and (re.search(DIAGNOSTIC, line)
                 or (warnings and b"[WARNING]" in line and not re.search(EXPECTED_WARNING, line)))]


def save(path, data):
    temp = path.with_name(f".{path.name}.smoke-tmp")
    temp.write_bytes(data)
    try:
        deadline = time.monotonic() + 3
        while True:
            try:
                os.replace(temp, path)
                return host.trace_clock_ns()
            except PermissionError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(.02)
    finally:
        temp.unlink(missing_ok=True)


class Sample:
    def __init__(self, process, directory, driver):
        self.process = process
        self.directory = directory
        self.log = directory / "run.log"
        self.frames = directory / "frames"
        # Pixels, origin at the top left of the client area, on every OS.
        self.window = host.wait_for_window(driver, process, 12, self.log)
        self.marker(b"First Vulkan frame presented")

    def wait(self, predicate, message, timeout=12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and self.process.poll() is None:
            result = predicate()
            if result:
                return result
            time.sleep(.015)
        raise RuntimeError(f"Timed out waiting for {message}. See {self.log}")

    def count(self, text):
        return self.log.read_bytes().count(text)

    def marker(self, text, count=1, timeout=12):
        self.wait(lambda: self.count(text) >= count, text, timeout)

    def key(self, name, down):
        self.window.key(name, down)

    def tap(self, name):
        self.key(name, True)
        self.key(name, False)

    def level(self, name, limit=16):
        # F4 cycles the project's scene order, which can include benchmark scenes, so keep
        # advancing until the requested level loads.
        marker = f"Loaded level '{name}.ravenscene'".encode()
        expected = self.count(marker) + 1
        for _ in range(limit):
            loads = self.count(b"Loaded level '") + 1
            self.tap("F4")
            # The glTF test scenes load for well over the default wait in Debug under synchronization validation.
            self.marker(b"Loaded level '", loads, timeout=60)
            if self.count(marker) >= expected:
                return
        raise RuntimeError(f"F4 did not reach {name} within {limit} levels. See {self.log}")

    def resize(self, width, height):
        if self.window.client_size() == (width, height):
            return
        marker = f"Swapchain created: {width} x {height}".encode()
        expected = self.count(marker) + 1
        self.window.resize(width, height)
        self.marker(marker, expected)

    def pickup(self, name, x, z, count):
        width, height = self.window.client_size()
        focal = height / (2 * math.tan(math.pi / 6))
        px = round(width / 2 + focal * x / 6)
        py = round(height / 2 - focal * (z - 1.6) / 6)
        picked = f"Picked pickup-{name}".encode()
        expected = self.count(picked) + 1
        self.window.click(px, py, True)
        self.window.click(px, py, False)
        self.marker(picked, expected)
        self.marker(f"Collected {count}/3".encode())

    def screenshot(self, name, reference=None, changed=None):
        def captures():
            files = sorted(self.frames.glob("*.ppm"), key=lambda path: int(path.stem))
            for path in files[:-5]:
                path.unlink(missing_ok=True)
            return files[-5:]

        captures()
        queued = re.findall(rb"Queued screeshot for frame: (\d+)", self.log.read_bytes())
        previous = int(queued[-1]) if queued else -1

        def ready():
            files = captures()
            if len(files) < 2 or int(files[-2].stem) <= previous:
                return None
            data = files[-2].read_bytes()
            width, height = self.window.client_size()
            header = data[:100].split(maxsplit=4)
            if len(data) < width * height * 3 or header[:4] != [b"P6", str(width).encode(),
                                                               str(height).encode(), b"255"]:
                return None
            if changed is not None and (data != reference) != changed:
                return None
            return data

        result = self.wait(ready, f"{name} screenshot")
        (self.directory / f"{name}.ppm").write_bytes(result)
        return result


@contextlib.contextmanager
def run_sample(executable, directory, args=(), capture=False, validate=False, screenshot_frames="0-1000000-20"):
    directory.mkdir()
    env = os.environ.copy()
    for name in ("VK_INSTANCE_LAYERS", "VK_LAYER_VALIDATE_SYNC", "VK_KHRONOS_VALIDATION_VALIDATE_SYNC",
                 "VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC", "VK_SCREENSHOT_FRAMES", "VK_SCREENSHOT_DIR"):
        env.pop(name, None)
    env["RAVEN_FRAME_TRACE"] = str(directory / "frames.csv")
    # Capture runs are validated too, synchronization included; validate alone takes no screenshots.
    if capture or validate:
        env["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"
        # The layer's current setting name. A build with a deliberate hazard (graph transitions that do not wait
        # for the previous use) reports SYNC-HAZARD with it and nothing without it (docs/VisualQualityDesign.md,
        # V10 exit check, CQ2-BLD-13).
        env["VK_KHRONOS_VALIDATION_VALIDATE_SYNC"] = "true"
        # Hazards are judged by what each shader reads and writes instead of by its descriptor types alone; it
        # found the bloom chain's missing write access.
        env["VK_KHRONOS_VALIDATION_SYNCVAL_SHADER_ACCESSES_HEURISTIC"] = "true"
    if capture:
        # The loader splits layer lists at the OS path separator: ";" on Windows, ":" elsewhere.
        env["VK_INSTANCE_LAYERS"] = os.pathsep.join(("VK_LAYER_LUNARG_screenshot", "VK_LAYER_KHRONOS_validation"))
        # Every 20th frame for the whole run by default: a display that presents faster reaches more frames in the same
        # steps (16,000 ran out at a 4K display's rate, 2026-12-11). Timing GI's response takes every second frame.
        env["VK_SCREENSHOT_FRAMES"] = screenshot_frames
        env["VK_SCREENSHOT_DIR"] = str(directory / "frames")
        (directory / "frames").mkdir()
    driver = host.Driver()
    env = host.launch_environment(driver, env)
    with (directory / "run.log").open("wb") as log:
        # The warning panel stays off: transient warnings must not enter compared screenshots, and the
        # checks read every problem from the log instead.
        process = subprocess.Popen([str(executable), "--no-warning-panel", *args], cwd=directory, env=env,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            sample = Sample(process, directory, driver)
            yield sample
            sample.window.close()
            check(process.wait(timeout=10) == 0, f"Sample did not exit cleanly. See {sample.log}")
            problems = diagnostics(sample.log.read_bytes(), validate)
            check(not problems, f"Native diagnostics in {sample.log}, first: "
                                f"{problems[0].decode(errors='replace')[:300] if problems else ''}")
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
            driver.close()


LIT_SHADER_PRESENTED = b"Lit shader reload presented:"
# A comment marker after RavenShade's color sum, so edits to the sum itself never move the fixture.
HEADER_MARKER = b"// live-check: the shaded result (scripts/Test-Live3D.py inserts a tint after this line)"


class LiveFiles:
    """The source files the live check edits, in a disposable snapshot."""

    def __init__(self, source):
        self.shader = source / "RavenEngine/Private/Renderer/Shaders/Color.frag.hlsl"
        # The Samples game root (docs/DataModelDesign.md, FD-17).
        self.game = source / "Games/Samples/Source/Interaction.cpp"
        content = source / "Games/Samples/Content"
        self.scene = content / "Levels/Collection.ravenscene"
        self.metadata = content / "Project.ravenproject"
        self.mesh = content / "Meshes/Cube.fbx"
        self.png = content / "Textures/UVGridAlternate.png"
        # Material files and material shaders reload too (docs/RenderingContentDesign.md, B0 contracts 6 and 7).
        self.paint = content / "Materials/Paint.ravenmaterial"
        self.stripes = content / "Shaders/Stripes.hlsl"
        # Lit shaders reload when the engine material header changes (docs/GpuDrivenDesign.md, G4).
        self.header = self.shader.parent / "Raven/Material.hlsli"
        # Every stage and include reloads since M5 (docs/HotReloadDesign.md, H2).
        self.vertex = self.shader.parent / "Color.vert.hlsl"
        self.cull = self.shader.parent / "Cull.comp.hlsl"
        self.scene_header = self.shader.parent / "GpuScene.hlsli"

    def all(self):
        return (self.shader, self.header, self.vertex, self.cull, self.scene_header, self.game, self.scene,
                self.metadata, self.mesh, self.png, self.paint, self.stripes)


class LiveRun:
    """One running sample under the live check, and what each edit measured: save to visible change or publication,
    and save to rejection."""

    def __init__(self, app, files, originals, capture):
        self.app = app
        self.files = files
        self.originals = originals
        self.capture = capture
        self.screenshot = app.screenshot if capture else lambda *args: None
        self.measurements = {}
        self.rejections = {}

    def presented(self, name, start, marker=LIT_SHADER_PRESENTED):
        # The engine logs the presentation clock of the first frame that shows a reload.
        lines = re.findall(re.escape(marker) + rb".*?clock (\d+) ns", self.app.log.read_bytes())
        self.measurements[name] = (start, int(lines[-1]), "presentation clock")

    def observed(self, name, start, unseen="observed publication", seen="observed changed screenshot"):
        self.measurements[name] = (start, host.trace_clock_ns(), seen if self.capture else unseen)

    def rejected(self, name, start):
        self.rejections[name] = (start, host.trace_clock_ns())


def tinted_header(original):
    tinted = original.replace(HEADER_MARKER, HEADER_MARKER + b"\n\tcolor *= float3(0.6, 1.0, 0.6);", 1)
    check(tinted != original, "Material header fixture moved")
    return tinted


def lit_shader_reloads(run, original_image):
    """Lit fragment edits: reloads, a syntax error and an interface mismatch kept out, a resize, an equal-size save
    with the old timestamp, and a superseded save. Returns the warm image the later cases compare against."""
    app, shader = run.app, run.files.shader
    original = run.originals[shader]

    def change(name, data, previous, preserve_timestamp=False):
        count = app.count(LIT_SHADER_PRESENTED) + 1
        stamp = shader.stat()
        start = save(shader, data)
        if preserve_timestamp:
            check(len(data) == stamp.st_size, "The equal-size shader fixture changed")
            os.utime(shader, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        app.marker(LIT_SHADER_PRESENTED, count)
        run.presented(name, start)
        return run.screenshot(name, previous, True)

    baseline = b"RavenShade(input, surface), 1.0"
    warm = original.replace(baseline, b"RavenShade(input, surface) * float3(1.0, 0.54, 0.36), 1.0")
    cool = original.replace(baseline, b"RavenShade(input, surface) * float3(0.45, 0.74, 1.0), 1.0")
    check(warm != original and cool != original, "Shader fixture moved")
    warm_image = change("shader-warm", warm, original_image)
    generation = app.count(LIT_SHADER_PRESENTED)
    bad = b"Cannot reload shader"
    count = app.count(bad) + 1
    start = save(shader, warm + b"\nfloat4 BrokenShader( {\n")
    app.marker(bad, count)
    run.rejected("shader-syntax", start)
    run.screenshot("syntax-retained", warm_image, False)
    check(app.count(LIT_SHADER_PRESENTED) == generation, "Failed shader was activated")
    # An extra stage input (location 10) is outside the lit interface the vertex shader provides.
    incompatible = cool.replace(b"RavenSceneOutput PSMain(RavenFragmentInput input)",
        b"RavenSceneOutput PSMain(RavenFragmentInput input, [[vk::location(10)]] float4 extra : TEXCOORD9)").replace(
        b"float3(0.45, 0.74, 1.0), 1.0", b"float3(0.45, 0.74, 1.0) + extra.rgb, 1.0")
    check(incompatible.count(b"extra") == 2, "Incompatible shader fixture moved")
    start = save(shader, incompatible)
    app.marker(b"Incompatible shader: unexpected input at location 10")
    run.rejected("shader-interface", start)
    run.screenshot("interface-retained", warm_image, False)
    check(app.count(LIT_SHADER_PRESENTED) == generation, "Incompatible shader was activated")
    cool_image = change("shader-recovered", cool, warm_image)
    app.resize(720, 480)
    run.screenshot("shader-resized")
    app.resize(600, 400)
    run.screenshot("shader-after-resize", cool_image, False)
    warm_image = change("shader-repeat", warm, cool_image, preserve_timestamp=True)
    count = app.count(LIT_SHADER_PRESENTED) + 1
    save(shader, cool)
    start = save(shader, original)
    app.resize(680, 460)
    app.marker(LIT_SHADER_PRESENTED, count)
    app.resize(600, 400)
    run.screenshot("shader-latest-snapshot", original_image, False)
    check(app.count(LIT_SHADER_PRESENTED) == count, "An intermediate shader save was published")
    run.presented("shader-superseded-save", start)
    return change("shader-restored-warm", warm, original_image)


def shader_header_reloads(run, warm_image):
    """An edit to the engine material header reloads every lit shader that includes it."""
    app, header = run.app, run.files.header
    count = app.count(LIT_SHADER_PRESENTED) + 1
    start = save(header, tinted_header(run.originals[header]))
    app.marker(LIT_SHADER_PRESENTED, count)
    run.presented("shader-header", start)
    run.screenshot("shader-header", warm_image, True)
    count = app.count(LIT_SHADER_PRESENTED) + 1
    save(header, run.originals[header])
    app.marker(LIT_SHADER_PRESENTED, count)
    run.screenshot("shader-header-restored", warm_image, False)


def stage_reloads(run, warm_image):
    """Vertex and compute reloads and their interface checks (M5, H2/H3)."""
    app, files, originals = run.app, run.files, run.originals

    def reload_stage(name, path, data, marker, previous, changed):
        count = app.count(marker) + 1
        start = save(path, data)
        app.marker(marker, count)
        run.presented(name, start, marker)
        return run.screenshot(name, previous, changed)

    def reject_stage(name, path, data, message, *more):
        start = save(path, data)
        for text in (message, *more):
            app.marker(text)
        run.rejected(name, start)
        run.screenshot(f"{name}-retained", warm_image, False)
        save(path, originals[path])
        # The restored source compiles to the published words, so nothing is published.
        time.sleep(1)

    vertex, cull, scene_header = files.vertex, files.cull, files.scene_header
    vertex_marker = b"Lit shader reload presented: Color.vert.hlsl"
    swizzled = originals[vertex].replace(b"output.Color = input.Color *", b"output.Color = float3(1.0, 0.45, 0.45) * input.Color *")
    check(swizzled != originals[vertex], "Vertex shader fixture moved")
    reload_stage("vertex", vertex, swizzled, vertex_marker, warm_image, True)
    reload_stage("vertex-restored", vertex, originals[vertex], vertex_marker, warm_image, False)
    cull_marker = b"GPU scene shader reload presented: Cull.comp.hlsl"
    halved = originals[cull].replace(b"if (slot >= Cull.ObjectCount)", b"if (slot >= Cull.ObjectCount / 2u)")
    check(halved != originals[cull], "Culling shader fixture moved")
    reload_stage("compute", cull, halved, cull_marker, warm_image, True)
    reload_stage("compute-restored", cull, originals[cull], cull_marker, warm_image, False)
    reject_stage("vertex-interface", vertex, originals[vertex].replace(b"nointerpolation uint Texture",
                 b"nointerpolation float Texture"), b"output at location 6 has 1 float components")
    reject_stage("compute-numthreads", cull, originals[cull].replace(b"[numthreads(64, 1, 1)]",
                 b"[numthreads(32, 1, 1)]"), b"numthreads is (32, 1, 1); the engine dispatches (64, 1, 1)")
    # One extra word at the start of the object record, anchored on the record's name rather than a field, so field
    # renames never move the fixture (rule 13).
    widened = re.sub(rb"(struct RavenObjectData(\r?\n)\{\r?\n)", rb"\1\tuint Extra;\2", originals[scene_header], count=1)
    check(widened != originals[scene_header], "Scene header fixture moved")
    reject_stage("scene-stride", scene_header, widened,
                 b"Color.vert.hlsl: Incompatible shader: set 2 binding 0 element stride 144",
                 b"Cull.comp.hlsl: Incompatible shader: set 0 binding 0 element stride 144")


# F7's order (Private/Core/GameSession.cpp), from the shaded view; Benchmark3D.py reads it from here.
VIEWS = ("shaded", "unlit", "normals", "wireframe", "shadow cascades", "ambient occlusion", "roughness", "metallic",
         "overdraw", "voxels", "probes", "reflections", "indirect light", "without GI", "probe age", "LODs",
         "probe states")
# GI's views, which F7 skips without the voxel copy (VulkanContext::IsRenderViewAvailable).
GI_VIEWS = ("voxels", "probes", "reflections", "indirect light", "without GI", "probe age", "probe states")


def render_views(run, warm_image):
    """F7 cycles every debug view once and returns to the shaded view."""
    app = run.app
    previous = warm_image
    views = list(VIEWS[1:])
    # A device without fillModeNonSolid (KosmicKrisp on macOS) has no wireframe view, and one without
    # fragmentStoresAndAtomics none of GI's views; F7 skips them.
    if app.count(b"Wireframe view unavailable") > 0:
        views.remove("wireframe")
    if app.count(b"Voxel copy, probes and their views unavailable") > 0:
        for view in GI_VIEWS:
            views.remove(view)
    for view in views:
        count = app.count(b"Render view: ") + 1
        app.tap("F7")
        app.marker(f"Render view: {view}".encode(), 1)
        check(app.count(b"Render view: ") == count, "F7 did not select one view")
        previous = run.screenshot(f"view-{view}", previous, True)
    app.tap("F7")
    app.marker(b"Render view: shaded")
    run.screenshot("view-shaded", warm_image, False)


def game_and_scene_reloads(run, warm_image):
    """A malformed scene is kept out; a game-rule edit reloads with the world kept, a failed game build keeps the
    active code, and the restored scene publishes again."""
    app, files, originals = run.app, run.files, run.originals
    scene, game = files.scene, files.game
    rejected = b"Cannot replace scene/project; keeping the active world"
    count = app.count(rejected) + 1
    start = save(scene, b"malformed smoke scene")
    app.marker(rejected, count)
    run.rejected("malformed-scene", start)
    run.screenshot("scene-retained", warm_image, False)

    original_rule = b"return collected == total;"
    edited_rule = b"""scene.View<const PickupComponent, ECS::StaticMeshComponent>().Each(
                    [](ECS::Entity, const PickupComponent& state, ECS::StaticMeshComponent& mesh)
                    {
                        if (state.Collected)
                            mesh.Tint = {.9f, .15f, .8f, 1};
                    });
                return collected + 1 >= total;"""
    changed_game = originals[game].replace(original_rule, edited_rule)
    check(changed_game != originals[game], "DLL fixture moved")
    activation = b"Game module activated, generation "
    count = app.count(activation) + 1
    start = save(game, changed_game)
    app.marker(activation, count, 60)
    edited_image = run.screenshot("dll-retains-pickup", warm_image, True)
    run.observed("game-rule", start, unseen="observed activation")
    failure = b"Game build failed; keeping active code"
    count = app.count(failure) + 1
    start = save(game, b"#error intentional game compile failure\n" + changed_game)
    app.marker(failure, count, 60)
    run.rejected("failed-game-build", start)
    run.screenshot("failed-dll-retained", edited_image, False)
    app.pickup("center", 0, .85, 2)
    app.key("W", True)
    try:
        app.marker(b"Goal completed.", timeout=6)
    finally:
        app.key("W", False)
    check(app.count(b"Collected 3/3") == 0, "Revised two-pickup rule did not remain active")

    count = app.count(activation) + 1
    save(game, originals[game])
    app.marker(activation, count, 60)
    count = app.count(b"Loaded level 'Collection.ravenscene'") + 1
    start = save(scene, originals[scene])
    app.marker(b"Loaded level 'Collection.ravenscene'", count)
    run.screenshot("scene-recovered")
    run.observed("scene-recovery", start)
    app.pickup("left", -1.6, 1.6, 1)
    app.marker(b"Collected 1/3", 2)


def asset_reloads(run):
    """Project metadata, a PNG and an FBX model reload in place."""
    app, files, originals = run.app, run.files, run.originals
    count = app.count(b"Published project metadata") + 1
    save(files.metadata, originals[files.metadata] + b"\n# live smoke metadata\n")
    app.marker(b"Published project metadata", count)
    app.level("Perspective")
    perspective = run.screenshot("perspective")
    count = app.count(b"Replaced image ") + 1
    start = save(files.png, files.png.with_name("UVGrid.png").read_bytes())
    app.marker(b"Replaced image ", count)
    png_image = run.screenshot("png-replaced", perspective, True)
    run.observed("png", start)
    count = app.count(b"FBX reload presented:") + 1
    start = save(files.mesh, files.mesh.with_name("Sphere.fbx").read_bytes())
    app.marker(b"FBX reload presented:", count)
    run.presented("fbx", start, b"FBX reload presented:")
    run.screenshot("fbx-replaced", png_image, True)


def material_reloads(run):
    """Material files and material shaders reload, a broken material shader is kept out, and material shaders follow
    the engine headers they include (CQ2-RRES-06)."""
    app, files, originals = run.app, run.files, run.originals
    paint, stripes, header = files.paint, files.stripes, files.header
    app.level("Puzzle")
    puzzle = run.screenshot("puzzle")
    count = app.count(b"Replaced material ") + 1
    start = save(paint, originals[paint].replace(b"\nlit\n", b"\nlit\nbase-color 1 0.54 0.36 1\n"))
    app.marker(b"Replaced material ", count)
    material_image = run.screenshot("material-replaced", puzzle, True)
    run.observed("material", start)
    striped = originals[stripes].replace(
        b"surface.BaseColor = lerp(surface.BaseColor, parameters.StripeColor.rgb, parameters.StripeColor.a);",
        b"surface.BaseColor = lerp(surface.BaseColor, float3(0.1, 0.2, 0.9), 0.8);")
    check(striped != originals[stripes], "Material shader fixture moved")
    count = app.count(b"Replaced shader ") + 1
    start = save(stripes, striped)
    app.marker(b"Replaced shader ", count)
    shader_image = run.screenshot("material-shader-replaced", material_image, True)
    run.observed("material-shader", start)
    bad = b"Stripes.hlsl: Cannot compile material shader"
    count = app.count(bad) + 1
    start = save(stripes, striped + b"\nfloat4 BrokenShader( {\n")
    app.marker(bad, count, 30)
    run.rejected("material-shader-syntax", start)
    run.screenshot("material-shader-retained", shader_image, False)
    count = app.count(b"Replaced shader ") + 1
    save(stripes, originals[stripes])
    app.marker(b"Replaced shader ", count)
    # The header tint reaches Stripes, and the lit shaders reload with it.
    count = app.count(b"Replaced shader ") + 1
    lit_count = app.count(LIT_SHADER_PRESENTED) + 1
    start = save(header, tinted_header(originals[header]))
    app.marker(b"Replaced shader ", count)
    run.observed("material-shader-header", start, seen="observed publication")
    app.marker(LIT_SHADER_PRESENTED, lit_count)
    run.screenshot("material-shader-header", puzzle, True)
    count = app.count(b"Replaced shader ") + 1
    lit_count = app.count(LIT_SHADER_PRESENTED) + 1
    save(header, originals[header])
    app.marker(b"Replaced shader ", count)
    app.marker(LIT_SHADER_PRESENTED, lit_count)
    count = app.count(b"Replaced material ") + 1
    save(paint, originals[paint])
    app.marker(b"Replaced material ", count)
    run.screenshot("material-restored", puzzle, False)


def reload_report(run, trace):
    frames = read_trace(trace)
    reported = {
        name: {("save_to_publication_ms" if clock in ("observed activation", "observed publication")
                else "save_to_visible_ms"): milliseconds(end - start), "clock": clock,
               "max_frame_ms": max(intervals(frames, start, end)),
               "max_frame_work_ms": max(milliseconds(work) for time_ns, work in frames if start <= time_ns <= end)}
        for name, (start, end, clock) in run.measurements.items()
    }
    for name, (start, end) in run.rejections.items():
        reported[name] = {"save_to_rejection_ms": milliseconds(end - start),
                          "max_frame_ms": max(intervals(frames, start, end))}
    return reported


def live(executable, source, directory, capture=True):
    # F4 passes through Materials and Sponza, which load only with the test models; without them it stops there.
    check(any((source / "Games/Samples/Content/External/Khronos").glob("*/*")),
          "The live check needs the glTF test models: run scripts/FetchTestModels.py with --tool first.")
    files = LiveFiles(source)
    originals = {path: path.read_bytes() for path in files.all()}
    try:
        # Unchanged screenshots must match exactly, which temporal anti-aliasing's jitter and GI's turning probe rays
        # never allow. The render scale is pinned so a saved profile or the automatic scale cannot change them.
        with run_sample(executable, directory, ["--anti-aliasing", "none", "--gi", "off", "--render-scale", "1"],
                        capture=capture) as app:
            run = LiveRun(app, files, originals, capture)
            app.marker(b"the module rebuilds on save")
            app.marker(b"Watching shaders in")
            app.marker(b"Watching project")
            app.resize(600, 400)
            for name in ("Gallery", "Assemblies", "Puzzle", "Collection"):
                app.level(name)
            app.pickup("left", -1.6, 1.6, 1)
            original_image = run.screenshot("original")
            warm_image = lit_shader_reloads(run, original_image)
            shader_header_reloads(run, warm_image)
            stage_reloads(run, warm_image)
            render_views(run, warm_image)
            game_and_scene_reloads(run, warm_image)
            asset_reloads(run)
            material_reloads(run)
    finally:
        for path, data in originals.items():
            if path.read_bytes() != data:
                save(path, data)
    return reload_report(run, directory / "frames.csv")


def read_trace(path):
    with path.open(newline="") as file:
        return [(int(row["start_ns"]), int(row["work_ns"])) for row in csv.DictReader(file) if row["drawable"] == "1"]


def milliseconds(ns):
    return round(ns / 1_000_000, 3)


def intervals(frames, start, end):
    return [milliseconds(b - a) for (a, _), (b, _) in zip(frames, frames[1:]) if a <= end and b >= start]


def summary(values):
    values = sorted(values)
    return {f"p{percent}": values[math.ceil(len(values) * percent / 100) - 1] for percent in (50, 95, 99)}


def idle(executable, directory, args):
    with run_sample(executable, directory, args) as app:
        app.resize(600, 400)
        for name in ("Gallery", "Assemblies", "Puzzle", "Collection"):
            app.level(name)
        time.sleep(2)
        start = host.trace_clock_ns()
        cpu_start = host.process_cpu_ns(app.process.pid)
        time.sleep(8)
        cpu_end = host.process_cpu_ns(app.process.pid)
        end = host.trace_clock_ns()
        if args:
            check(not re.search(rb"Watching (?:project|scene|asset|lit fragment)|Building game module in background",
                                app.log.read_bytes()), "Source watcher ran under --no-watch")
    frames = read_trace(directory / "frames.csv")
    work_times = [milliseconds(work) for stamp, work in frames if start <= stamp <= end]
    return {"process_cpu_ms_per_frame": milliseconds((cpu_end - cpu_start) / len(work_times)),
            "work_ms": summary(work_times),
            "frame_ms": summary(intervals(frames, start, end))}


# Hall: automatic exposure, local lights and their shadows (docs/VisualQualityDesign.md, V6).
HALL = "3c98e81c-66cb-472d-96a2-cf97d1bf1e36"


def gathered_graph(app, source):
    """The main live run has GI off, so GI's gather (high only) runs here: every F7 view, each quality tier, a resize
    and a reload of the light both the gather and the reflections include, under synchronization validation (GI-G
    steps 6 and 7). Returns whether it ran: without the voxel copy there is no gather to check."""
    if app.count(b"Voxel copy, probes and their views unavailable") > 0:
        return False
    for view in VIEWS[1:] + VIEWS[:1]:
        if view == "wireframe" and app.count(b"Wireframe view unavailable") > 0:
            continue
        count = app.count(b"Render view: ") + 1
        app.tap("F7")
        app.marker(b"Render view: ", count, timeout=30)
        check(app.count(f"Render view: {view}".encode()) >= 1, f"F7 did not reach the {view} view")
        time.sleep(.3)
    # Shift+F7 goes high, low, medium and back to high; each change rebuilds the frame renderer.
    for quality in ("low", "medium", "high"):
        marker = f"Graphics quality {quality},".encode()
        expected = app.count(marker) + 1
        app.window.mods("s")
        app.tap("F7")
        app.window.mods("")
        app.marker(marker, expected, timeout=60)
        time.sleep(1)
    width, height = app.window.client_size()
    app.resize(width * 3 // 4, height * 3 // 4)
    time.sleep(1)
    app.resize(width, height)
    time.sleep(1)
    light = source / "RavenEngine" / "Private" / "Renderer" / "Shaders" / "SurfaceLight.hlsli"
    original = light.read_bytes()
    dimmer = original.replace(b"static const float Brightest = 4.0;", b"static const float Brightest = 2.0;")
    check(dimmer != original, "Surface light fixture moved")
    marker = b"Probe shader reload presented: "
    try:
        for data in (dimmer, original):
            expected = app.count(marker) + 1
            save(light, data)
            app.marker(marker, expected, timeout=60)
            report = app.log.read_bytes().split(marker)[-1].split(b"\n")[0]
            check(b"ScreenProbes.comp.hlsl" in report and b"Reflections.comp.hlsl" in report,
                  f"The surface light's reload missed a program: {report.decode(errors='replace')}")
    finally:
        # The snapshot stays as evidence, so it keeps the tree's shader whatever failed.
        if light.read_bytes() != original:
            save(light, original)
    time.sleep(1)
    return True


def validated_graph(executable, directory, anti_aliasing, source):
    # The graphs players see, under synchronization validation: the main live run has no anti-aliasing, so its
    # screenshots can match exactly (CQ2-BLD-13). run_sample fails on any diagnostic or engine warning.
    # High, so GI's gather runs whatever the machine's saved tier.
    with run_sample(executable, directory, ["--scene", HALL, "--anti-aliasing", anti_aliasing, "--quality", "high"],
                    validate=True) as app:
        app.marker(b"Loaded level 'Hall.ravenscene'", timeout=60)
        # Long enough for automatic exposure to measure and adapt over many frames.
        time.sleep(3)
        return anti_aliasing == "taa" and gathered_graph(app, source)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    host.require_driver()
    parser.add_argument("preset", choices=host.PRESETS)
    preset = parser.parse_args().preset
    repo = Path(__file__).resolve().parent.parent
    report = repo / "out" / f"live3d-{preset}-{uuid.uuid4().hex[:7]}"
    source = report / "source"
    source.mkdir(parents=True)
    print(f"Default-launch evidence is under {report}", flush=True)
    copy_source_tree(repo, source)
    with (report / "build.log").open("wb") as output:
        try:
            subprocess.run(["cmake", "--preset", preset], cwd=source, stdout=output,
                           stderr=subprocess.STDOUT, check=True)
            subprocess.run(["cmake", "--build", f"out/build/{preset}", "--parallel", "4"], cwd=source,
                           stdout=output, stderr=subprocess.STDOUT, check=True)
        except subprocess.CalledProcessError as error:
            raise RuntimeError(f"Isolated build failed. See {report / 'build.log'}") from error

    runtime = source / "out" / "build" / preset / "RavenEngine"
    executable = host.executable(runtime, "RavenEngine")
    results = {"reloads": live(executable, source, report / "live")}
    print("Default launch and live reload checks passed.", flush=True)
    gathered = [validated_graph(executable, report / f"validated-{anti_aliasing}", anti_aliasing, source)
                for anti_aliasing in ("taa", "smaa")]
    print("Validated TAA and SMAA graphs passed, " + ("with GI's gather through every view, tier, a resize and a reload."
          if any(gathered) else "without GI's gather: the voxel copy is unavailable, so it was not checked."),
          flush=True)
    if preset == host.RELEASE:
        results["reloads_without_layers"] = live(executable, source, report / "live-no-layers", capture=False)
        results["idle_samples"] = []
        for index, args in enumerate((("--no-watch",), (), (), ("--no-watch",), ("--no-watch",), ())):
            label = "no-watch" if args else "default"
            sample = idle(executable, report / f"idle-{index}-{label}", args)
            results["idle_samples"].append({"mode": label, **sample})
        relocated = report / "relocated"
        relocated.mkdir()
        for name in (executable.name, host.core_library(), host.game_module("Samples")):
            shutil.copy2(runtime / name, relocated / name)
        shutil.copytree(runtime / "Content", relocated / "Content")
        shutil.copytree(runtime / "Games", relocated / "Games")
        with run_sample(relocated / executable.name, report / "relocated-run", ("--no-watch",)) as app:
            app.marker(b"using staged content")
            for name in ("Gallery", "Assemblies", "Puzzle", "Collection"):
                app.level(name)
            app.pickup("left", -1.6, 1.6, 1)
            check(str(relocated).encode() in app.log.read_bytes(), "Relocated executable did not log its staged root")
    (report / "results.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(json.dumps(results, indent=2), flush=True)


if __name__ == "__main__":
    main()
