# M9 — Editor foundations: design note

Status: **decided 2026-12-08** (ED-A to ED-C; T1–T14 delegated, for confirmation at the joint review). Built directly with one joint review (ED-C). The owner chose this milestone on 2026-12-08 ("Editor 1 foundations") over global illumination, skeletal animation and open loose ends. Owner decisions (2026-12-08): ED-A (a), keys and the viewport; ED-B (a), M10 the panels next; ED-C (a), built directly with one joint review.

M8 is accepted, so editor code can start. The owner's priority after M8 is the editor, then global illumination, then skeletal animation. The editor's direction was settled with the owner from 2026-12-02 to 2026-12-06: feel, main user, layout, look base, interaction rules, languages and the behaviour of every menu, tool and panel. The working records are `out/suggestions/EditorDesign-decisions.md` and `out/suggestions/EditorDesign-specification.md` (parts S1–S8 and the keys). An outside design agency finishes the visual design inside those decisions (icons, type, spacing, motion, final colours and the finished design of each panel) from the brief `out/suggestions/EditorDesign-agency-brief.md`. Each of its deliveries gets a feasibility check here before the owner accepts it.

**This milestone builds what the editor stands on and what the agency's design cannot change:** two worlds with play and stop, one recorded path for every change (undo and redo), text input with IME, the general UI widgets, the scene drawn into a rectangle with an editor camera, selection, the move/rotate/scale handles, one command list with rebindable keys, settings files, and saving with recovery copies. The panels and bars whose finished look comes from the agency (hierarchy, inspector, content, log, menus, command search, top and bottom bars) are the next milestone, built from the agency's delivery on top of these parts.

The earlier proposal (`out/suggestions/Proposal-A-Editor.md`, 2026-12-01) is the base. Where the later decisions or today's code differ from it, this note follows them and says so.

Windows is the head platform (planning decision 21). Text input, the clipboard and cursor shapes are platform interfaces; macOS and Linux follow by implementing them.

## 1. What exists (checked 2026-12-08, master `cd19e3d`)

Paths are under `RavenEngine/`.

- **One world.** `Application::Run` owns one `GameInstance` with the only `Registry`, one `RenderWorld`, `PhysicsWorld` and `PickWorld` (`Private/Core/Application.cpp:136-169`). `GameSession` owns the `SceneProject`, the `SceneSession` and the scene commands; scenes are built on that one registry (`GameSession.cpp:100`). A candidate scene can briefly share the registry during a reload; scene IDs tell them apart (`Registry::AllocateSceneId`).
- **Playing is a flag.** `GameSession::m_Playing` stops the game phases; F8 toggles it and Shift+F8 restarts the scene from its file (`GameSession.cpp:143-178`). The game runs in the loaded scene itself. There is no edit state.
- **Schemas and migration are per registry.** A game-module reload checks, migrates and registers schemas only on `Game->GetRegistry()` (`GameModule.cpp:618-625`). Registry has no global cache; render, physics and pick worlds re-bind whenever the registry or scene changes. A second registry needs the same schema replay and migration.
- **Scene files.** `CaptureScene`, `InstantiateScene`, `CaptureRecord`, `ApplyRecord`, `Encode`, `Save` (atomic) exist (`Public/Raven/Scene/SceneFile.hpp:82-122`). Sections for components that are not registered survive a decode and encode of a file, but **not** an instantiate and capture: `InstantiateScene` logs and skips them (`SceneFile.cpp:983-986`), and `CaptureScene` writes only registered schemas. A save from the live scene would lose them today.
- **Entities.** `Scene::CreateEntity(name, EntityRef)`, `DestroyEntity` (subtree), `SetParent` (keeps local transform), `GetRef`, `Resolve` (`Scene.hpp:34-63`). Children are an intrusive list, newest first; no sibling order is stored, and there is no public accessor for a node's children.
- **Reload of the open scene.** Each active scene has a settled file watch; any change to the bytes reloads it (`SceneSession.cpp:198-257`). Nothing ignores the process's own write; the nearest hook is `ReloadSubscription::SetInputs`, which takes the current contents as the new baseline (`ReloadService.hpp`). The developer quick-save (Ctrl+F5) is in memory only.
- **Picking.** `PickWorld::Pick(Scene&, Registry&, resolver, Ray, maxDistance)` hits exact triangles of static meshes only (`Private/Physics/PickWorld.hpp:63`). `ScreenPointToRay` exists (`Public/Raven/Renderer/CameraView.hpp:31`).
- **Highlight.** `OutlineComponent { Color, WidthPixels, Visibility }` outlines static meshes (M8 V8). It is a scene component, so using it for selection would write the selection into the scene.
- **Frame size.** Every render target and the camera aspect follow the swapchain (`VulkanContext.cpp:880-881`, `GameSession.cpp:944`). Graph images can already be sized apart from the output (`ImageDesc::Extent`), but each pass sets its viewport to the full extent (`VulkanRenderGraph.cpp:397-401`). One camera per frame; M8's per-view split is GPU culling (camera plus shadow cascades).
- **Debug lines** are drawn depth-tested from a span passed to `DrawFrame`; only the collider view fills it.
- **UI.** `Ui` has containers, `Text`, `Button`, `Toggle`, `Image`, `Focus`, `Localize` and `UiText` (`Public/Raven/UI/Ui.hpp:120-154`). No text field, number drag, scroll box, list, pop-up layer or slider. The overlay shader can clip (`OverlayQuad::Clip`), but `UiContext` never sets a clip and reads no scroll input. Two contexts: the game's and the developer overlay's, drawn in that order after the scene.
- **Text.** Shaping (HarfBuzz) and bidirectional order (ICU) work, and clusters exist inside `TextSystem.cpp`, but nothing maps a point to a character or gives caret positions (`Private/Text/TextSystem.hpp:47-86`).
- **Input.** Prioritized mapping contexts (FD-29) and a developer context with F3–F10 (`Private/Input/InputRouter.cpp:81-100`). **No typed text and no IME:** the Win32 window handles no `WM_CHAR` or `WM_IME_*` (`Win32Window.cpp:218-333`). No clipboard and no cursor-shape API on any platform.
- **Field tables.** `FieldInfo { Name, Offset, Size, Kind, Flags, Extent, Tag }` with 20 kinds (`Public/Raven/ECS/Component.hpp:73-100`). No display data; the header already says editor metadata belongs in a separate list outside the layout hash, and `RAVEN_COMPONENT_ALIASES` shows the pattern (an optional static member read with a `requires` check).
- **Translation.** `Ui::Localize` returned the key with its arguments filled in; there were no string tables yet (AA2-MEDIA-06). Built in F4 ([record](#string-tables-2026-12-09)).
- **User data (FD-33).** `UserDataStore` keeps typed records in files under the user-data root (development: `out/User/<game>`); key bindings already live there as a text file.
- **Jobs.** `JobSystem::Submit(..., Priority::Background)` for work off the frame; completion is the caller's to track.
- **Development define.** `RAVEN_DEVELOPMENT` is set on RavenCore for Debug and RelWithDebInfo only. No preset builds RelWithDebInfo, and every measurement so far is Release.

## 2. What the editor's settled behaviour asks of the engine

Read from the decisions record and the specification; each row is built in this milestone unless marked.

| Settled behaviour | Engine part it needs |
| --- | --- |
| Play runs on a copy; Stop returns the scene unchanged; values typed during play can be kept on Stop (decision 5b) | Edit and play worlds with the same entity IDs; the history records hand-typed play values apart from game changes |
| Every action is one named command reached by menus, search, right-click and keys (S1, S2, 7b, 7c) | One command list with names, availability and a reason when unavailable |
| Every key rebindable; a clash warns on both commands; one key map per user for every game (S8b) | Editor actions in the input mapping; a per-user key file outside any game |
| Two settings levels: the user's and the game's (S8) | A per-user settings file and a per-game text file |
| Viewport: right-drag look with WASD, Alt orbit, middle pan, wheel zoom, F frame; fly speed in m/s (7a) | Editor camera outside the scene, driven through input mapping |
| One tool at a time plus dragging along surfaces; snapping in real units; Esc cancels a drag; one drag is one undo step (S3) | Handles, snapping, the surface under the cursor, grouped history steps |
| Hide and lock, editor-only (S4) | Editor-side per-entity flags that never reach the game or the scene file |
| Inspector built from declared values plus hints; code name on hover (S5) | A display-hint table per component, outside the layout hash |
| What the user types can be in any language from the first version (decision 8) | Typed text and IME composition, caret and selection in shaped text |
| All interface text through a translation table; start and end, never left and right (decision 8) | String tables behind `UiText`; the `Edges` rename to start and end |
| Save is explicit; recovery copies every minute and before Play, five per scene, 14 days; three dialogs only (S7) | Save without self-reload, unknown sections kept, recovery store, outside-change handling |
| Hierarchy, inspector, content, log, menus, command search, bars | **Next milestone** (M10), from the agency's design on these parts |

## 3. Design

### 3.1 Edit and play worlds

FD-13 decided one registry per world, with a play session as a second world that keeps the same entity IDs.

| World | Holds | Runs |
| --- | --- | --- |
| **Edit world** | The authored scene | World transforms and the render-world sync, so it draws. No game systems, physics step or input stream |
| **Play world** | A copy made when Play is pressed | Exactly what the engine runs today |

- **A new owner, `EditorSession`** (`Private/Editor/`), holds the edit world and creates and destroys the play world. `GameSession` keeps driving whichever world is active, as it drives the one world today.
- **Play:** a recovery copy is written (S7), then `CaptureScene(edit)` and `InstantiateScene` into a new `GameInstance` registry and scene. IDs are kept, so a selection survives.
- **Stop:** the play world, its physics world and its render world are destroyed; the edit world was never touched.
- **Render, physics and pick worlds:** one set per world, so switching never re-syncs 50k objects. The edit world needs no physics world; picking in edit mode uses the edit world's pick world.
- **Game reload:** `GameModule` migrates and registers schemas on every live registry, not only the play one. This is checked first in step F1.
- **Without the editor** (players, `--no-editor` runs, tests), there is one world exactly as today.

### 3.2 One recorded path for every change

Every editor change to the edit world goes through `EditHistory`. Nothing else writes to it. This gives undo, redo, the unsaved mark and the play-time notice, and keeps a separate editor process possible later.

```cpp
// Entities are named by EntityRef, never by Entity handles, so a command still applies after
// its entity was destroyed and recreated by an undo.
enum class EditKind : std::uint8_t
{
	SetComponent,     // before and after records of one component
	AddComponent,
	RemoveComponent,
	CreateEntities,   // a captured subtree, with its IDs
	DestroyEntities,  // the same capture, applied in reverse
	SetParent,        // old and new parent
	Rename,
};

class EditHistory
{
public:
	void Begin(UiText label);              // one undo step ("Move Lantern_01"); a drag opens it on press
	void Apply(const EditCommand& command);
	void Commit();                         // and closes it on release
	void Cancel();                         // Esc during a drag: reverts the open step
	bool Undo();
	bool Redo();
	bool IsDirty() const noexcept;         // position differs from the last save
};
```

- **Values are stored as scene-file records** (`CaptureRecord`, `ApplyRecord`), matched by field name, so an undo still applies after a game reload changed a layout. A field that vanished is skipped and logged once.
- **Recreating** uses `Scene::CreateEntity(name, id)`, so references stay valid.
- **A drag is one step:** repeated `SetComponent` commands on the same component inside an open step replace each other.
- **Host-owned components** (the parent link) change only through `SetParent`.
- **Memory limit:** oldest steps dropped past 64 MB; a large capture is stored once and shared by its undo and redo.
- **During play** the inspector writes straight to the play world and records nothing in the history. Each hand-typed value is kept in a separate play-edit list (entity, component, field, typed value) for the Stop notice (5b); keeping them applies them to the edit world as one step. The notice itself is drawn in the next milestone.

### 3.3 Commands, keys and settings

- **One command list** (`Private/Editor/EditorCommands`): each command has a stable name, a `UiText` label, an availability check returning the reason when it cannot run ("only while editing"), and its default keys. Menus, right-click menus, the command search and the Keys tab (next milestone) all read this list.
- **Keys** go through the FD-29 input mapping in an editor context between the developer context and the game's. Navigation (7a) and every command are actions, so all are rebindable. A clash is two commands active in the same state with the same keys; flying and not-flying are different states (S8b).
- **The engine's developer keys** (F5–F10 and their variants) keep their actions; F8 becomes Play from editing, Ctrl+F8 Stop (S8b). F3 and F4 stay for runs without the editor; while editing they still restart and change the scene, but only with nothing unsaved.
- **Per-user settings** (keys, interface scale, density, language, viewport, recovery-copy limits, programmer options) are one text file in the user's own Raven settings folder, outside every game (S8b point 3: one key map per user for every game). On Windows this is under the user's local application data; a platform function gives the folder.
- **Per-game settings** (snapping steps, the scene opened at start) are one text file in the game's folder, under version control (S8, level two).
- Both files use the existing user-data text format with registered record types, so they get the same field migration and error handling as player data.

### 3.4 Text input and the widgets

- **Typed text joins the input snapshot** as a list kept apart from physical keys, as `InputProcessing.md` planned: committed text (UTF-8) and the current IME composition (text, caret and target range). The Win32 window handles `WM_CHAR` and the `WM_IME_*` messages, positions the candidate window at the caret, and turns IME off when no text field has focus, so game keys never open a composition.
- **Clipboard** (text) and **cursor shapes** (arrow, text beam, resize, move, hidden for fly) are new platform functions behind `Platform/`.
- **Caret and hit-testing** are added to `TextSystem`: map a point to a cluster boundary, give the caret's x for a boundary, and the rectangles of a selected range, in visual order for mixed-direction text.
- **New general widgets in the public `Raven/UI/Ui.hpp`**, because games need them too (inventories, chat, settings):

| Widget | Behaviour |
| --- | --- |
| `TextField` | One line, caret, selection, clipboard, IME composition shown in place; Enter keeps, Esc restores, Tab moves on (S5) |
| `DragNumber` | Drag sideways to change, click to type; Shift fine, Ctrl stepped; unit at the end; one drag or edit reports one change |
| `ScrollBox` | A clipped container with wheel and bar scrolling |
| `List` | Virtualized: only visible rows are declared, so 10,000 rows cost the same as a screenful |
| `Popup` | A layer above everything, closed by clicking outside or Esc; menus, dropdowns and the command search use it |
| `Dropdown` | A choice from a list, in a `Popup` |
| `Slider` | A bounded number |

- **Clipping and scrolling** use the overlay's existing clip rectangle; `UiContext` gains clip regions, scroll offsets and a layer order.
- **A third UI context, the editor's**, sits between the game's and the developer overlay's.
- **The interim look** for these widgets is a small style table (colours, sizes, spacing by role). The agency's values replace the table's values in the next milestone; no widget code changes for that.
- **One contract commit:** the widgets, the display-hint macro (3.6), the string-table `UiText` API (AA2-MEDIA-06), the `Edges` rename to start and end (CQ2-ASSET-09 step 3) and the other items of the "Next contract batch" row in `TODO.md` land together, so games rebuild for the UI once.

### 3.5 The viewport

- **A view rectangle on the frame.** The scene is rendered for the rectangle, at its pixel size or at a render scale of it (docs/VisualQualityDesign.md), and the output pass writes into that rectangle of the window; the camera aspect and picking use the same rectangle. Window-sized graph images follow the rectangle, or the scene's render size within it, and each pass's viewport follows its image. In this milestone the rectangle is the whole window; the next milestone's panels shrink it. A separate image per view, for several viewports later, stays open through M8's per-view split.
- **The editor camera is not an entity.** It builds its own `CameraView` and never enters the saved scene. Navigation follows 7a through input actions; fly speed in metres per second, changed with the wheel while flying. Perspective, top, front and side (S3), the last three orthographic.
- **Selection** (S3): click, Ctrl+click, box drag, click on empty space. A click builds a ray through the rectangle and calls `PickWorld::Pick`. Entities without a mesh (lights, cameras, empty parents) are hit-tested on screen at their position before the mesh pick; their icons come from the agency's set later, and until then a plain marker drawn with debug lines.
- **Highlight:** M8's outline, driven by an editor-side selection set in the render world, not by `OutlineComponent`, so selecting never changes the scene or the history.
- **Hide and lock** (S4) are editor-side flags in the same place: hidden entities are skipped by the render-world sync for the edit view, locked ones by picking.
- **Handles** (S3): one tool at a time (select, move, rotate, scale), world or local axes, constant size on screen, snapping on by default (0.5 m, 15°, 0.1), Ctrl inverts snapping for one drag, Esc cancels. Drawn with debug lines and overlay quads, hit-tested on screen. Every drag is one history step.
- **Dragging along surfaces** (S3, option C): dragging an object's body with any tool slides it over the surface under the cursor, using a pick that ignores the dragged objects. Each surface kind is checked (meshes, terrain later).
- **Grid:** a ground grid in edit mode, off in play mode.

### 3.6 Display hints

An optional display table per component, declared next to `RAVEN_COMPONENT` the way `RAVEN_COMPONENT_ALIASES` is, read with a `requires` check and kept **outside the layout hash**, so changing a label never migrates or restarts anything:

```cpp
RAVEN_COMPONENT_DISPLAY(
	Field("SunLux").Label("Illuminance").Unit("lx").Range(0.0, 150'000.0).Step(100.0),
	Field("Shape").Choices("Box, Sphere, Capsule"),
	Field("Yaw").Angle());
```

Items: label, unit, range and step, slider, colour, angle (degrees shown, radians stored), direction, names for enum values, hidden, read-only. Components without a table still work with member names. The engine's own components get their hints in this milestone; the inspector that shows them is the next milestone's. Hints are game data: they put no interface code into game components (S5).

### 3.7 Saving

- **Save** captures the edit world on the main thread; encoding and the atomic write run as a background job; the frame waits only for the capture.
- **No self-reload:** the save job tells the scene session the bytes before it writes them (`SceneSession::ExpectWrite`), and the session drops a change of the file to exactly those bytes, so the editor's own save never reloads the scene or clears the history. *(Changed in F8 from moving the watch's baseline after the write, which races the watch: it can see the write before the job reports back.)*
- **Unknown sections kept:** the scene keeps the sections of its file that belong to components not registered now (FD-11), and capture writes them back unchanged. This fixes the gap in section 1 for every writer, not only the editor.
- **Unsaved mark** comes from the history position (`IsDirty`).
- **Recovery copies** (S7): written about once a minute while there are unsaved changes, and before each Play, into the user's own Raven folder (`Recovery/<scene ID>/`), never into game content. At most five per scene (the oldest replaced; a copy still offered to the user stays and is not counted), removed by a successful save, older than 14 days removed at start. All three numbers are per-user settings. After a crash the next start offers the newest. A run that ends with unsaved changes writes a last copy first, so the next start offers those too (2026-12-22).
- **An outside change to the open file** (S7): with no unsaved changes the scene reloads and the history is cleared; with unsaved changes nothing reloads and the editor keeps both choices (keep mine, load the file) for the notice the next milestone draws. The play world is never reloaded under a running game.

### 3.8 Frame order in edit mode

1. Poll input; route it through the developer, editor and game contexts.
2. Declare the editor UI and handles; commands go to the history.
3. Apply the history's commands to the edit world.
4. World transforms, then the render-world sync, as today.
5. Draw the scene into the view rectangle, then debug lines and handles, then the game's UI context (empty in edit mode), the editor's and the developer overlay.

In play mode the engine's existing frame runs on the play world.

### 3.9 Where the code goes

| Part | Location |
| --- | --- |
| `EditorSession`, `EditHistory`, commands, camera, selection, handles, saving, settings | `RavenEngine/Private/Editor/`, one file per responsibility |
| Widgets, display-hint macro, string tables | `RavenEngine/Public/Raven/UI/`, `Public/Raven/ECS/Component.hpp`, `Private/UI/` |
| Typed text, IME, clipboard, cursor shapes | The input contract, `Private/Platform/` interfaces and `Platform/Windows/` |
| Caret and hit-testing | `Private/Text/TextSystem` |
| View rectangle | `Private/Renderer/Vulkan/` (frame renderer and render graph) |

## 4. Threads and processes

| Work | Cost | Where | Why |
| --- | --- | --- | --- |
| Editor UI declare and layout | Grows with visible rows, not scene size | Main thread; layout on a worker as the UI plan says | One context is single-threaded; lists are virtualized |
| Applying edits | Small per command | Main thread, before the world pass | The edit world must not change during a frame's passes |
| Capture for Play, Save and recovery | Grows with scene size | Main thread | It reads the registry |
| Encode and write of Save and recovery copies | Grows with scene size | Background job | Nothing in the frame waits for it |
| World pass and render-world sync, per world | As measured in M6B | Job system, unchanged | Only the active world runs them |
| Asset import, shader compiles, game builds | High | Separate processes, as today | Crash isolation |

The editor stays in the engine's process (section 6, T1). A separate editor process stays possible: the edit world is its own world and every change is already a command.

## 5. Owner decisions

Three decisions at the start, and two for string tables during F4 (ED-D, ED-E). They change scope or what a designer or translator sees.

### ED-A — What can be tried by hand at the end of M9

| Option | What a designer sees | Strength | Cost |
| --- | --- | --- | --- |
| **(a) Keys and the viewport** | A developer key opens edit mode: the scene in the whole window, the editor camera, selection with outlines, the handles, Play and Stop, undo and redo, Save, all by keys; state shown as text in the existing developer overlay. No editor bars or panels | Every foundation is used by hand and judged before the panels; nothing is drawn that the agency's design replaces | Values cannot be typed into components until the inspector (next milestone); the widgets are seen only in a test screen |
| (b) Also plain working panels | (a) plus a hierarchy and an inspector in the interim look | Designers can change values sooner | Panel layouts the agency's finished designs will redo; an unfinished look may set expectations for the real one |
| (c) Checks only | Nothing to use by hand | Least work | The owner cannot try the foundations before the panels |

**Recommendation: (a).** The owner chose foundations so that nothing waits for, or is replaced by, the agency's design; (a) keeps to that and still lets the whole path be tried.

**Decided 2026-12-08: (a)** (owner: "Keys and viewport").

### ED-B — Where M9 sits in the roadmap

| Option | Strength | Cost |
| --- | --- | --- |
| **(a) M9 editor foundations now; M10 the editor's panels and look when the agency delivers; then global illumination and skeletal animation** | Follows the owner's order (editor, GI, skeletal); each milestone is reviewable on its own | If the agency is late, M10 waits; the next milestone is then chosen at M9's review |
| (b) M9 foundations, then global illumination while the agency works, panels when the design arrives | No idle time | Moves GI before the editor's first usable version |
| (c) One milestone through the panels, one review at the end | One review | A long milestone whose end depends on the agency's schedule |

**Recommendation: (a),** deciding at M9's joint review whether M10 can start or GI goes first.

**Decided 2026-12-08: (a)** (owner: "Panels next (a)").

### ED-C — Build mode

| Option | Strength | Cost |
| --- | --- | --- |
| **(a) Built directly with one joint review, as M5–M8** | Fastest; the owner reviews the whole milestone once | Problems surface at the end |
| (b) A review after each step | Early course correction | Many interruptions |

**Recommendation: (a),** with pushes only on the owner's approval.

**Decided 2026-12-08: (a)** (owner: "Directly, one review").

### ED-D — The file format of string tables (F4)

One file per language, each entry a key and its translated text.

| Option | Strength | Cost |
| --- | --- | --- |
| **(a) JSON, one file per language** | The translation services studios use (Crowdin, Lokalise, Phrase) import and export it directly; no converter | No comments, so translator notes go in a separate field; quotes are escaped |
| (b) Gettext PO | The long-standing open-source standard; every tool reads it; translator notes built in | Its own plural system, which clashes with ICU's CLDR rules: two plural systems to keep |
| (c) Raven's own text format | Easiest to read and compare between versions; comments, like the scene and project text | Every translation service needs a converter Raven writes and keeps |

**Recommendation: (a).**

**Decided 2026-12-09: (a)** (owner: "Json").

### ED-E — The message syntax of string tables (F4)

How a translated text holds its arguments, plurals and numbers.

| Option | Example | Strength | Cost |
| --- | --- | --- | --- |
| **(a) ICU MessageFormat** | `{0, plural, one {# drone} other {# drones}}` | The syntax translation services check inside JSON, showing each language's plural forms to translators; ICU's stable implementation is in the vendored `i18n`; Arena's existing `Score {0}` is already valid | Translators must keep braces and apostrophes intact (the services check them); numbers in each language's style need that language's number symbols in the data, a few KB each |
| (b) MessageFormat 2 | `.input {$n :number} .match $n one {{{$n} drone}} * {{{$n} drones}}` | Unicode's successor, cleaner and more expressive | ICU 79's C++ version is still a technology preview (its header says so); few translation services support it yet |
| (c) Plural keys | `"drones_one": "{0} drone"`, `"drones_other": "{0} drones"` | Simplest for translators; some services read it | Raven's own picking rules; no gender or other choices; numbers not in each language's style unless added |

**Recommendation: (a).** Either way `UiText` arguments gain numbers beside text, so plurals and number styles are chosen per language (delegated, follows from the choice).

**Decided 2026-12-09: (a)** (owner: "Approve a"). The owner added at the same time: since string tables are JSON, the engine provides JSON reading and writing wrapped in a proper class, and readers for other data formats too (JSON and CSV first), chosen from research on the formats others use ([DataFormats.md](DataFormats.md)).

## 6. Delegated technical choices (recorded for confirmation at the joint review)

Made by business alignment and expandability (owner, 2026-11-25).

| # | Choice | Reason |
| --- | --- | --- |
| T1 | The editor is a mode of the engine program, not a separate program | Reuses the renderer, hot reload, UI and picking; Play starts at once. Game exceptions are already contained per system, and recovery copies cover a hard crash. A separate process stays possible (section 4) |
| T2 | Editor code is compiled into every configuration and opens only in development runs, never in a player build (the same gate as `ApplicationConfig::DeveloperInput`) | Release is the configuration every measurement and the development launch use; no preset builds RelWithDebInfo, and a second optimized build would double build time. A player build cannot open it. The size it adds to RavenCore is measured at the exit |
| T3 | One render, physics and pick world per game world | Switching between edit and play never re-syncs the scene |
| T4 | History values as scene-file records matched by field name; 64 MB limit | Undo survives a game reload that changed a layout |
| T5 | Selection, hide and lock are editor-side sets in the render world, not components | They never reach the scene file, the history or the game (S4) |
| T6 | Save writes on a background job, and the scene session ignores the change to the bytes it is told the job writes | The frame holds only for the capture; the editor's own save never reloads |
| T7 | Unknown sections are kept by the scene and written back by every capture | FD-11 promised it; today only a decode and encode keeps them |
| T8 | Per-user settings and the key map in one per-user folder outside every game; per-game settings in a text file in the game folder | S8 and S8b as settled; the existing user-data format gives migration and error handling |
| T9 | Typed text and IME composition as a separate per-snapshot list; IME off unless a text field has focus | `InputProcessing.md`'s plan; game keys never open a composition |
| T10 | Widgets public in `Ui.hpp`, landed with the pending UI contract items in one commit | Games need the same widgets; games rebuild for the UI once |
| T11 | An interim style table for widget looks, filled with the agency's values later | No widget code changes when the design arrives |
| T12 | The view rectangle renders the scene at the rectangle's size, not at window size then cropped | Fewer pixels shaded when panels take room; one path for every panel size |
| T13 | Display hints in an optional per-component table outside the layout hash | Labels never trigger migration; components without hints still work |
| T14 | One tracked CPU test, `EditHistoryTests` (F2) | The minimal-tests rule: M10's panels and later editing build on this path |

## 7. Step order

Each step leaves nothing to replace and ends with its own check.

| Step | Content | Check |
| --- | --- | --- |
| **F0** | This note; `UIDesign.md` sections 3, 5, 6 and 7; owner review. The "Before the next milestone" code-quality row (CQ2-X-06 step 1, then CQ2-CORE-06) | Approved; the row's checks |
| **F1** | `EditorSession`: edit and play worlds, Play and Stop, one render/physics/pick world each, migration on every live registry, unknown sections kept | Play, let the game change values, Stop: the edit world's capture is byte-identical to before Play. A game reload in edit mode migrates both worlds. A scene with a section from an unloaded component keeps it through instantiate and capture. Play time measured on the 100k scene |
| **F2** | `EditHistory` with every command kind, grouped steps, cancel, the memory limit, the unsaved mark, the play-edit list | `EditHistoryTests`: for each kind, do, undo and redo give byte-identical captures; undo after a destroy restores the same IDs and references |
| **F3** | Typed text and IME (Windows), clipboard, cursor shapes, caret and hit-testing in `TextSystem` | Korean (IME), Arabic and Latin typed into a probe field with the composition shown; caret and selection correct in mixed-direction text |
| **F4** | The UI contract commit: widgets, clipping, scrolling, layers, the editor's UI context, the interim style table, display hints with the engine components' hints, string tables, the `Edges` rename, the "Next contract batch" items | A widget test screen with every widget; a 10,000-row list scrolls inside budget 1; Samples and Arena rebuild and run |
| **F5** | Commands and keys: the command list, the editor input context, per-user and per-game settings files, the developer key that opens edit mode | Every command in S1–S3 that F1–F6 make possible is in the list with its availability; a rebound key works after restart in two games |
| **F6** | The viewport: view rectangle, editor camera and navigation, selection, outline highlight, hide and lock, grid | The scene fills a probe rectangle; clicks select the object under the cursor at several rectangle sizes and DPI scales; nothing in the scene file changes when selecting, hiding or locking |
| **F7** | Handles with snapping, Esc cancel and dragging along surfaces, through the history | Move, rotate and scale a parented, scaled object; one undo restores it exactly; a dragged object lands on the surface under the cursor |
| **F8** | Saving: background write, no self-reload, recovery copies and their limits, outside changes | Save, close, reopen: identical capture. A killed process offers its recovery copy. An outside change reloads when nothing is unsaved and is held when something is |
| **F9** | Exit check and measurements | Section 8 |

## 8. Budgets and exit checklist (Windows, minimum-spec laptop, 2560 × 1440, Release)

"Typical" is the middle frame (p50); "slow" is the 95th of 100 frames (p95). The UI numbers are first targets from M6C's measurement (0.29 ms for 196 quads) and are confirmed by F4's first measurement.

| # | Measurement | Target |
| --- | --- | --- |
| 1 | Editor UI CPU time, the widget test screen with a 10,000-row list | Typical ≤ 1.0 ms, slow ≤ 1.5 ms |
| 2 | Frame rate in edit mode on both showcase scenes at high quality | 60 FPS or more, the same floor as play |
| 3 | Play pressed to first played frame, 100k-entity scene | ≤ 1.0 s |
| 4 | Undo or redo of a single-entity step | Within one frame |
| 5 | Save of the 100k-entity scene: time the frame is held | ≤ the capture time alone |
| 6 | 50k steady state with the editor closed | No regression against M8 |

**Exit checklist:**

1. Play and Stop leave the edit world byte-identical; a selection survives both.
2. One hundred mixed steps undo and redo to byte-identical captures.
3. A throwing game system, a failed game reload and a failed asset reload lose no unsaved work.
4. A killed process offers its recovery copy on the next start, within the copy limits.
5. A probe text field accepts Korean through the IME, and Arabic and Latin text.
6. A player build cannot open the editor: no key or launch option responds.
7. Every measurement above is recorded and inside its target.
8. Every tracked test passes, including `DeterminismCheck` and `EditHistoryTests`; CI passes with warnings as errors on Windows, macOS and Linux.

## 9. Risks

| Risk | Effect | Handling |
| --- | --- | --- |
| Migration assumes one registry | Editing breaks after a game reload | Checked first in F1 |
| The view rectangle touches every window-sized pass | F6 grows | The graph already sizes images apart from the output; each pass's viewport follows its image |
| IME work is larger than expected | F3 slips | Isolated in the Windows platform area behind the input contract |
| The UI cost grows with visible rows | Edit mode misses 60 FPS | Virtualized lists from the first version; budget 1 measured in F4 |
| A game component changes layout between a step and its undo | Stale data applied | Records matched by field name; a vanished field is skipped and logged once |
| The agency's design needs something the widgets cannot draw | Rework in M10 | Each delivery's feasibility check; the style table carries values, not code |

## 10. Next: M10, the editor's panels

Built from the agency's delivery on these parts: the top bar with the six menus (S1), right-click menus (S2), the command search (7c), the hierarchy (S4), the inspector with display hints (S5), content and log (S6), the dialogs and notices of S7 and 5b, the settings page and Keys tab (S8), saved arrangements (decision 4), and the panels' finished look. Its exit includes rebuilding the Overlook showcase scene from an empty scene using only the editor.

## 11. Implementation record

### F0 — code-quality row (2026-12-08)

The "Before the next milestone" row of `TODO.md`, built before any editor code.

- **CQ2-X-06 step 1 (DLL stamps).** A prepared module now trusts the digest the build worker took when it offered the DLL: `Prepare` compares only time and size against that stamp and hashes the copy once to prove its bytes. An automatic reload reads the DLL twice instead of four times; all of it runs on the build worker, so activation costs 0 ms on the frame. The digest is the new private `Core/ContentDigest.hpp`, a four-lane, word-at-a-time 64-bit digest for in-memory comparisons only; it is never written to a file (rule 4). `SourceSignature` uses it too. Step 2 (`StableHash` and the persisted uses) stays with the next contract batch, which F4's UI contract commit carries.
- **CQ2-CORE-06 steps 1 and 4 (reload service).** Each subscription keeps one digest per input instead of a resident copy of the bytes, and the per-pass read cache holds digests too, so the 2 s full audit (owner decision D3 A) stays but nothing is kept or copied. Settled states are read and compared after the scan, outside the lock. The watcher is woken when an import ends instead of polling every 40 ms while one runs; the short poll remains only while files are still settling. Step 2 is not adopted (it would reverse D3); step 3 rides with the asset-system row (CQ2-ASSET-01 step 5).
- **Measured on the laptop (Debug, Sponza, 20 s calm runs).** Private memory 1,507 MB before, 1,404–1,409 MB after (about 100 MB less, matching the derived 60 MB of copies plus the per-state snapshots). Process CPU 1.6–2.0 s per 20 s before and after; the watcher's share was not isolated, because it is too small against the frame threads.
- **Checks.** Debug and Release build with no warnings; CPU tests 8/8 in both. The Debug live check passes in full (every reload, rejection and recovery; game modules generation 2 and 3 loaded on the build thread in 35 and 36 ms, activation 0 ms) and the 3D smoke check passes.
- **Seen while measuring.** About one Sponza run in four showed one non-main thread using a full core. A code review of every engine thread loop (reload watcher and workers, game build worker, job system, logger, crash writer, audio) found no path that spins, before or after this change; the thread is most likely a driver or system thread. Not confirmed, because no debugger was attached; to be looked at again if it shows in an editor measurement.

### F1 — edit and play worlds (2026-12-08)

- **`EditorSession`** (`Private/Editor/EditorSession`) owns the editor's mode and the play world (`Private/Core/PlayWorld.hpp`: its own registry, scene, render world and pick world). The edited world is the scene session's, on the host's registry. Play captures it and builds the copy through `GameSession::BuildScene`, the same path every scene load takes (assets leased first, broken ones skipped as at the start); Stop clears the physics world and destroys the play world. `GameSession::SetPlayWorld` switches the world that systems, picking, quick-save and drawing use, and starts it like a scene replacement. The edited world's render and pick worlds stay untouched while playing, so neither re-syncs on Stop; the GPU scene uploads its object array once when the drawn world changes.
- **Keys and launch.** `--edit` opens the start scene for editing: game phases stop, F8 plays, Shift+F8 plays a fresh copy, Ctrl+F8 (new developer action `StopPlay`) stops; while playing, F8 pauses and resumes as before. While editing, F9 (one fixed step) and Ctrl+F9 (quick-load) do nothing, so the game never runs on or replaces the edited world. A key to open edit mode from a running game is F5's. In a player build `--edit` is an ordinary game option, so nothing opens the editor (T2, exit item 6).
- **While playing**, the edited world still follows its scene and project files; the play world is never reloaded under the game. A game restart plays a fresh copy of the edited world; the game's next-scene and scene requests load that scene into the play registry, and the edited world stays.
- **Migration on every live registry.** After each module activation the host gives the play registry the edit registry's schemas with the same field migration (`EditorSession::OnModuleActivated`), checked first; if it cannot migrate, play stops. This replaces the note's plan of a list of registries inside `GameModule`: the result is the same, and the module's public interface is unchanged.
- **Unknown sections kept (T7).** `InstantiateScene` keeps the file's asset ID, its unknown section kinds and the sections of component types that are not registered; `CaptureScene` writes them back, without rows of entities destroyed since. A type registered after the load keeps its stored section only while the scene has no live values of that type. Guarded by two assertions in `SceneFileTests`.
- **The Play and Stop check** (`--edit-check [frames]`): plays after 30 frames, lets the game run, stops, and compares the edited world's capture with the one taken at Play; it also counts the sections the game changed in its copy. It is the harness for exit item 1 and budget 3.

**Results (laptop, Release unless marked):**

| Check | Result |
| --- | --- |
| Play and Stop, edited world unchanged | Byte-identical in Samples' Perspective (game changed 3 sections of its copy), Physics (5) and Arena (12) after 300 played frames, and in the 100k scene after 120 |
| Budget 3: Play to first played frame, 100k-mesh scene (200,257 entities) | Copy 536 ms; first played frame 581 ms after Play (target ≤ 1.0 s). Stop 308 ms, which includes the check's two captures |
| Capture of an unchanged scene | Equal to its file: the 100k scene's capture is its 27,697,507-byte file |
| Game reload during play (Debug) | Adding a field to `Samples::DemoComponent` migrated the edited world ("added ProbeExtra") and the play world; removing it migrated both again; the check then reports "not compared", as intended |
| Builds and tests | Debug and Release with no warnings; CPU tests 8/8 in both; the Debug live check (every reload, rejection and recovery, without the editor) and the 3D smoke check pass |

### F2 — one recorded path for every change (2026-12-08)

- **`EditHistory`** (`Private/Editor/EditHistory`) applies every command to the edited world and records it: `Begin`, `Apply`, `Commit`, `Cancel`, `Undo`, `Redo`, `IsDirty` and `MarkSaved`. Commands are built with `EditCommand::Set<T>`, `Add<T>`, `Remove<T>`, `Create`, `CreateEntity`, `Destroy`, `Reparent` and `Rename`, and name entities by `EntityRef`. `Apply` outside an open step makes a step of its own. Step names are a string-table key with arguments (`EditLabel`), since `UiText` only borrows its text.
- **Values as scene-file records.** Component values before and after a change are single-row records (`CaptureRecord`). Undo and redo copy each stored field that matches a registered one by name, old name and type over the live value, and leave every other field as it is. So a field a game reload added keeps its value, a field that vanished is skipped and logged once, and entity handles are never overwritten.
- **Create and destroy.** A destroyed subtree is captured once with the new `CaptureEntities` (`Private/Scene/SceneCapture.hpp`), which copies the given entities and their descendants and costs the subtree, not the scene. The same capture serves undo and redo, and recreating it through `InstantiateScene` keeps the IDs, so every reference to them resolves again. Rows the scene kept from its file for those entities (T7) stay with the scene and return with the IDs. `InstantiateScene` into a scene that already keeps data now adds to it instead of replacing it.
- **Parents and labels.** The parent link changes only through `SetParent`. Set, Add and Remove refuse host-owned and computed components. `Rename` uses the new `Scene::SetLabel`, which is the one public-header change of this step.
- **Steps.** Repeated `SetComponent` commands on the same component inside an open step replace each other: a drag of several selected entities is one step that keeps each first value and each newest value. The search for the earlier command stops at any other change of the same entity and at any create or destroy, so changes never reorder. `Cancel`, or `Undo` while a step is open, reverts only the open step. A command that cannot apply throws `std::invalid_argument` and changes nothing.
- **Unsaved mark and memory.** Each step has a serial; the mark compares the serial of the newest done step with the one at the last save, so a dropped redo branch or a dropped oldest step leaves the scene marked unsaved. Steps are measured when committed; past 64 MB the oldest are dropped, and the newest is always kept.
- **Play edits (5b).** `RecordPlayEdit` lists a field typed during play as a one-field record; a later value for the same field replaces it. `KeepPlayEdits` applies the list to the edited world as one step. The inspector that types the values and the Stop notice are M10's.
- **In the editor.** `EditorSession` owns the history and follows the scene session's scene. When the scene is replaced because its file changed, the history starts again on the new scene, with a warning if there were unsaved edits; holding such a reload is F8's. Play commits a step left open and drops the previous play's typed values. The undo and redo keys come with the command list in F5.

**Results:**

| Check | Result |
| --- | --- |
| `EditHistoryTests` (new, cpu) | For each of the seven kinds, do, undo and redo give byte-identical captures. Undo after destroying a parent and child restores both IDs, the parent link, the label, and another entity's reference to the child. Also covered: grouped steps, a two-entity drag of 20 frames as one step, cancel, undo while open, refused commands changing nothing, the unsaved mark through undo, redo, save and a dropped branch, the memory limit, and play edits |
| Builds and tests | Debug and Release with no warnings; CPU tests 9/9 in both |
| Play and Stop check (Release) | Still byte-identical in Samples' Perspective (the game changed 3 sections of its copy) and Arena (11) with the history attached |
| Budget 4 (undo or redo of a single-entity step within one frame) | Nothing on the path grows with the scene; measured on the 100k scene at the exit check (F9) |

### F3 — typed text, IME, clipboard, cursor shapes and the caret (2026-12-08)

- **Typed text in the input snapshot.** `InputState::Typed` lists committed UTF-8 text, each entry with `Before`, the number of the snapshot's events that came before it, so a field applies keys and text in the order they were typed. `InputState::Composition` is the IME's composition (text, caret, target range as UTF-8 offsets); it persists across snapshots until the IME ends it, and focus loss clears it. Removing events from a snapshot (`UiContext::FilterInput`) keeps each text's place among the events that remain.
- **Windows.** `WM_CHAR` joins surrogate pairs and drops control characters. `WM_IME_COMPOSITION` reads the result, the composition, its caret and the target range (`GCS_COMPATTR`) and is not passed on, so no `WM_IME_CHAR` arrives twice; `WM_IME_SETCONTEXT` hides the IME's own composition window, since the field draws it. The IME is off unless a text field has focus (`Window::SetTextInput`, which also places the candidate window below the caret with `CFS_EXCLUDE`); turning it off cancels any composition. `WM_SETCURSOR` applies the shape from `Window::SetCursorShape`. Both are virtual with empty defaults, so macOS and Linux still build.
- **Clipboard** is a new platform area (`PlatformClipboard.hpp`): `GetClipboardText` and `SetClipboardText` in UTF-8. Windows uses a message-only owner window per thread; `Fallback/FallbackClipboard.cpp` keeps the text inside the process for macOS and Linux until they connect theirs. Capabilities `SystemClipboard` and `ImeInput` say which a platform has.
- **Caret and hit-testing in `TextSystem`.** A laid-out block now carries its caret clusters in visual order (one per grapheme, a ligature's width shared equally), the grapheme stops (ICU), the line starts and the paragraph direction. `CaretAt` draws an offset where runs of opposite direction meet with the run that follows the paragraph's direction, and at the line's edge when only an opposite run touches it (the line's first or last offset); `OffsetAt` returns the stop drawn nearest a point, so a click and its caret agree; `SelectionRects` gives the selected range's rectangles in visual order; `MoveVisually` moves to the next stop drawn elsewhere, so every arrow press moves the caret. `WordStop` uses ICU's word boundaries. `TextStyle::KeepTrailingSpaces` keeps a field's trailing spaces.
- **The editing model** is `UI::TextEditor` (private): focus selects the value; arrows move visually, Ctrl by words, Shift extends; Home and End; Backspace and Delete by grapheme or word; Ctrl+A, C, X, V and Shift+Insert, Ctrl+Insert (Ctrl without Alt, since AltGr arrives as Ctrl+Alt); Enter keeps, Esc restores the value it had on focus. A composition replaces the selection and is drawn in place, underlined, with the target range thicker.
- **`UiContext::TextField`** focuses on a click or Tab and leaves on a click elsewhere, keeping the value; the caret blinks and the text scrolls to keep it in view. While a field has focus the keyboard reaches nothing else except the developer keys F1–F24. When focus moves within one snapshot, the keys and text before the move belong to the field that had it. A composition open at that moment is kept by that field as typed, and the window drops the IME's copy (`Window::CancelComposition`) so the next field never receives it. The field becomes public with the other widgets in F4.
- **The probe** is `--ui-probe` (development builds only): four fields (Latin, Korean, Arabic mixed with Latin, empty) and a right-to-left screen switch, drawn above any game. F4 grows it into the widget test screen.

**Results (laptop, Windows 11, Microsoft Korean IME):**

| Check | Result |
| --- | --- |
| Latin | Typed at the end of a value; Shift+Ctrl+Left selected the last word; Ctrl+C put it on the system clipboard |
| Korean through the IME | ㅎ, 해, 한, 한ㄱ, 한그 shown in place with only the open syllable underlined, at normal and fast typing; Backspace inside a composition removes a jamo |
| Leaving a field mid-composition | Before the fix, an open syllable showed up in the next field clicked; after it, a click into another field or Tab keeps 한그 in the field left and the next field starts clean |
| Arabic mixed with Latin | محرك Raven 2026 رافن drawn in order; Home goes to the line's left edge, every Right and Left press moves one letter through both directions, End and a click past the text go to the right edge, and text typed there follows the last word |
| Paste | Korean and Arabic text pasted from the system clipboard |
| Right-to-left screen | The panel and the fields mirror |
| Cursor | I-beam over a field, arrow over the scene |
| Builds and tests | Debug and Release with no warnings; CPU tests 9/9 in both; `DeterminismCheck` passes |

**Not checked:** Arabic typed from an Arabic keyboard layout (none installed; it arrives through `WM_CHAR` like Latin, which was checked); the target range and candidate window of a Japanese or Chinese IME (none installed; the Korean IME uses neither for Hangul). Once, in the first run before these fixes, the underline also covered a syllable already committed; eight later runs at two typing speeds never showed it again.

### F4 — the UI contract commit (2026-12-08)

- **Widgets in `Raven/UI/Ui.hpp`:** `TextField`, `DragNumber`, `Slider`, `Dropdown`, `BeginScroll`, `BeginList`/`BeginRow` (virtualized), `OpenPopup`/`BeginPopup`/`ClosePopup`, with `NumberFormat` and `ListRange`. `Interaction` gains `Changed` (every step of an edit) and `Committed` (once per drag, typed edit, key step or pick), so the history records one step per edit. The widgets live in `Private/UI/UiWidgets.cpp`; layout, clipping, layers and input stay in `UiContext`.
- **Clipping and scrolling.** A scroll box is an outer element (size, look, margin) around an implicit content node (flow, gap, padding) moved by the scroll offset; children are clipped to the box's inside. The wheel moves 48 px per notch and goes to the innermost scrollable box under the pointer; the bar sits at the end edge, and pressing its track jumps the thumb. A list declares only the rows in view, placed at `index × row height`, so 10,000 rows cost what a screenful does.
- **Layers.** A pop-up is a layer above everything, laid out against the window. A press outside the top pop-up closes it (and every pop-up above it) and is consumed, Esc closes the top one, and while one is open the keyboard reaches only its own elements. A pop-up not declared in a frame closes.
- **The editor's UI context** sits between the game's and the developer overlay's; its time is the frame trace's `editor_ui_ns` column. The `--ui-probe` screen moved into it and became the widget test screen: four text fields, two dragged numbers, a slider, a dropdown, two toggles, a pop-up menu, a 40-line scroll box and a 10,000-row list.
- **The interim style table** is `Private/Editor/EditorStyle`: one look (colours, sizes, spacing) and a style per role (panel, title, label, note, button, toggle, field, number, slider, dropdown, list, row, pop-up). The agency's values replace the table's.
- **Display hints** (3.6): `RAVEN_COMPONENT_DISPLAY` with `Label`, `Unit`, `Range`, `Step`, `Slider`, `Color`, `Angle`, `Direction`, `Choices`, `Hidden` and `ReadOnly`; a misspelled field, a slider without a finite range, a colour on an integer, an angle on a non-float and the like are compile errors. The registry copies them into `FieldSchema::Display` outside the layout hash, and a registration with the same layout replaces them, together with the defaults, old names and flags. Every engine component has its hints, in real-world units.
- **The `Edges` rename** (CQ2-ASSET-09 step 3): `Start`, `Top`, `End`, `Bottom`, so a mirrored screen needs no second layout. `UiText` (AA2-MEDIA-06) already existed; Arena's HUD, pause menu and key-binding screen now use it (step 3), keyed by their English text with numbers as arguments. Arena's script-sample preview keeps literal text, since it shows each script on purpose.
- **The "Next contract batch" items:**
  - CQ2-DATA-07: the impossible `!m_Store` check, `Scene::GetAsset`, `OwnsLiveEntity`, `ComponentSchema::FindField` (the test uses `MatchSources`) and the exported `IsSameFieldType` are gone; `GetParent` and the transform walk use `RequireOwned`; typed `Add` looks the schema up once when the type is registered. CQ-API-07's leftovers: `~Scene` is not virtual, `m_Registry` is private, the value-deduced `Has` and `Remove` are gone (tests use `Has<T>`), and `<limits>` left `Scene.hpp`.
  - CQ2-DATA-02 (steps 1–3): `Private/Scene/ProjectText.hpp` holds the header, the named limits with their reasons and `FormatSettings` (shortest exact numbers); the upgrade and the player-content stage both use it and both check that decoding their output gives the same settings. `ProjectSettings` is one struct, compared and committed whole; `SceneProject::GetSettings` replaces three getters.
  - CQ2-X-06 step 2: `HashText` is `StableHash`, marked "file format; never change". Sound groups and input actions keep it, since games compile those IDs in and the host hashes the same names.
  - CQ2-ASSET-11 (steps 1–3): `PngFileWatch` is gone (its stream check is `Images::DecodeTextureImage` in `Image.cpp`), as are `ReadEncoded`, the exported `Images::Load` overloads, `TextSystem::Prepare` and `TextSystem::Stats`.
  - CQ-GP-11: an input record with an `Entity` field is a compile error, and the stream keeps one byte arena per queue with headers grouped by type, so each `ForEach` reads only its own records.
  - CQ-API-02 and -06: `Detail::RequireDefaults<T>()` is the one defaults check for `Registry::Register` and `SystemTable::Component`; it names the first misplaced field, and the `static_assert` text no longer claims to check the order.
  - CQ-API-04: `GetAuthoredId`/`SetAuthoredId` are `GetLabel`/`SetLabel`, `SceneAccess::IsAlive` is `Owns` (one Samples line), `SceneCommands::ComponentType` is `RecordedType`, and `Scene.hpp` says what an ID and a label are.
  - CQ-API-08: `Entity.hpp`, `Registry.hpp`, `Registry.cpp` and `SceneAccess.hpp` are indented with tabs.
  - CQ-API-11: labels are found through a transparent hash, so `SceneAccess::Find` no longer builds a string.
- **Delegated choices:** choices as one comma-separated string (`"Box, Sphere, Capsule"`, values with `=4`), so a table stays a constant expression; ranges in the unit shown (degrees for angles); the focus ring in the accent colour on bordered elements; numbers always laid out left to right, also on a mirrored screen; a growing scroll box with automatic height starts from zero height, so it takes only the room left.

**Results (laptop, Windows 11):**

| Check | Result |
| --- | --- |
| Budget 1, widget test screen with the 10,000-row list, scrolling, Release, 2560 × 1440 | Editor UI typical frame 0.59 ms, slow frames 0.73 ms (targets 1.0 / 1.5 ms); 2,989 quads |
| Every widget by hand (Debug) | Wheel and bar; slider drag and keys; number drag, Shift and Ctrl, click to type with a unit; dropdown by mouse and by keyboard (Enter opens on the selected choice, arrows and Enter pick, one commit, focus returns); pop-up closed by a click outside and by Esc; Tab order; right-to-left screen |
| Korean through the IME, after the probe moved to the editor context | 한그 composing in place, 한글 kept |
| Display-hint checks | A correct table compiles; a misspelled field, a slider without a range and a colour on an integer are each rejected |
| Samples and Arena | Rebuilt and run; Arena's HUD and pause menu draw through `UiText` |
| Builds and tests | Debug and Release with no warnings; CPU tests 9/9 in both; `DeterminismCheck` passes |

**ICU `i18n` (2026-12-09, the owner's yes to the download):** `icu4c-79.1-sources.tgz` was fetched again (28,162,455 bytes; SHA-256 equal to the 2026-11-25 record; its `common` byte-identical to the vendored copy). `scripts/UpdateIcu.cmake` now also copies `source/i18n`, unmodified, and the data list adds `plurals.res` and `pluralRanges.res` (40 items, 3,493,072 bytes, 40 KB more). `cmake/RavenIcu.cmake` builds `RavenIcuI18n` beside `RavenIcu`, with formatting no longer compiled out (plural rules are part of it) and `advapi32` linked on Windows as ICU's own build does; the text stack links it. A temporary probe against the filtered data gave CLDR's forms for English, Korean, Russian, Arabic, French, Polish and Japanese (Russian 21 "one", Arabic 0 "zero" and 11 "many", French 0 and 1.5 "one"). Debug and Release build with no warnings, CPU tests 9/9 in both, `DeterminismCheck` passes, the vendored check matches all 16 folders, and the widget test screen still shapes Korean and mixed Arabic and Latin.

#### String tables (2026-12-09)

Built on the data-format classes ([DataFormats.md](DataFormats.md)) after ED-D (JSON per language) and ED-E (ICU MessageFormat). How games use them: [UIDesign.md](UIDesign.md#string-tables-m9-f4-2026-12-09).

- **ICU number data (owner decision A, 2026-12-09: every language and region).** With only the plural rules, ICU's `MessageFormat` could not be built: it needs each language's locale file, which holds the number symbols and cannot be split. Probes against ICU's full package found the smallest working set: the locale files with `root`, `pool` and `numberingSystems`, plus the currency tree's `root` and `pool` (the number formatter opens it; per-language currency names are not needed). The owner chose every language and region (+3.1 MB, the data file now 6,647,520 bytes, 1,006 items) over base languages only (+2.8 MB) or a starter list (+0.7 MB). `cmake/RavenIcuData.txt` gained `!` exclusions for ICU's other top-level items, which `scripts/UpdateIcu.cmake` now applies; ICU's files are unchanged and the vendored check matches all 17 folders. Probe results: German "1.234.567,5", French and Portuguese "1 234 567,5", Swiss German "1'234'567.5", Hindi and Indian English "12,34,567.5", Russian 21 "drone" (the "one" form).
- **Contract (one batch, rule 10).** `UiArg` (text, integer or floating-point number) and `UiText{ key, args }` with explicit constructors, so a plain string passed to `Text` stays shown text; `GameServices::GetLanguage`, `GetLanguages` and `SetLanguage`; `ProjectSettings::SourceLanguage` (`source-language <tag>`); `ApplicationConfig::Language` (`--language <tag>`). Games rebuild once.
- **Code.** `Private/Text/StringTables` (the only ICU caller, as U5 requires): table loading through `Json::Parse`, the lookup chain, compiled messages cached per key, one log line per bad entry, reload through `SettledFileWatch` (importer `StringTable` 1). `GameSession` makes the game's tables with the text stack and takes reloads in `Prepare`; `UiContext::Localize` formats through them. The editor and developer contexts get an engine table set with no files. `Platform::GetPreferredLanguages` reads the user's display languages (`GetUserPreferredUILanguages` on Windows; the POSIX locale variables elsewhere, with macOS's own list to follow when macOS work resumes).
- **Arena.** Its HUD passes numbers instead of preformatted strings; the time's seconds use the skeleton `::integer-width/*00`. It ships no tables; its English keys are their own messages.

**Delegated choices** (business alignment and expandability):

| # | Choice | Reason |
| --- | --- | --- |
| ST1 | Flat key-value JSON per language; any other value is an error | The plain form every translation service imports and exports; nesting can be added later without breaking files |
| ST2 | Lookup: language, its parents, the project's source language, the key as a message | A missing translation shows the source text, never an ID or a blank; English keys need no table |
| ST3 | A message is formatted in its own table's language | A fallback English message keeps English plural rules |
| ST4 | First language: `--language`, else the player's system languages matched against the tables, else the source language | What players expect from games and stores; a tester can force any language |
| ST5 | The game, not the engine, keeps the player's language choice | Games own their settings screens and saves; the engine gives the calls |
| ST6 | Numbered arguments only (`{0}`), not named ones | `UiText` passes arguments by position; named arguments can be added beside them later |
| ST7 | No tracked test | The minimal-tests rule: nothing an upcoming milestone rewrites depends on it yet; checked by probes and on screen |

**Checks.** Debug and Release build with no warnings; CPU tests 10/10 in both; the GPU test passes; GCC 13 syntax checks of the shared files are clean; the platform-code and vendored checks pass. On screen (Arena, Debug, temporary tables removed afterwards): with `--language de`, "Punkte 0", "3 Drohnen", "Zeit 0:00", and a deliberately broken "Best" message reported once with "Best 9" shown in its place; fixing the file while running reloaded it ("Bestwert 9"), and a HUD code edit rebuilt and reloaded the game module in 1.46 s. Without `--language`, the system's ko-KR picked the Korean table. The widget test screen draws through the engine table unchanged. Message cost: 0.01–0.15 ms to compile on first use, 0.15–0.65 µs per format (Release probe).

**Open:** the widgets have no image yet (it needs a texture asset; the next milestone's panels bring one).

### F5 — commands, keys and settings (2026-12-10, built on macOS)

The first step built on the Mac first (planning decision 21 as amended 2026-12-10); Windows builds it through the pull request's CI and checks it by hand at its next run.

- **Command list** (`Private/Editor/EditorCommands`): each command has a stable name (`Play.Play`, `Edit.Undo`), a label shown through the string tables, the input action whose keys run it, and the states it runs in (editing, playing). `GetUnavailableReason` returns a string-table key ("Only while editing", "Nothing to undo"), and `Run` takes a command by name, as M10's menus and search will. The list holds what F1 and F2 made possible: Play, Play a fresh copy, Pause or resume, Advance one fixed step, Stop, Undo and Redo. F6 and F7 add theirs (frame, select, hide, lock, the tools) with their features. *The specification's S1–S3 lists stay on the Windows machine (`out/suggestions/`); the names follow this note, and the list is checked against S1–S3 at the joint review.*
- **The editor input context** (`Engine.Editor`) is a second engine context, after the developer context and before the game's, active only while editing, so a game's own Ctrl+Z reaches it while playing. Undo and Redo are its actions; the play commands keep the developer keys (F8 plays while editing and pauses while playing, so its two commands never share a state). A key that two commands share in one state, or that a developer key takes from an editor command, is logged whenever the keys load or change.
- **Keys per user, for every game.** The engine's contexts (developer and editor) are saved in the user's own Raven folder (`<user data>/RavenEngine/Settings.ravendata.txt`: `%LOCALAPPDATA%` on Windows, `~/Library/Application Support` on macOS); the game's contexts stay in the game's user data. A game's `Bindings` file that still holds engine keys from before F5 applies them once and hands them over at the first save.
- **The game's editor settings** (`Games/<game>/EditorSettings.ravendata.txt`, read when the editor opens): the handles' snapping steps (0.5 m, 15°, 0.1), which F7 uses. The file exists only once a value differs from its default. *The scene opened at start comes with F8's saving, where the last opened scene is known; an unknown scene in this file would otherwise stop the editor from starting.*
- **Opening the editor from a running game:** Ctrl+F8 (the developer Stop key) in a development run without the editor opens it on the scene as its file holds it, so the game's changes to the running scene are never edited or saved. Player builds have no developer context, so nothing opens it (exit item 6).
- **Command and Option on macOS** (`PlatformCapabilities::CommandKeyShortcuts`, `Input/Shortcuts.hpp`): Undo and Redo default to Command+Z and Command+Shift+Z there, and text fields use Command for select all, copy, cut and paste and Option for word moves, as macOS programs do; Windows keeps Control. Key names read "Cmd+" and "Option+" on a Mac. The developer keys keep Control everywhere.

**Delegated choices** (business alignment and expandability):

| # | Choice | Reason |
| --- | --- | --- |
| K1 | The play commands keep the developer keys; only editing commands get editor keys | Section 3.3: the developer keys keep their actions, and F8 is Play from editing |
| K2 | Engine keys in one per-user file; game keys stay per game | S8b point 3 (one key map per user for every game); a game's player bindings remain the player's data |
| K3 | Ctrl+F8 opens the editor rather than a new key | The free function keys have system meanings (F11 and F12 on both systems); stopping a game is what returning to the editor means |
| K4 | Command on macOS for editing shortcuts | Every macOS editor uses it; rebinding stays possible |

**Checks (Debug unless marked).** Debug and Release build with no warnings; CPU tests 11/11 in both (`UserDataTests` now checks the two scopes and files); the live check passes in both. Driven through the macOS test driver with a scratch home folder:

| Check | Result |
| --- | --- |
| A rebound key after restart in two games | Undo bound to U in the user's file: U undoes in Samples and in Arena ("Undo: Nothing to undo"); Command+Z no longer does, since U replaced its only slot |
| Default keys | Command+Shift+Z: "Redo: Nothing to redo" |
| The editor context while playing | F8 plays; U reaches nothing; Ctrl+F8 stops; U undoes again |
| Opening from a running game | Ctrl+F8 in Samples without `--edit`: "Editing 'Perspective.ravenscene'", the scene reloaded from its file, U undoes |
| A clash | Undo bound to F5: "'ReloadGame' and 'Edit.Undo' share the key F5" |
| Engine keys moving out of a game's file | A developer key in Samples' `Bindings` file applied, then moved to the user's file; the game's file kept none |

**Open:** the Windows run (MSVC builds it in the pull request's CI; Control+Z and the per-user folder under `%LOCALAPPDATA%` are checked by hand there), and the S1–S3 comparison at the joint review.

### F6 — the viewport (2026-12-11, built on macOS)

Built on the Mac first, as F5 was; Windows builds it through the pull request's CI and checks it by hand at its next run.

- **The view rectangle** (`VulkanContext::SetViewRect`, `ViewRect` in `CameraView.hpp`): the frame renderer is built for a scene area inside the swapchain image. Images that followed the window's size follow the area's, the camera's aspect is the area's, and the passes that write the window (the output pass) set their viewport and scissor to the area; the tone map and SMAA's last pass read the scene's images at the pixel minus the area's origin. Outside the area the window is cleared to black, and the overlay still covers the whole window. A changed rectangle builds the frame renderer again, as a resize does (since the render scale it rebuilds only the render graph and its images, and the tone map reads the scene at that position times the scale: docs/VisualQualityDesign.md); one that reaches past the window is cut to it. `DrawFrame` returns the rectangle with the camera, and `FramebufferPointToView` turns a press into a pixel of it, so the game's picks and the editor's both work in the rectangle. In M9 the rectangle is the whole window; the probe option `--view-rect <x> <y> <width> <height>` (window points, times the content scale) sets another for the check.
- **The editor camera** (`Private/Editor/EditorCamera`): not an entity. It looks at a pivot from a distance and builds its own `CameraView`; `GameSession::Render` takes it in place of the scene's camera while editing, and the game's picks are not queued then. It starts where the scene's camera stands. Navigation (7a) comes from the editor context's actions: the right button looks, and with it held W, A, S, D, E and Q fly at the fly speed (5 m/s to start), which the wheel changes from 0.1 to 1000 m/s; Alt with the left button orbits the pivot; the middle button pans the pivot's plane with the cursor; the wheel zooms. Perspective, top, front and side views (Alt+1 to Alt+4), the last three orthographic at the scale the perspective view showed at the pivot. F frames the selection. A jump (a new view, framing) is a camera cut for temporal anti-aliasing.
- **Selection** (`Private/Editor/EditorViewport`): a click picks through the view rectangle with `PickWorld::Pick`, which now takes a skip test; an entity without a static mesh is hit when the click falls within 10 pixels of its position, where a marker of debug lines is drawn. Command+click on a Mac (Ctrl+click elsewhere) adds or removes one entity; a drag of more than 4 pixels draws a box and selects the entities whose positions lie in it (with the shortcut modifier, adds them); a click on empty space selects nothing, and so does Esc. Each change is logged ("Selected 2: cube, sphere").
- **Highlight, hide and lock:** the render world takes the editor's marks (`RenderWorld::SetEditorMarks`): selected meshes draw M8's outline in the editor's colour in place of their own `OutlineComponent`, and hidden meshes and sprites are not drawn (their shadows go with them). The marks are the editor's alone; the scene, its file and the history never hold them. H hides the selection and Alt+H shows everything hidden; L locks it and Alt+L unlocks everything. Picks and boxes pass through hidden and locked entities. The editor keeps entities by ID, so the selection survives undo, redo, Play and Stop.
- **Grid:** debug lines a metre apart, brighter every ten, the axes coloured, 50 m around the pivot in the ground plane (in the plane an orthographic side view faces); G turns it off and on. Edit mode only.
- **Commands** added to the list: View.Frame, Selection.Clear, Selection.Hide, Selection.UnhideAll, Selection.Lock, Selection.UnlockAll, View.Perspective, View.Top, View.Front, View.Side and View.Grid, editing only; Frame, Hide and Lock need a selection ("Nothing is selected"). The navigation and selection actions are in the editor context too, so they can be rebound and their clashes with commands and developer keys are logged.

**Delegated choices** (business alignment and expandability):

| # | Choice | Reason |
| --- | --- | --- |
| V1 | A click selects the nearest along the ray of the mesh under it and the markers near it, not a marker first | A marker behind a wall is not what the user sees under the cursor; section 3.5's "before the mesh pick" is kept as "both are tried" |
| V2 | The keys above (7a's buttons; F, Esc, H, L, G; Alt for the opposite or the view) | The common conventions of scene editors; every key is an action, so the user's map overrides it. *Checked against S3 and 7a at the joint review.* |
| V3 | Hiding takes an entity out of the selection; locking does not | What cannot be seen is not edited by mistake; a locked entity can still be framed or inspected |
| V4 | Boxes select by the entity's position; the shortcut modifier adds | Positions are cheap and cover entities without meshes; bounds-based boxes can follow when the panels need them |
| V5 | Hiding is an object flag in the render world that placement keeps, not leaving the object out of the sync | The slot and its upload stay, so showing again is one rewrite; the GPU's culling already skips hidden objects |
| V6 | The orthographic views pan with the right button as well, and do not turn | Turning would leave the axis the view is named for |
| V7 | The editor camera starts at the scene's camera | The first view in edit mode matches what the game shows |

**Checks (Debug unless marked).** Debug and Release build with no warnings; tests 12/12 in both (`EditorViewTests` is new: the press-to-rectangle mapping at several sizes and a mid-resize scale, a click's ray passing through what is drawn under it in all four views at four rectangle shapes, each camera move, framing; `PhysicsTests` checks the pick's skip test); the live check passes in both. Driven in Samples through the macOS test driver, with the validation layer and synchronization checks on and screenshots from the screenshot layer:

| Check | Result |
| --- | --- |
| The scene fills a probe rectangle | 800 × 500 at 80, 60 and 300 × 560 at 600, 100: the scene fills the rectangle at its aspect, the rest is black; resizing the window to 700 × 500 cut the first to 620 × 440 |
| Clicks select the object under the cursor | In the whole window and in both rectangles: the cube and the sphere at their drawn positions; a click outside the rectangle selects nothing |
| Ctrl+click, box, empty space | Command+click added the sphere ("Selected 2: cube, sphere"); a box around the sphere selected it and a sprite's marker; a click on the sky selected nothing |
| Hide and lock | H hid the cube and its shadow, and a click there selected the floor behind it; Alt+H showed it; the locked sphere was passed through to the floor, and selected again after Alt+L |
| Outline, frame, views, grid | The outline follows the selection; F framed the sphere; Alt+2 and Alt+1 switched to the top view (markers on the entities without meshes) and back; G hid the grid; look and orbit turn as expected |
| Play and Stop | The game's camera draws in the rectangle without the grid; after Stop the cube is still selected and outlined |
| The scene file unchanged | `git status` shows no change under `Games/` after every run |
| Validation | No validation or synchronization messages in any run |

**Open:** the second DPI scale. This Mac's only display is a 1080p screen at scale 1, so the probe ran at scale 1 only; the rectangle is in window points times the content scale and clicks are in framebuffer pixels, which the Windows run checks at 150 % and 200 %. *Checked at scale 2 on 2026-12-11 with F7, once the Mac's display ran at 4K looking like 1920 × 1080: the probe rectangle 800 × 500 at 80, 60 became 1600 × 1000 pixels at 160, 120, and clicks in it selected the cube and the sphere; Windows still checks 150 %.* The middle-button pan and the wheel (zoom and fly speed) were not driven by the test driver, which sends only left and right buttons; the unit tests cover them, and the Windows run tries them by hand. Also open: the Windows run, the comparison with S3 and 7a at the joint review, and measurement 2 (edit-mode frame rate) on Windows.

### F7 — the move, rotate and scale handles (2026-12-11, built on macOS)

Built on the Mac first, as F5 and F6 were; Windows builds it through the pull request's CI and checks it by hand at its next run.

- **Tools** (`Private/Editor/EditorHandles`, wired in `EditorViewport`): select (Q), move (W), rotate (E) and scale (R), one at a time; move starts selected, so a selection shows its handle at once. X switches the move and rotate handles between the world's axes and the entity's own; the scale handle always follows the entity's own, which its scale is along. The handle stands at the last selected entity that can move.
- **Handles:** move has three arrows and three squares for the planes between them, rotate three rings (the far half dimmer), scale three axes with boxes at their tips and a square in the middle for all three. They keep their size in points on the screen (100 points long) and are drawn with debug lines just beyond the camera's near plane, so they lie over everything while covering the pixels they would cover where they stand; lines are three pixels wide. The part under the cursor, and the one being dragged, is yellow. A press within 8 points of a part drags it; the handle is tried before selection.
- **Dragging:** a drag opens one history step on press, applies the newest change to every moved entity each frame, and commits on release, so one undo reverts it exactly. Esc during a drag cancels it (otherwise Esc selects nothing), and undo during a drag cancels it too. Moves follow the cursor's ray along the axis or across the plane; rotations follow the cursor around the ring, or across it when the ring is seen edge-on; scale follows the cursor along the axis on the screen, and never reaches zero. Several selected entities move together; a rotation turns their positions about the handle, the middle of the scale handle spreads them; an entity whose ancestor is selected moves with it only, and locked entities stay. Parents are respected: the change is made in the parent's space, so a child of a scaled, turned parent moves along the world axis that was dragged.
- **Snapping** with the game's steps (`EditorSettings.ravendata.txt`, F5): on the world's axes the moved position lands on the 0.5 m grid, on an entity's own axes it moves in 0.5 m steps; turns go in 15° steps, scale factors in steps of 0.1. Holding the shortcut modifier (Command on a Mac, Ctrl elsewhere) during a drag turns snapping off, or on where a step is zero. Each drag logs its result ("Moved cube by 0.85, 0.00, 0.00 m", "Rotated cube by 45.0 degrees").
- **Dragging along surfaces** (option C): a press on an entity already selected that moves on drags the selection over the surface under the cursor, whatever the tool. The pick passes through the dragged entities, their children and hidden entities. The dragged entity's bounds rest on the surface along its normal (the engine's pick now reports it, as `PickSurface`; the game's `PickHit` gains it with AA2-GP-08's contract batch, so games are not rebuilt for it now); with no surface under the cursor it slides at the height it started at. Surface drags are not snapped. A press on an entity not selected still starts a selection box, so a box can begin over the floor.
- **Commands** added: Tool.Select, Tool.Move, Tool.Rotate, Tool.Scale and Tool.Axes, editing only. The fly keys share W, E and Q with them: while the look button is held the keys fly and no editor command runs, so the clash check leaves the fly keys out.
- **Public headers,** additions only (no layout changes): quaternion product, inverse, axis-angle, rotation of a vector and rotation from a basis in `Transform.hpp`; `WorldPointToScreen` in `CameraView.hpp`, the inverse of `ScreenPointToRay`.

**Delegated choices** (business alignment and expandability):

| # | Choice | Reason |
| --- | --- | --- |
| H1 | Q, W, E and R for the tools, X for the axes | The common keys of scene editors; W, E and Q fly only while looking, as they do there. *Checked against S3 at the joint review.* |
| H2 | The move tool is selected at start | Selecting something shows what can be done with it |
| H3 | Handles are debug lines projected just beyond the near plane, not overlay quads | Lines over everything at the right pixels with no renderer change; the overlay draws only upright rectangles. The agency's handle look can replace the shapes without touching the arithmetic |
| H4 | World-axis moves snap to the grid, own-axis moves by steps; turns and scale factors by steps | Level layout lines things up on the grid; an entity's own axes have no grid |
| H5 | The shortcut modifier inverts snapping while held during the drag | Section 3.5's "Ctrl inverts snapping for one drag", with Command on a Mac as for its other shortcuts; releasing it mid-drag snaps again |
| H6 | A surface drag starts only on an entity already selected | A box started over the floor must not move the floor |
| H7 | The dragged entity rests on the surface by its bounds along the surface's normal | "Lands on the surface": a cube sits on the floor rather than half in it |
| H8 | Turns are made in the parent's space | Exact under parents of uniform scale. Under a non-uniformly scaled parent a child shears as it turns, as in every position, rotation and scale hierarchy; one undo restores it |

**Checks (Debug unless marked).** Debug and Release build with no warnings; tests 13/13 in both (`EditorHandleTests` is new: the quaternion arithmetic against the transform's matrices; which part a pixel hits, at two pixel scales; a child of a scaled, turned parent moved 1.3 m along the world's X, snapped to the grid, turned 60° about Z with 15° steps (its axes turned and its position kept), and scaled by 1.5 along its own X, each one step that one undo restores byte for byte and redo replays; local axes, plane moves, an axis seen end-on, the middle of the scale handle with two entities, scale never reaching zero, a parent that cannot be inverted; `PhysicsTests` checks the pick's normal); the live check passes in both, once its screenshot window was widened (it captured only the first 16,000 frames, which the 4K display's faster frames outran before the scene-reload step). Driven through the macOS test driver at scale 2 (the display at 4K looking like 1920 × 1080), validation and synchronization checks on:

| Check | Result |
| --- | --- |
| Handles | The three handles drawn on the cube over the scene at 200 pixels for 100 points; the part under the cursor yellow; local axes after X |
| Move, undo, redo | The X arrow dragged: "Moved cube by 0.85 m" onto the grid; Command+Z put it back, Command+Shift+Z moved it again |
| Esc during a drag | The cube followed the cursor, Esc put it back: "Cancelled the drag" |
| Inverted snapping | Command held during the drag: "Moved cube by 0.55 m", off the grid |
| Rotate, scale | "Rotated cube by 45.0 degrees" about the vertical, "Scaled cube by 1.50, 1.00, 1.00" |
| Dragging along surfaces | With the select tool, the floating cube dragged across the floor came to rest on it ("Moved cube by 2.62, -0.37, -0.60 m"); the same in the probe rectangle |
| A parented, scaled object | In Assemblies, `tip-a` (a flattened child of the stretched arm) moved 0.46 m along X with its shadow, turned 60° and scaled by 1.5 along its own X; one undo restored each |
| The scene files unchanged | Perspective and Assemblies have the same contents after every run |
| Validation | No validation or synchronization messages in any run |

**Open:** the Windows run (Ctrl for inverted snapping, 150 %), the comparison with S3 at the joint review, terrain as a surface when terrain exists, and the agency's look for the handles.

### F8 — saving (2026-12-11, built on macOS)

Built on the Mac first, as F5 to F7 were; Windows builds it through the pull request's CI and checks it by hand at its next run.

- **Save** (File.Save, Command+S on a Mac, Ctrl+S elsewhere): `EditorSession::Save` ends a drag held open as a step of its own, captures the edited world on the main thread, and hands it to `SceneWriter` (`Private/Editor/EditorSaving`), which encodes and writes it atomically as a background job of the engine's workers, one write at a time. When the write succeeds the unsaved mark moves to the history point the capture reflected (`EditHistory::GetSavePoint` and `MarkSaved(point)`), so an edit made while it wrote stays unsaved; a failed write is logged and nothing is marked. Each save logs the time the frame held and the job's time ("the frame held 0.1 ms for the capture, and the background encoded and wrote it in 0.6 ms"). Save writes even with nothing unsaved; a file written by an older build then takes the current component layouts, with every value kept.
- **No self-reload:** the job calls `SceneSession::ExpectWrite` with the bytes before it writes them, and the scene session drops a watched change that brings exactly those bytes. Sections of components the build does not have were already kept by F1.
- **Outside changes:** while the history has unsaved edits, the editor holds the scene session's reload (`SetReloadHeld`): the changed file waits unread, and the editor says so once with the two choices, File.KeepMine (Shift+Command+K) and File.LoadFile (Shift+Command+L). Keeping drops the waiting change, and the next save overwrites the file; loading applies it and starts a new history, as chosen, without the warning a lost edit gets. With nothing unsaved the scene reloads as before. A later change replaces the waiting one; a change back to the bytes last saved drops it. The play world never reloads under a running game, as before.
- **Recovery copies** (`RecoveryStore`): in the user's own Raven folder under `Recovery/<scene ID>/`, named by their UTC time in milliseconds, so names sort by age and copying a copy keeps its time. A copy is written an interval after unsaved edits begin and then about every interval while they last, from a capture on the main thread and an encode and write on the job, and before each Play from the capture Play takes anyway. A copy is not written twice for one history point. A scene keeps its newest copies up to the limit; a successful save removes its copies; at start, copies older than the age limit are removed for every scene. The limits are the user's (`EditorUserSettings` in `Settings.ravendata.txt`: 60 s, 5 copies, 14 days by default; at least 5 s, 1 to 100 copies, 1 to 3,650 days).
- **The recovery offer:** when the editor opens a scene with copies, the newest is compared with the file. One the file already holds is removed; otherwise the editor offers it once, with its age and the two choices, File.Recover (Shift+Command+R) and File.DiscardRecovery (Shift+Command+D). Recovering builds the edited world from the copy (`GameSession::RestoreEditScene`), starts a new history and marks it unsaved (`EditHistory::MarkUnsaved`) until a save; the copies stay until then. Discarding removes the scene's copies.
- **Commands** added: File.Save, File.Recover, File.DiscardRecovery, File.KeepMine and File.LoadFile, editing only; the last four are available only while their question waits. Messages name the keys as the router shows them (`EditorCommands::DescribeKeys`), so a rebound key is named right.
- **Public headers,** additions only (no layout changes): `SceneSession` gains `GetActivePath`, `ExpectWrite` and the held reload's four calls. Like F7's additions they change the game-contract hash, so games rebuild once; shipping F7 and F8 together keeps it to one rebuild.

- **What else could drop unsaved edits (added 2026-12-22, review EDIT-1):**
  - *F3 and F4* are refused while editing with unsaved edits, with one line that names the save key (`EditorSession::Prepare`). With nothing unsaved they work as before.
  - *Moving the scene's file*: the session follows the file to its new path and keeps the world and its history (`SceneSession::UpdateProject`). Only content that also changed waits as an outside change, with the same two choices. If a save was still writing to the old path, the edits stay unsaved. A save that finds the file gone says so and writes nothing, because a move is noticed a moment later; saving again writes the file.
  - *Ending the run* (the close button, a fatal error that unwinds, or Quit from the Dock on a Mac): `~EditorSession` writes a last recovery copy, unless the newest one already holds that history point, and says so. Without a folder for copies it warns that the edits are dropped. No question is asked on closing: S7's dialogs are M10's.
  - *Windows shutting down, restarting or signing out* (added 2026-12-27) ended the process without unwinding, so edits since the last copy were lost. The window now calls `Window::SetSessionEndHandler`'s handler while Windows waits for its answer; it writes the recovery copy and the user data. Checked by sending the window Windows' own messages and killing the process as soon as it answered: the next start offered the edits. Not checked with a real shutdown.
  - *Quit on a Mac* used to end the process without unwinding. It now closes the windows, so user data is saved too. A log-out is cancelled the first time and has to be repeated (from AppKit's documented behaviour; not run).
  - *Loading the file* answers one change: if the load fails, the next change waits again. A project update that fails leaves a waiting change waiting.
  - *Recovering an older copy* while this run has written newer ones copies the recovered world again, so the next start offers it.

**Delegated choices** (business alignment and expandability):

| # | Choice | Reason |
| --- | --- | --- |
| R1 | The two questions are answered by commands with keys until M10 draws them as notices | S7's notices need M10's panels; the commands are what their buttons will run, so nothing changes underneath. *The keys are checked against S1 and S7 at the joint review.* |
| R2 | Recovery copies in the user's own Raven folder, not the game's user-data folder | The game owns its user-data folder and ships it to players; the editor exists only in development runs |
| R3 | A copy's time is its name | A copy moved or backed up keeps its age, and the age limit needs no file dates |
| R4 | Save writes with nothing unsaved | An explicit save means "the file holds this now", also for a file written by an older build |
| R5 | A drag held when Save is pressed ends as its own step | As for Play: the file and the history agree |
| R6 | "Load the file" and recovering replace the history without the lost-edits warning | The user chose it; the warning stays for a scene replaced otherwise |
| R7 | The limits are clamped when read | A value typed by hand cannot make the editor write every frame or keep nothing |

**Checks (Debug unless marked).** Debug and Release build with no warnings; tests 14/14 in both (`EditorSavingTests` is new: a capture written by the background job, and by a writer without workers, reopens to the identical capture; a second write while one runs is refused; a failed write is reported and the next one runs; seven copies at one-minute steps keep the newest five; a copy at the same millisecond sorts after the newest; other files in a scene's folder are left alone; the age limit removes old copies of every scene and keeps new ones; a save removes a scene's copies and folder. `EditHistoryTests` adds the save point: an edit made while a save wrote stays unsaved, and a recovered world stays unsaved at every position until a save). Driven through the macOS test driver at scale 2 with the content watched, validation and synchronization checks on, the user folder in a scratch home:

| Check | Result |
| --- | --- |
| Save, close, reopen | The cube moved 0.85 m and saved (4,934 bytes; the frame held 0.1 ms, the job took 0.6 ms); reopened and saved again, the file is byte-identical, so the reopened capture is the saved one |
| No self-reload | No reload after any save, with the scene file watched |
| A killed process | The cube moved, Play wrote a recovery copy, `kill -9`; the next start offered the copy "from less than a minute ago", Shift+Command+R recovered the moved cube with nothing to undo |
| Discard | The copy, offered again on the next start, discarded: none left |
| The timed copy | 66 s after an edit a copy was written; the save removed it |
| An outside change, nothing unsaved | The file replaced with the sphere raised: the scene reloaded |
| An outside change, unsaved edits | After moving the cube, the file replaced again: not reloaded, the question asked once; Shift+Command+K kept the edits; the next change waited again, Shift+Command+L loaded it with no warning and nothing to undo |
| The scene file | Restored from version control after the runs (the runs saved it on purpose) |
| Validation | No validation or synchronization messages in any run |

**Open:** the Windows run, M10's notices for the two questions, saving while playing (the editor's keys are off while playing; the edited world does not change then), and measurement 5 (saving the 100k-entity scene) at F9.

### Characters in the editor (2026-12-27)

Built with [CharactersDesign.md](CharactersDesign.md#11-ch5-picking-the-pose-the-preview-and-the-views-built-2026-12-27), CH5.

- **Clicks and F (frame the selection) use the pose on screen**, not the bind pose: `PickWorld::Pick` takes the drawn poses (`PosedSkins`).
- **Three commands** play clips on the selected characters while editing: `Animation.Play` (Space), `Animation.NextClip` (full stop) and `Animation.PreviousClip` (comma). `AnimationPreview` lends the clip to the character only while the frame's poses are made, so the scene, its undo history and its file never see it. Play ends it.
- **Not built:** a panel for a component's values, so a joint's name is not set in the editor.

### F9 — the exit check, the Mac part (2026-12-11)

The exit checklist and the measurements of section 8, as far as the Mac can take them. The budgets are measured on Windows (planning decision 19), so the numbers below are the Mac's reference, not the record; the Windows run takes measurements 1 to 6 on the minimum-spec laptop and closes the milestone.

- **Added:** `EditHistoryTests` gains the hundred mixed steps (exit item 2); the undo and redo messages give their time (budget 4).
- **Fixed:** the Windows builds had failed since F6 on a warning treated as an error (`VulkanRenderGraph.cpp`, a local `output` hiding another); renamed `writesOutput`. To find the like before Windows does, every engine and test file changed in F6 to F8 was also compiled with clang's `-Wshadow` and `-Wshorten-64-to-32`: nothing else.

**Exit checklist:**

| # | Item | Result |
| --- | --- | --- |
| 1 | Play and Stop leave the edit world byte-identical; a selection survives both | `--edit-check` in Release: byte-identical after 300 played frames in Samples' Perspective (the game changed 3 sections of its copy) and Arena (11), and after 120 in the 100k scene (3). The selected cube stays selected, outline and handle, after Play and Stop |
| 2 | One hundred mixed steps undo and redo to byte-identical captures | `EditHistoryTests`: one hundred steps of all six kinds from a fixed seed (values set, components added and removed, entities created, reparented, renamed and destroyed), each capture matched on the way back and forward again |
| 3 | A throwing game system, a failed game reload and a failed asset reload lose no unsaved work | With the cube moved and unsaved: the game rebuilt with a system that throws during play ("Game system 'Rotators' failed … Suspended"), a game build that does not compile ("Game build failed; keeping active code"), the module rebuilt again, and a texture replaced by a file that is not a PNG ("Cannot reload image"); Save then wrote the same bytes as the earlier save of the moved cube |
| 4 | A killed process offers its recovery copy, within the limits | F8: offered and recovered after `kill -9`; the count and age limits in `EditorSavingTests` |
| 5 | Korean through the IME, Arabic and Latin text | F3 on Windows with the Microsoft Korean IME. The Mac's IME was checked only with a simulated one (macOS backends, 2026-12-10) |
| 6 | A player build cannot open the editor | The macOS Arena player (`BuildPlayer.py --profile arena`) started with `--edit --edit-check --ui-probe` ran the game; Control+F8, F8 and Command+S opened nothing |
| 7 | Every measurement recorded and inside its target | Windows (below) |
| 8 | Every test passes; CI passes on Windows, macOS and Linux | 14/14 in Debug and Release on the Mac. CI: Windows fixed as above, to be confirmed by its run; Linux still stops at the missing `Platform::FillRandomBytes` |

**Measurements, Mac reference (M1 Pro, Release, display at scale 2):**

| # | Measurement | Target (Windows) | Mac |
| --- | --- | --- | --- |
| 3 | Play to first played frame, 100k scene (200,257 entities) | ≤ 1.0 s | Copy 336 ms, first played frame 354 ms after Play; Stop 208 ms with the check's captures (Windows F1: 581 ms) |
| 4 | Undo or redo of a single-entity step | Within one frame | 0.01 ms, in the 100k scene |
| 5 | Save of the 100k scene: time the frame is held | ≤ the capture time alone | Held 68.7 ms, which is the capture; the job encoded and wrote 27,697,507 bytes in 108 ms. A save of the unchanged scene is its file, byte for byte |
| 1, 2, 6 | Editor UI time, edit-mode frame rate, 50k steady state | Section 8 | Windows only |

**Open, for the Windows run:** measurements 1 to 6 on the minimum-spec laptop; the hand checks of F5 to F8; CI on Windows with the fix; then the joint review (S1 to S7 against the delegated choices) and the milestone's close. Linux's `FillRandomBytes` is the one known CI failure left.

### F9 — the close-out kit (2026-12-11)

What the Windows run needs to close M9 in one sitting, built and run on the Mac.

- **`scripts/Test-Editor.py`** drives the editor through `RavenHost` on Windows and macOS and replaces the F5–F8 hand runs and the Mac part's scratch scripts. It builds a source snapshot with the generated 100k scene (as the benchmarks do), so the scenes it saves are the snapshot's, then runs eight checks (the eighth, `unsaved`, added 2026-12-22) and writes `out/editor-check-*/summary.md`: Play and Stop byte-identical in Samples, Arena and the 100k scene with measurement 3 (exit 1); the editing keys, a click selection, a handle drag with undo, redo and Esc, the selection kept through Play and Stop, a save with no self-reload and a reopened save of the same bytes (F5–F8, exit 1, measurement 4); a killed process's copy recovered and, in a second round, discarded (exit 4); an outside change reloading, then waiting behind unsaved edits, kept and loaded (F8); unsaved edits surviving F3, F4, a moved, broken or missing scene file and the close button (`--only unsaved`); Ctrl+F8 opening the editor from a running game (F5); the 100k scene's save and undo times (measurements 4 and 5); and a built Arena player ignoring every editor option and key (exit 6). The window is 1280 × 720 pixels in every run, so the scene's entities fall on the same pixels on every display; handle positions follow the display scale the driver reports.
- **`--user-settings <folder>`** (development builds only) puts the user's own Raven folder somewhere else for one run. Windows reads that folder from the system, not from the environment, so without it a test's keys and recovery copies would land in the developer's own.
- **The drivers** gain held modifiers, drags and pointer moves, and the display scale: `MacTestDriver.m` with `mods`, `mouse` and `scale`; the Windows driver posts the modifier keys, mouse moves and buttons with their flags, and reads the window's DPI. The tracked Mac driver now does what the scratch one did in F5–F8. *The Windows side is written, not yet run.*
- **`Benchmark3D.py showcase --edit`** measures in edit mode (measurement 2), and every showcase result now holds each pass's GPU time by name.
- **Linux's `FillRandomBytes`** (`Platform/Linux/LinuxRandom.cpp`, `getrandom`), the one link error in CI's Linux job.

**Checks (Mac, Release).** A run from a fresh snapshot passed all 21 results: Play and Stop byte-identical in the three scenes (Arena's game changed 12 sections); measurement 3 at 447 ms (copy 426 ms, Stop 247 ms); every F5–F8 item; the reopened save `e271593ec461`, the same bytes as the hand run; measurement 4 at 0.01 ms (small scene) and 0.02 ms (100k); measurement 5 held 59.1 ms for the capture while the job wrote 27,697,507 bytes in 107 ms; the player check. Measurement 2's Mac reading is in [GlobalIlluminationDesign.md, section 9](GlobalIlluminationDesign.md#9-the-mac-before-gi-2026-12-11): edit mode costs nothing over play.

**The Windows run, in order:**

```powershell
python scripts/Test-Editor.py --preset x64-release
python scripts/Benchmark3D.py showcase m9-edit --edit
python scripts/Benchmark3D.py scale m9-50k --meshes 50000 --layout field --animation all --lights 256 --shadowed 8
```

Then by hand: Korean through the IME in the `--ui-probe` fields (exit 5), Control+Z with a rebound key in a second game, and clicks at 150 % and 200 % display scale. The 50k case's options are V10's lit field; compare with its record for measurement 6. Measurement 1 stands from F4 unless the widget screen changed.

### F9 — the Windows run (2026-12-27)

Laptop, Release, 2560 × 1440, high, GI on, on the development build of the Characters work.

| # | Measurement | Target | Windows |
| --- | --- | --- | --- |
| 2 | Edit mode, Overlook and Hall (three 10 s runs each) | 60 FPS | **151–163 and 123–126 FPS**; CPU preparation 0.35–0.57 ms on slow frames |
| 3 | Play to first played frame, 100k scene | ≤ 1.0 s | 583 ms |
| 4 | Undo or redo of a single-entity step | Within one frame | 0.02 ms, and 0.01 ms in the 100k scene |
| 5 | Save of the 100k scene: time the frame is held | ≤ the capture | 69.2 ms, which is the capture |
| 6 | The lit 50k field, every object moving | No regression against M8 | **Not met on this run:** 90–93 FPS and GPU 11.8–12.2 ms on slow frames are fine, but CPU preparation took 3.5–4.0 ms on typical and 4.1–5.0 ms on slow frames, against V10's 2.97–3.06 and a budget of 3.5 |

`Test-Editor.py` passed every check. Measurement 1 stands from F4.

**Measurement 6, looked into.** The engine from before the job-system change of the same day, run in turns with today's in one sitting, reads the same or slightly higher (typical 3.6–3.8 against 3.5–3.6 ms), so that change is not the cause. Held to 75 FPS, as GI's comparison of 2026-12-20 was, today's engine takes 3.0–3.1 ms typical and 3.7 on slow frames, against 2.8 and 3.15 then. The browser and chat were open this time and closed then. So slow frames are 0.2 ms over the budget with programs open, and one run on a quiet desktop has to show whether the 0.5 ms since then comes from those programs or from the milestones between.

**Open:** that quiet run; the hand checks (Korean typing, Ctrl+Z with a rebound key in a second game, clicks at 150 % and 200 % scale); the owner's joint review.
