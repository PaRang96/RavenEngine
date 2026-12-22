"""The editor's checks and measurements (docs/EditorDesign.md, section 8), driven through RavenHost on Windows and macOS.

Builds a disposable source snapshot with the generated 100k-entity scene, then drives the editor in it, so the
scenes it saves are the snapshot's and the user's own Raven folder is never touched (--user-settings). Each
check reads the engine's log; a failed check is reported and the others still run. Evidence goes to
out/editor-check-*/ with a summary.md that lists every result.

    python scripts/Test-Editor.py [--preset x64-release] [--snapshot <built snapshot>] [--only <check>]...

The player check builds an Arena player in the snapshot and starts it; like any player run, it keeps its log in the
Arena player's data folder (on Windows the user's own, which the system names; elsewhere a folder of the report).

Do not use the mouse or keyboard while it runs: on Windows the window takes posted input, and a real pointer
moving over it during a drag would move the drag too.
"""

import argparse
import hashlib
import json
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile
import time

import RavenHost as host
from RavenHost import check

ROOT = host.ROOT
LIVE = runpy.run_path(str(ROOT / "scripts/Test-Live3D.py"))
BENCHMARK = runpy.run_path(str(ROOT / "scripts/Benchmark3D.py"))
LARGE = 100000
LARGE_SCENE = BENCHMARK["STRESS"][LARGE]
# The editing shortcut: Command on a Mac, Control elsewhere (docs/EditorDesign.md, F5). The developer keys keep Control.
SHORTCUT = "c" if host.SYSTEM == "macos" else "t"
# Every session runs at this client size in pixels, so a scene's camera puts each entity at the same pixel on every
# display; only the handles, sized in points, scale with the display.
EXTENT = 1280, 720
# Samples' Perspective scene at EXTENT: a pixel on the cube, where its handle stands (its position), and the
# direction the move handle's X arrow points.
CUBE = 520, 450
CUBE_HANDLE = 537, 428
X_ARROW = 1.0, 0.0
# The 100k scene: an entity under the centre of the view, and its handle.
LARGE_ENTITY = EXTENT[0] // 2, EXTENT[1] // 2
LARGE_HANDLE = 640, 359
HANDLE_POINTS = 100
SAVED = re.compile(rb"Saved '([^']+)': (\d+) entities, (\d+) bytes; the frame held ([\d.]+) ms for the capture, and the "
                   rb"background encoded and wrote it in ([\d.]+) ms")
HISTORY = re.compile(rb"(Undo|Redo): (\d+) to undo, (\d+) to redo \(([\d.]+) ms\)")


class Session:
    """One engine process driven through its window, with its log."""

    def __init__(self, check_run, name, args, watch=True, executable=None, player=False):
        self.run = check_run
        self.directory = check_run.report / name
        self.directory.mkdir()
        self.log = self.directory / "run.log"
        # A player takes every development option as the game's, so a folder after one would be a usage error.
        options = ["--no-warning-panel", *([] if player else ["--user-settings", str(check_run.user)]), *args]
        if not watch and not player:
            options.append("--no-watch")
        self.driver = host.Driver()
        environment = host.launch_environment(self.driver)
        for variable in ("VK_INSTANCE_LAYERS", "VK_SCREENSHOT_FRAMES", "VK_SCREENSHOT_DIR"):
            environment.pop(variable, None)
        # A player keeps its data in the system's per-user folder, which HOME names off Windows.
        if host.SYSTEM != "windows":
            environment["HOME"] = str(check_run.report / "home")
        executable = executable or check_run.executable
        self.output = self.log.open("wb")
        self.process = subprocess.Popen([str(executable), *options], cwd=executable.parent, env=environment,
                                        stdout=self.output, stderr=subprocess.STDOUT)
        try:
            self.window = host.wait_for_window(self.driver, self.process, 120, self.log)
            self.marker(b"First Vulkan frame presented", timeout=120)
            if self.window.client_size() != EXTENT:
                self.window.resize(*EXTENT)
                self.marker("Swapchain created: {} x {}".format(*EXTENT).encode())
            self.scale = self.window.scale() / 100
        except BaseException:
            self.kill()
            raise

    def text(self):
        return self.log.read_bytes()

    def count(self, text):
        return self.text().count(text)

    def marker(self, text, count=1, timeout=30):
        deadline = time.monotonic() + timeout
        while self.count(text) < count:
            check(self.process.poll() is None, f"The engine exited while waiting for {text!r}. See {self.log}")
            check(time.monotonic() < deadline, f"Timed out waiting for {text!r}. See {self.log}")
            time.sleep(.02)

    def next(self, text, action, timeout=30):
        """Runs action and waits for one more line containing text; returns the newest such line."""
        expected = self.count(text) + 1
        action()
        self.marker(text, expected, timeout)
        return [line for line in self.text().splitlines() if text in line][-1]

    def settle(self, seconds=.4):
        time.sleep(seconds)

    def tap(self, key, modifiers=""):
        if modifiers:
            self.window.mods(modifiers)
        self.window.key(key, True)
        self.window.key(key, False)
        if modifiers:
            self.window.mods("")
        self.settle()

    def click(self, x, y, modifiers=""):
        self.window.mods(modifiers)
        self.window.mouse("move", x, y)
        self.window.mouse("down", x, y)
        self.window.mouse("up", x, y)
        self.window.mods("")
        self.settle()

    def drag(self, start, end, steps=10, before_release=None):
        self.window.mouse("move", *start)
        self.window.mouse("down", *start)
        for step in range(1, steps + 1):
            point = [round(a + (b - a) * step / steps) for a, b in zip(start, end)]
            self.window.mouse("drag", *point)
            time.sleep(.03)
        if before_release:
            before_release()
        self.window.mouse("up", *end)
        self.settle()

    def arrow(self, origin, direction, fraction=.7):
        """A point on a handle's arrow, fraction of its length from origin."""
        length = HANDLE_POINTS * self.scale * fraction
        return round(origin[0] + direction[0] * length), round(origin[1] + direction[1] * length)

    def close(self):
        self.window.close()
        try:
            code = self.process.wait(timeout=60)
        finally:
            self.finish()
        check(code == 0, f"The engine exited with {code}. See {self.log}")
        problems = LIVE["diagnostics"](self.text(), False)
        check(not problems, f"Errors in {self.log}, first: {problems[0].decode(errors='replace')[:300] if problems else ''}")

    def kill(self):
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        self.finish()

    def finish(self):
        self.driver.close()
        self.output.close()


class CheckRun:
    def __init__(self, report, source, preset):
        self.report = report
        self.source = source
        self.preset = preset
        self.executable = host.executable(BENCHMARK["runtime"](source, preset), "RavenEngine")
        self.user = report / "user"
        self.results = []
        # The checks save on purpose; each starts from the scene as the snapshot had it.
        self.original = self.scene("Perspective.ravenscene").read_bytes()

    def reset(self):
        self.scene("Perspective.ravenscene").write_bytes(self.original)
        shutil.rmtree(self.user / "Recovery", ignore_errors=True)

    def session(self, name, args, **options):
        return Session(self, name, args, **options)

    def record(self, group, item, result, measured=None, target=None):
        row = {"group": group, "item": item, "result": result, "measured": measured, "target": target}
        self.results.append(row)
        print(f"[{group}] {item}: {result}" + (f" ({measured}" + (f"; target {target}" if target else "") + ")" if measured else ""), flush=True)

    def scene(self, name):
        return self.source / "Games/Samples/Content/Levels" / name

    def recovery_copies(self):
        folder = self.user / "Recovery"
        return sorted(folder.rglob("*.ravenscene")) if folder.exists() else []


def number(pattern, line, group=1):
    match = re.search(pattern, line)
    check(match, f"Unexpected line: {line!r}")
    return float(match.group(group))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()[:12]


def check_play_and_stop(run):
    """Exit item 1 and measurement 3: --edit-check in two games and the 100k scene."""
    cases = [("Samples", [], 300), ("Arena", [], 300), ("Samples", ["--scene", LARGE_SCENE], 120)]
    for game, extra, frames in cases:
        name = f"play-stop-{game}" + ("-100k" if extra else "")
        directory = run.report / name
        directory.mkdir()
        log = directory / "run.log"
        with log.open("wb") as output:
            code = subprocess.run([str(run.executable), "--no-warning-panel", "--no-watch", "--user-settings",
                                   str(run.user), "--game", game, *extra, "--edit-check", str(frames)],
                                  cwd=run.executable.parent, stdout=output, stderr=subprocess.STDOUT, timeout=900).returncode
        text = log.read_bytes()
        passed = re.search(rb"The Play and Stop check passed: after (\d+) played frames, in which the game changed (\d+) "
                           rb"component section\(s\) of its copy, the edited world's capture is byte-identical \((\d+) bytes\)", text)
        check(code == 0 and passed, f"The Play and Stop check failed in {game}. See {log}")
        first = number(rb"First played frame ([\d.]+) ms after Play", text)
        copied = number(rb"copied in ([\d.]+) ms", text)
        stopped = number(rb"Stopped playing in ([\d.]+) ms", text)
        label = game + (" 100k" if extra else "")
        run.record("Exit 1", f"Play and Stop byte-identical, {label}",
                   f"passed: {int(passed.group(3))} bytes, the game changed {int(passed.group(2))} sections")
        if extra:
            run.record("Measurement 3", "Play to first played frame, 100k scene", "inside" if first <= 1000 else "OVER",
                       f"{first:.0f} ms (copy {copied:.0f} ms, Stop {stopped:.0f} ms)", "≤ 1000 ms")


def check_editing(run):
    """F5 keys, F6 selection, F7 handles, exit item 1's selection, F8 save and its reopening."""
    scene = run.scene("Perspective.ravenscene")
    with_cube = None
    session = run.session("editing", ["--game", "Samples", "--edit"])
    try:
        session.marker(b"Editing 'Perspective.ravenscene'")
        session.next(b"Undo: Nothing to undo", lambda: session.tap("Z", SHORTCUT))
        session.next(b"Redo: Nothing to redo", lambda: session.tap("Z", SHORTCUT + "s"))
        run.record("F5", "Undo and Redo keys with an empty history", "passed")
        session.next(b"Selected 1: cube", lambda: session.click(*CUBE))
        run.record("F6", "A click selects the entity under it", "passed")
        start = session.arrow(CUBE_HANDLE, X_ARROW)
        moved = session.next(b"Moved cube by", lambda: session.drag(start, (start[0] + 80, start[1])))
        undo = session.next(b"Undo: 0 to undo, 1 to redo", lambda: session.tap("Z", SHORTCUT))
        redo = session.next(b"Redo: 1 to undo, 0 to redo", lambda: session.tap("Z", SHORTCUT + "s"))
        run.record("F7", "The X arrow moves the cube; undo and redo", "passed", moved.split(b": ", 1)[-1].decode())
        session.next(b"Cancelled the drag", lambda: session.drag(start, (start[0] + 60, start[1]),
                                                                 before_release=lambda: session.tap("Escape")))
        run.record("F7", "Esc during a drag", "passed")
        session.next(b"Playing a copy of 'Perspective.ravenscene'", lambda: session.tap("F8"), timeout=60)
        session.next(b"Stopped playing", lambda: session.tap("F8", "t"))
        session.next(b"Hid 1; 1 hidden", lambda: session.tap("H"))
        session.next(b"Showed 1 hidden", lambda: session.tap("H", "a"))
        run.record("Exit 1", "The selection survives Play and Stop", "passed")
        saved = session.next(b"Saved 'Perspective.ravenscene'", lambda: session.tap("S", SHORTCUT))
        with_cube = scene.read_bytes()
        loads = session.count(b"Loaded level '")
        session.settle(3)
        check(session.count(b"Loaded level '") == loads, "The editor reloaded the scene it saved")
        held = number(SAVED, saved, 4)
        run.record("F8", "Save, with no reload of the saved file", "passed",
                   f"{len(with_cube)} bytes, frame held {held:.1f} ms")
        undo_ms = max(number(HISTORY, undo, 4), number(HISTORY, redo, 4))
        session.close()
    except BaseException:
        session.kill()
        raise
    session = run.session("reopen", ["--game", "Samples", "--edit"])
    try:
        session.marker(b"Editing 'Perspective.ravenscene'")
        session.next(b"Saved 'Perspective.ravenscene'", lambda: session.tap("S", SHORTCUT))
        check(scene.read_bytes() == with_cube, "Saving the reopened scene changed its file")
        run.record("F8", "Reopened and saved again: the same bytes", "passed", digest(scene))
        session.close()
    except BaseException:
        session.kill()
        raise
    run.record("Measurement 4", "Undo or redo of a single-entity step, small scene", "inside" if undo_ms <= 16.7 else "OVER",
               f"{undo_ms:.2f} ms", "within one frame")


def edit_and_play(session):
    """Moves the cube unsaved, then plays, which writes a recovery copy."""
    session.next(b"Selected 1: cube", lambda: session.click(*CUBE))
    start = session.arrow(CUBE_HANDLE, X_ARROW)
    session.next(b"Moved cube by", lambda: session.drag(start, (start[0] + 80, start[1])))
    session.next(b"Wrote a recovery copy of 'Perspective.ravenscene'", lambda: session.tap("F8"), timeout=60)


def check_recovery(run):
    """F8 and exit item 4: a killed process offers its copy; recover, and discard."""
    scene = run.scene("Perspective.ravenscene")
    before = scene.read_bytes()
    offer = b"A recovery copy of 'Perspective.ravenscene'"
    for name, answer, reply in (("recover", "R", b"Recovered 'Perspective.ravenscene'"),
                                ("discard", "D", b"Discarded 1 recovery copy")):
        scene.write_bytes(before)
        session = run.session(f"{name}-killed", ["--game", "Samples", "--edit"])
        try:
            session.marker(b"Editing 'Perspective.ravenscene'")
            edit_and_play(session)
        finally:
            session.kill()
        check(run.recovery_copies(), "Play wrote no recovery copy")
        session = run.session(name, ["--game", "Samples", "--edit"])
        try:
            session.marker(offer)
            session.next(reply, lambda: session.tap(answer, SHORTCUT + "s"))
            if answer == "R":
                session.next(b"Undo: Nothing to undo", lambda: session.tap("Z", SHORTCUT))
                session.next(b"Saved 'Perspective.ravenscene'", lambda: session.tap("S", SHORTCUT))
                check(scene.read_bytes() != before, "The recovered edit did not reach the saved file")
                run.record("Exit 4", "A killed process offers its copy; recovered and saved", "passed")
            else:
                check(not run.recovery_copies(), "Discarding left a recovery copy")
                run.record("Exit 4", "The offered copy discarded: none left", "passed")
            session.close()
        except BaseException:
            session.kill()
            raise


def check_outside_changes(run):
    """F8: a changed file reloads while nothing is unsaved, and waits while edits are; keep, then load."""
    scene = run.scene("Perspective.ravenscene")
    original = scene.read_bytes()
    session = run.session("outside", ["--game", "Samples", "--edit"])
    try:
        session.marker(b"Editing 'Perspective.ravenscene'")
        session.next(b"Selected 1: cube", lambda: session.click(*CUBE))
        start = session.arrow(CUBE_HANDLE, X_ARROW)
        session.next(b"Moved cube by", lambda: session.drag(start, (start[0] + 80, start[1])))
        session.next(b"Saved 'Perspective.ravenscene'", lambda: session.tap("S", SHORTCUT))
        moved = scene.read_bytes()
        session.settle(2)
        session.next(b"Loaded level 'Perspective.ravenscene'", lambda: scene.write_bytes(original), timeout=30)
        run.record("F8", "An outside change with nothing unsaved reloads", "passed")
        session.next(b"Moved cube by", lambda: session.drag(start, (start[0] + 80, start[1])))
        waiting = b"changed on disk while it has unsaved edits"
        session.next(waiting, lambda: scene.write_bytes(moved), timeout=30)
        session.next(b"Kept your edits", lambda: session.tap("K", SHORTCUT + "s"))
        run.record("F8", "With unsaved edits it waits; Keep keeps them", "passed")
        loads = session.count(b"Loaded level 'Perspective.ravenscene'")
        scene.write_bytes(original)
        session.settle(3)
        check(session.count(b"Loaded level 'Perspective.ravenscene'") == loads, "A change reloaded over kept edits")
        session.next(b"Loaded level 'Perspective.ravenscene'", lambda: session.tap("L", SHORTCUT + "s"))
        check(b"The edited scene was replaced" not in session.text(), "Loading the file warned of lost edits")
        session.next(b"Undo: Nothing to undo", lambda: session.tap("Z", SHORTCUT))
        run.record("F8", "Load replaces the edits with the file, with nothing to undo", "passed")
        session.close()
    except BaseException:
        session.kill()
        raise


def check_unsaved_edits(run):
    """Unsaved edits survive F3, F4, a move of the scene's file, and closing the window."""
    scene = run.scene("Perspective.ravenscene")
    moved = run.scene("Perspective-moved.ravenscene")
    loaded = b"Loaded level '"
    session = run.session("unsaved", ["--game", "Samples", "--edit"])
    try:
        session.marker(b"Editing 'Perspective.ravenscene'")
        session.next(b"Loaded level 'Perspective.ravenscene'", lambda: session.tap("F3"))
        session.next(b"Selected 1: cube", lambda: session.click(*CUBE))
        start = session.arrow(CUBE_HANDLE, X_ARROW)
        session.next(b"Moved cube by", lambda: session.drag(start, (start[0] + 80, start[1])))
        loads = session.count(loaded)
        session.next(b"so the scene was not restarted", lambda: session.tap("F3"))
        session.next(b"so the scene was not changed", lambda: session.tap("F4"))
        run.record("Unsaved edits", "F3 reloads with nothing unsaved; F3 and F4 are refused with edits", "passed")
        session.next(b"The project moved the open scene to", lambda: scene.rename(moved))
        session.settle(1)
        check(b"changed on disk while" not in session.text(), "A moved file with the same content asked about a change")
        session.next(b"Undo: 0 to undo, 1 to redo", lambda: session.tap("Z", SHORTCUT))
        session.next(b"Redo: 1 to undo, 0 to redo", lambda: session.tap("Z", SHORTCUT + "s"))
        check(session.count(loaded) == loads, "The edited scene was replaced")
        run.record("Unsaved edits", "Moving the scene's file keeps them, with their history", "passed")
        # A choice to load covers one change: when that load fails, the next change waits again.
        content = moved.read_bytes()
        waiting = b"changed on disk while it has unsaved edits"
        session.next(waiting, lambda: moved.write_bytes(content[:len(content) // 2]))
        session.next(b"keeping the active world until the file changes", lambda: session.tap("L", SHORTCUT + "s"))
        session.next(waiting, lambda: moved.write_bytes(content))
        session.next(b"Kept your edits", lambda: session.tap("K", SHORTCUT + "s"))
        moved.unlink()
        session.next(b"Not saved: ", lambda: session.tap("S", SHORTCUT))
        moved.write_bytes(content)
        session.settle(1)
        check(session.count(loaded) == loads, "The edited scene was replaced")
        run.record("Unsaved edits", "A failed load and a missing file keep them", "passed")
        check(not run.recovery_copies(), "A recovery copy was written before the close")
        session.close()
        check(session.count(b"Closing with unsaved edits") == 1 and len(run.recovery_copies()) == 1,
              f"Closing the window wrote no recovery copy. See {session.log}")
    except BaseException:
        session.kill()
        raise
    finally:
        if moved.exists():
            moved.rename(scene)
    session = run.session("unsaved-reopened", ["--game", "Samples", "--edit"])
    try:
        session.marker(b"A recovery copy of 'Perspective.ravenscene'")
        session.next(b"Recovered 'Perspective.ravenscene'", lambda: session.tap("R", SHORTCUT + "s"))
        session.next(b"Saved 'Perspective.ravenscene'", lambda: session.tap("S", SHORTCUT))
        check(scene.read_bytes() != run.original, "The recovered edit did not reach the saved file")
        run.record("Unsaved edits", "Closing the window keeps them; the next start recovers them", "passed")
        session.close()
        check(not run.recovery_copies(), "Closing with nothing unsaved left a recovery copy")
    except BaseException:
        session.kill()
        raise


def check_open_from_game(run):
    """F5: Ctrl+F8 in a development run without --edit opens the editor on the scene's file."""
    session = run.session("open-from-game", ["--game", "Samples"])
    try:
        session.marker(b"Loaded level 'Perspective.ravenscene'")
        session.next(b"Editing 'Perspective.ravenscene'", lambda: session.tap("F8", "t"))
        session.next(b"Undo: Nothing to undo", lambda: session.tap("Z", SHORTCUT))
        run.record("F5", "Ctrl+F8 opens the editor from a running game", "passed")
        session.close()
    except BaseException:
        session.kill()
        raise


def check_large_scene(run):
    """Measurements 4 and 5 on the 100k scene: undo and redo, and the save's held frame."""
    scene = run.scene("Benchmark-100000.ravenscene")
    before = scene.read_bytes()
    session = run.session("large", ["--game", "Samples", "--scene", LARGE_SCENE, "--edit"], watch=False)
    staged = run.executable.parent / "Games/Samples/Content/Levels/Benchmark-100000.ravenscene"
    try:
        session.marker(b"Editing 'Benchmark-100000.ravenscene'", timeout=120)
        saved = session.next(b"Saved 'Benchmark-100000.ravenscene'", lambda: session.tap("S", SHORTCUT), timeout=120)
        held, wrote = number(SAVED, saved, 4), number(SAVED, saved, 5)
        check(staged.read_bytes() == before, "Saving the unchanged 100k scene changed its bytes")
        run.record("Measurement 5", "Save of the 100k scene: time the frame is held", "inside (the capture alone)",
                   f"held {held:.1f} ms; the job wrote {int(number(SAVED, saved, 3)):,} bytes in {wrote:.0f} ms",
                   "≤ the capture time")
        selected = session.next(b"Selected 1:", lambda: session.click(*LARGE_ENTITY))
        name = selected.split(b"Selected 1: ", 1)[1].strip()
        start = session.arrow(LARGE_HANDLE, X_ARROW)
        session.next(b"Moved " + name, lambda: session.drag(start, (start[0] + 60, start[1])))
        times = []
        for key, modifiers, text in (("Z", SHORTCUT, b"Undo: 0 to undo"), ("Z", SHORTCUT + "s", b"Redo: 1 to undo")) * 2:
            times.append(number(HISTORY, session.next(text, lambda: session.tap(key, modifiers)), 4))
        run.record("Measurement 4", "Undo or redo of a single-entity step, 100k scene",
                   "inside" if max(times) <= 16.7 else "OVER", f"{max(times):.2f} ms at most", "within one frame")
        session.close()
    except BaseException:
        session.kill()
        raise


def check_player(run):
    """Exit item 6: a player build ignores the editor's launch options and keys."""
    with (run.report / "player-build.log").open("wb") as output:
        subprocess.run([sys.executable, "scripts/BuildPlayer.py", "--preset", run.preset, "--profile", "arena"],
                       cwd=run.source, stdout=output, stderr=subprocess.STDOUT, check=True)
    players = sorted((run.source / "out/player").glob("*/arena"))
    check(len(players) == 1, "BuildPlayer.py made no Arena player")
    executable = host.executable(players[0], "Arena")
    session = run.session("player", ["--edit", "--edit-check", "--ui-probe"], executable=executable, player=True)
    try:
        session.marker(b"Loaded level 'Arena.ravenscene'", timeout=60)
        for key, modifiers in (("F8", "t"), ("F8", ""), ("S", SHORTCUT), ("Z", SHORTCUT)):
            session.tap(key, modifiers)
        session.settle(2)
        text = session.text()
        for editor in (b"Editing '", b"Playing a copy", b"Saved '", b"Play and Stop check", b"Undo:"):
            check(editor not in text, f"The player responded with {editor!r}. See {session.log}")
        run.record("Exit 6", "A player build cannot open the editor", "passed",
                   "--edit, --edit-check and --ui-probe ignored; Ctrl+F8, F8, the save and undo keys did nothing")
        session.close()
    except BaseException:
        session.kill()
        raise


CHECKS = {"play-stop": check_play_and_stop, "editing": check_editing, "recovery": check_recovery,
          "outside": check_outside_changes, "unsaved": check_unsaved_edits, "open-from-game": check_open_from_game,
          "large": check_large_scene, "player": check_player}


def summary(run, failures):
    lines = [f"# Editor checks ({host.SYSTEM}, {run.preset})", "", "| Group | Item | Result | Measured | Target |",
             "| --- | --- | --- | --- | --- |"]
    for row in run.results:
        lines.append(f"| {row['group']} | {row['item']} | {row['result']} | {row['measured'] or ''} | {row['target'] or ''} |")
    for name, error in failures:
        lines.append(f"| {name} | FAILED | {error} | | |")
    lines += ["", "Measurements 1, 2 and 6 come from the benchmarks: `Benchmark3D.py showcase <label> --edit` for 2, "
              "`Benchmark3D.py scale <label> --meshes 50000` against M8's record for 6; 1 is F4's widget-screen trace."]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--preset", default=host.RELEASE, help="the CMake preset to build and drive")
    parser.add_argument("--snapshot", type=Path, help="a snapshot this script built before, to skip the build")
    parser.add_argument("--only", action="append", choices=tuple(CHECKS), help="run only these checks")
    args = parser.parse_args()
    host.require_driver()
    report = Path(tempfile.mkdtemp(prefix="editor-check-", dir=ROOT / "out"))
    print(f"Evidence: {report}", flush=True)
    if args.snapshot:
        source = args.snapshot.resolve()
    else:
        print("Building the snapshot with the 100k scene...", flush=True)
        source = BENCHMARK["build_snapshot"](report, preset=args.preset, stress=LARGE)
    run = CheckRun(report, source, args.preset)
    # Each run starts with no keys of its own and no recovery copies.
    shutil.rmtree(run.user, ignore_errors=True)
    failures = []
    for name in args.only or CHECKS:
        try:
            run.reset()
            CHECKS[name](run)
        except Exception as error:  # noqa: BLE001 - a failed check is reported, and the others still run
            failures.append((name, str(error)))
            print(f"[{name}] FAILED: {error}", flush=True)
    (report / "results.json").write_text(json.dumps({"results": run.results, "failures": failures}, indent=2,
                                                    ensure_ascii=False), encoding="utf-8")
    (report / "summary.md").write_text(summary(run, failures), encoding="utf-8")
    print(f"Summary: {report / 'summary.md'}", flush=True)
    run.reset()
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
