# Characters: blending, the animation graph and attachments

Status: **decided 2026-12-27** (owner: "I agree with all three recommendations, start building Characters"): the recommendations of section 3. All steps are built on Windows and the exit check passed ([CH1 and CH2](#8-ch1-and-ch2-the-graph-and-blending-built-2026-12-27), [CH3](#9-ch3-events-and-movement-from-the-clip-built-2026-12-27), [CH4](#10-ch4-attachments-and-their-colliders-built-2026-12-27), [CH5](#11-ch5-picking-the-pose-the-preview-and-the-views-built-2026-12-27), [CH6](#12-ch6-measurements-and-the-exit-check-2026-12-27)); the owner's joint review is open. It resumes skeletal animation's steps A4 and A5 ([SkeletalAnimationDesign.md](SkeletalAnimationDesign.md)) after [Crowds](CrowdsDesign.md), with an exit of its own. AN-A to AN-G stand; this note settles what they left open and what Crowds changed. The format as built is explained in [AnimationGuide.md](AnimationGuide.md).

**Goal.** A character walks and runs by speed and direction, swings a sword with its upper body while its legs keep walking, and the sword in its hand hits on the right frame. A designer sets that up in a text file that reloads while the game runs.

## 1. What existed before

- **One clip at a time.** `AnimatorComponent` plays one clip with a crossfade; game code picks the clip and asks `ClipPassed` for a moment in it.
- **Two tiers** (Crowds, CR3). A hero has a pose of its own, up to 150 of them. The rest are a crowd that shows shared poses, one clip each, and changes clips with a cut. The game sees the same unit in both.
- **Drawing is done.** Skinning, bounds, motion vectors, shadows and LODs take any pose, so blending changes nothing after the pose is made.
- **Clips at hand:** KayKit's walks, runs, idles, hits, deaths, jumps, a throw and item use, all moving in place. There is no sword and no melee clip, and no clip that carries its own movement.
- **Picking and the editor's selection** used the bind pose.

## 2. How it works

### The graph file

A text asset, `.ravenanim`, in the game's content. `Games/Samples/Content/Animation/Knight.ravenanim` is the sample; in short:

```text
raven-animation-graph 1
id 3f0c7f52…
parameter speed 0 smooth 0.12
flag airborne
trigger attack wait 0.2

layer Body
state Move
  blend speed
    0.0 clip <Idle_A>
    1.6 clip <Walking_A>
    4.0 clip <Running_A>
state Fall
  clip <Jump_Idle> loop
transition Move -> Fall when airborne fade 0.15
transition Fall -> Move when not airborne fade 0.2

layer Arms mask chest
state Rest
  empty
state Throw
  clip <Throw> once
transition Rest -> Throw when attack fade 0.1
transition Throw -> Rest at end fade 0.25
```

- **Blends** go along one parameter (speed) or two (speed and turn). Clips in one blend run in step: they share how far round they are, not seconds, so the feet of a walk and a run meet the ground together.
- **Layers** play over the layer before them, on the joints their mask names. A layer can also add to the pose under it (a lean, a breath).
- **Errors** name the line; the last good graph stays in use. A changed graph keeps each character's state if that state still exists (T13).

### In the game

- **`AnimationGraphComponent`** sits beside `AnimatorComponent` and names the graph. Game code sets parameters by name, `Set(graph, "speed", 2.1f)`; names become numbers when the game compiles, so there is no lookup and a graph edit does not break the game. Units without a graph work as today.
- **State lives in the component** as plain data, by state name, and moves on the fixed step. Replays and reloads stay correct, and saves need nothing extra.
- **Events** arrive as a list on the next fixed step, in the order of persistent IDs, like physics contacts. `ClipPassed` stays for units without a graph.
- **Movement from the clip** (root motion) is chosen for each state. The clip's movement goes into `MoverComponent` as its wanted velocity, so walls and slopes still stop the character.

### In the two tiers

| | Hero | Crowd |
| --- | --- | --- |
| Rules: states, parameters, events, movement | The same | The same |
| Shown | Everything: blends, layers, fades | The strongest clip of the first layer that has one, as a shared pose; changes are cuts |

So a soldier may cross from crowd to hero without the game noticing, and 5,000 units with graphs cost the pose store nothing new.

### Attachments

- **`JointAttachmentComponent`** makes an entity follow a joint of its parent: a sword, a shield, a rider. It is set by joint name with an offset.
- **It moves twice:** on the fixed step for its collider, so hits do not depend on the frame rate; and each frame for drawing.
- **For a crowd too,** held things stay entities and models of their own, which a game can swap at any time: nothing is merged into the unit's mesh (owner, 2026-12-28). The engine keeps them cheap instead ([section 10](#10-ch4-attachments-and-their-colliders-built-2026-12-27), Held gear for a crowd).
- **Where held gear is, for the CPU.** Gear that nothing needs on the fixed step (no collider, no nest of attachments, no `PlaceOnStep`) is drawn at the joint by the GPU, after its character's place ([CrowdsDesign.md, section 18](CrowdsDesign.md#18-blending-on-the-gpu-held-gear-from-its-character-and-parallel-game-systems-2026-12-28)). Its world transform on the CPU follows its character at each step, at the joint where it was last placed, so game code and picking that read it find it with its character, but not on the joint's latest frame.

## 3. Owner decisions

All three were decided as recommended (owner, 2026-12-27). Decision 2's files were approved and downloaded the same day (owner: "Yes, download both packs"); [their README](../Games/Samples/Content/Meshes/KayKit/README.md) lists them.

| # | Question | Options | Recommended |
| --- | --- | --- | --- |
| 1 | **What scale must it hold?** | (a) 50 characters near the camera, up to 150 joints and 30,000 vertices each, at 60 FPS on the laptop at 2560 × 1440, high, GI on. (b) The same with 100. (c) 50 of them in the middle of the 5,000-unit battle | **(a)**, with (c) recorded but not required. (a) is AN-D's RPG row and shows characters' own cost. (b) is more than an RPG scene shows. (c) is what an action RTS needs, but the close battle view has little GPU room left when the laptop is warm |
| 2 | **What do we build it with?** | (a) A free (CC0) sword and melee clips on the Knight's rig, a download. (b) Only clips made by our own tool | **(a)** for the look and your review, with (b) for the tests either way. It also gives Crowds its missing attack. I would name the exact files, their source and size, and ask before downloading |
| 3 | **Is the graph file right for designers?** | (a) The text file above. (b) Wait for the editor's graph panel | **(a)**, as AN-E decided. The question is only whether the sketch reads well; a panel can edit the same file later |

## 4. Delegated technical choices

| # | Choice | Reason |
| --- | --- | --- |
| C1 | At most 16 parameters, 4 layers and 8 clips in one blend | The component stays a small, plain value; the limits are named in the error |
| C2 | States and parameters are stored by a number made from their name; two names giving one number are refused at load | Survives edits and reloads without a lookup |
| C3 | Additive layers use the difference from the clip's first frame, worked out while sampling | No second clip format |
| C4 | Graphs step on the workers in pieces, with no shared writes; events are gathered for each piece and then sorted | The parallel loop's rules ([JobSystemDesign.md](JobSystemDesign.md#the-parallel-loop-2026-12-27)) |
| C5 | For a collider, only the joints from the root to the attached one are sampled on the fixed step | A full pose there would double the sampling |
| C6 | Built on Windows first | Windows is the head platform again (AN-G said Mac first) |

## 5. Steps

| Step | Contents | Shown by |
| --- | --- | --- |
| CH0 | This note and the decisions | — |
| CH1 | The graph asset: states, transitions, parameters, reload, errors | The Knight idles, walks and falls by a file edited while it runs |
| CH2 | Blends in step, layers with masks, additive layers | It steers by speed and direction and throws while walking |
| CH3 | Events and movement from the clip | A dodge that travels; footsteps as sounds on their frames |
| CH4 | Attachments and their colliders | A sword in the hand that hits on its event |
| CH5 | Picking the posed mesh; playing a clip while editing; views of states, layers and events | Clicking a raised arm selects the character |
| CH6 | The Characters scene, measurements, the guide, the exit check | Section 6 |

Built directly, with one joint review at the end (AN-G). The first look at a moving, blended character comes at CH2.

## 6. Exit

| Measurement, on slow frames (the slowest 5% start here) | Limit |
| --- | --- |
| The whole frame, decision 1's scene | 16.6 ms, and 20 ms for the slowest 1% |
| Animation on the CPU | 1.0 ms |
| Skinning on the GPU | 0.8 ms |
| 5,000 units with graphs: added to the simulation step | 0.3 ms |
| The 5,000-unit battle, Overlook, Hall and the 50k field | No regression |

**Will it fit?** Estimates only, to be measured at CH2 and CH6. 50 characters with two layers, each in a fade between two blends, sample about 400 to 800 clips of 150 joints a frame. From the Mac's timing of 2,000 Knights (A2) that is about 0.3 to 0.7 ms. Skinning 1.5 million vertices takes about 0.6 ms, from the laptop's 5.3 ms for 12.5 million (A3).

**Checklist:** the goal above, shown in one scene; events on the same step in every run; a broken graph keeps the last good one; the sword's collider hits only on its event; the game rules give the same result whether a unit is a hero or in the crowd; a guide for designers.

## 7. Risks

| Risk | Answer |
| --- | --- |
| Legs and arms that do not fit together when only the arms swing | Masks can fade over a few joints; judged at CH2 |
| The battle's simulation row has no room for graphs: 3.3 of 3.5 ms today in the close view, so 0.3 ms more goes over | The battle keeps its game code and stays inside its limit. The cost for 5,000 units is measured in CH1; before a battle uses graphs, as much time has to be found elsewhere in that row |
| No 150-joint character at hand | The test tool makes one; a real one waits for a game's own art |
| Free clips made for another rest pose | The binding refuses them with a message (A2); only clips on the same rig are chosen |

## 8. CH1 and CH2: the graph and blending (built 2026-12-27)

**On screen.** `Levels/Characters.ravenscene` (after Physics in the F4 order): one Knight walks a round by itself, up a ramp and off its end, and throws while it walks; the player walks the other. [AnimationGuide.md](AnimationGuide.md) has the keys and the format.

**How it is built**

- `Private/Animation/AnimationGraph` reads the file. `GraphStates` moves a character's states by one step (`StepGraph`) and mixes its pose (`SampleGraph`). `StepAnimators` steps graphs on the workers before the other animators.
- **A graph drives the animator.** It writes the strongest clip of the first layer into `AnimatorComponent`, so a crowd shows graphs through the shared poses it had, unchanged. A hero's pose comes from the whole graph.
- **The clips of a blend share how far round they are**, 0 to 1. A cycle's length is the mixed length of its clips.
- **Blends in two directions** weigh each clip by how far the parameters lie from it toward every other clip, the smallest deciding (gradient bands). Along one parameter this is the plain mix of the two neighbours.

**Changed from the proposal**

| Proposed | Built | Reason |
| --- | --- | --- |
| A `skeleton` line | None | A graph plays on any skeleton its clips fit; the binding already refuses the others |
| `mask spine/chest/**`, with a `fade` over joints | `mask chest`, and more `mask` lines with a `weight` | Shorter, and a designer sets the fade joint by joint |
| Nothing for sudden changes | `smooth` on a number, `wait` on a trigger | A blend that follows a jump in speed pops; a throw pressed a moment early is lost |
| Transitions between two states | Also `any ->` | A hit or a fall leaves every state |

**Checks** (Debug and Release, no warnings; 23 of 23 CPU tests in both, the GPU test and the 3D smoke test in Release; the Battle's close view against the build before, in turns: no difference beyond noise)

| Check | Result |
| --- | --- |
| `AnimationGraphTests` (new) | Thirteen kinds of mistake refused by line; triggers, fades that turn round, `at end`; blends in one and two directions; masks; an additive layer; the crowd's clip follows the graph |
| Same result on every run | 900 steps of the scene twice, identical (`--determinism-check 900`) |
| A broken edit while running | "line 13: no parameter is called "sped""; the last good graph played on, and the repaired file replaced it in under 1 ms |
| A player's package | The scene stages its graph, the Knight and the two clip files, and nothing else of the pack |
| The editor | Every check of `Test-Editor.py` |

**Cost** (`AnimationBenchmark`, laptop, Release, two runs)

| Measurement | Typical | Slow frames | Limit |
| --- | --- | --- | --- |
| 5,000 units' graphs, three layers, one change of state a second or more each | 0.16–0.19 ms | 0.23–0.31 ms | 0.3 ms in the step |
| 50 heroes' poses, every layer in a fade, 24 joints | 0.05 ms | 0.11–0.12 ms | part of the 1.0 ms for animation at 150 joints, CH6 |

The first sits at its limit, measured apart from a running scene; CH6 measures it in one.

*Both open points closed with CH3: the new clips dodge in four directions and swing a sword.*

## 9. CH3: events and movement from the clip (built 2026-12-27)

**On screen.** The Characters scene: the Knight dodges the way you steer (C), and swings (F). Each footstep and each swing makes its sound on its event. The walking Knight does both by itself.

**How it is built**

- **Events are lines under a clip**, in the clip's own seconds. `GraphStates` finds those a step passed; `StepAnimators` gathers them on the workers and orders them by persistent ID. Systems read them on the next fixed step through `SystemContext::Animation`. A quick-save keeps them.
- **Only the clip that shows most sends events**, and only in the state its layer is in. A standing character makes no footsteps, and a swing cut short by a hit does not land.
- **`movement` on a state** hands the clip's way over the ground to the character. The way is read from the clip when it loads, from the first joint that travels, so rigs that move their root and rigs that move their hips both work. The pose is then held in place, for heroes and crowds alike.
- **The mover does the moving.** The graph writes `ClipVelocity` and `ClipShare` into `MoverComponent`; both backends use them for one step, in place of the game's velocity by that share. Walls, slopes and other units stop a dodge as they stop a walk.

**Changed from the proposal**

| Proposed | Built | Reason |
| --- | --- | --- |
| The clip's movement as the wanted velocity | Two fields of its own, for one step | The game sets its velocity every step; one would overwrite the other. It also lets a fade share the movement |
| Root motion | The way over the ground only | Height belongs to physics. Turning by the clip is not built: no clip at hand turns |
| — | `movement 3` goes three times as far | The pack's dodges travel 0.25 to 0.65 m |

**Checks** (Debug and Release, no warnings; 23 of 23 CPU tests in both; the GPU test, the 3D smoke test and every check of `Test-Editor.py` in Release)

| Check | Result |
| --- | --- |
| `AnimationGraphTests` | Five more kinds of mistake refused by line; each event once a round, at the start, at the end and across a loop; none from a state fading out; the distance moved equals the clip's; the pose stays in place, for heroes and crowds |
| Same result on every run | 900 steps of the scene twice, identical, dodges and swings included |
| Edits while running | A moved event replaced in 0.2 ms; an event past its clip's end is named once in the log; a wrong `movement` is refused by line and the last good graph plays on |
| A player's package | Stages the four clip files and the sounds the scene uses. The sword and shield files stay out until CH4 uses them |
| The battle, close view, against the build before CH1, in turns | No difference beyond noise: 9.2–9.4 ms typical in the new build, 9.2–9.5 before |

Sounds were not listened to; the owner's look covers them.

**Cost** (`AnimationBenchmark`, laptop, Release, last three runs)

| Measurement | Typical | Slow frames | Limit |
| --- | --- | --- | --- |
| 5,000 units' graphs, now with dodges and about 250 events a step | 0.26–0.29 ms | 0.32–0.38 ms | 0.3 ms in the step: **over** |
| 50 heroes' poses, every layer in a fade, 24 joints | 0.06–0.07 ms | 0.11–0.12 ms | part of the 1.0 ms for animation, CH6 |

The first version took 0.61–0.78 ms on slow frames; weighing each blend once a step and looking up only the characters that a clip moves brought it down. On one thread the rules take 0.86 ms, so the rest is starting and ending the workers. The benchmark is also harsher than CH1's: more states, clips and changes. CH6 measures it in a running scene and decides there. No battle uses graphs yet.

## 10. CH4: attachments and their colliders (built 2026-12-27)

**On screen.** Every Knight of the Characters scene holds a sword and a shield. Two practise on each other: each blow makes the other flinch, with a sound, on the frame where the blade is in front.

**How it is built**

- **`JointAttachmentComponent` names a joint of the parent.** The entity stays an ordinary child: its own transform, meshes, colliders and children count from the joint.
- **`JointPlaceComponent` is the engine's half**: the joint's matrix, put between the parent and the entity's own transform wherever the scene works out a world place. It is never saved.
- **On the fixed step** `Attachments` samples only the joints from the root to the attached ones (`JointChain`), for near and far characters alike (C5). For drawing it takes the joint from the pose that is drawn, and gives the step's back afterwards, so game code never sees the smoothed one.
- **Only what needs it is placed on the step** (owner, 2026-12-28): an entity with a collider on it or below it, one in a nest of attachments, or one with `PlaceOnStep`. Others keep the last drawn place ([CrowdsDesign.md, section 15](CrowdsDesign.md#15-held-things-placed-on-the-step-only-when-needed-2026-12-28)). When the drawn joint of one with children moves, its joint place is stamped as changed, so what places the branch from it sees the change ([CrowdsDesign.md, section 20](CrowdsDesign.md#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29)).
- **`PhysicsQueries::Overlap(entity)`** asks what an entity's own collider touches where it is now. The sword's collider is a sensor; the game asks on the event `blow` and at no other time.

**Changed from the proposal**

| Proposed | Built | Reason |
| --- | --- | --- |
| The collider hits on its event | The game asks the collider on the event | No collider is switched on and off, and nothing is missed or hit twice when events and contacts fall on different steps |
| Set by joint name with an offset | By joint name; the entity's own transform is the offset | One way to place things, and the editor's handles already move it |

The blow moved from 0.42 to 0.38 seconds: drawn over the pose, the blade is in front from 0.30 to 0.38 and past by 0.42.

The shield was first drawn between the arm and the body (owner, 2026-12-27): the model's middle is its plate, not its grip. The scene now holds it 0.165 m further out, with the hand on the grip.

**What the practising pair is, and is not.** Each swings every 3.5 seconds by a clock, in turns. The blow is asked of the blade's box against the other's capsule, at one moment, on the clip's own frame. A hit plays the flinch and a sound. There is no health or damage, the shield blocks nothing, and neither aims nor steps.

**Shapes, as other engines have them (owner, 2026-12-27).** A character walks with one capsule and is hit on a few simple shapes, never on its triangles: Unreal moves `ACharacter` with its capsule and traces against the bodies of a Physics Asset, Unity moves a `CharacterController` capsule and hits primitive colliders on bones, Godot moves a `CharacterBody3D` with a `CapsuleShape3D` and hits `Area3D` shapes. A Knight has two: the capsule it walks with, which is all a sword can hit, and the blade's box. The capsule is as wide as the helmet (radius 0.6 m) and reaches its top (2.4 m), so one shape does both jobs (owner, 2026-12-28: "keep things simple"). It replaced a slim walking capsule (radius 0.35 m, 1.8 m tall) plus a sensor sphere on the head joint; every blow had landed on the sphere, and the wide capsule takes the same 19 of 28 blows in the practising pair (the other 9 are the walking Knight's swings at the air). Knights now stand at least 1.2 m apart, which also keeps their helmets from overlapping, and no hit shape follows a joint on each step. A second capsule on the spine was dropped earlier, since it repeated the walking one. The collider view (F10) drew each capsule from the triangles Jolt makes to show it, which looked like a detailed body shape; it now draws outlines.

**Held gear for a crowd (2026-12-28).** A crowd's units hold their gear the same way: entities and models of their own, never merged into the unit's mesh. What keeps 10,000 of them cheap (only changed attachments looked at, places of held joints kept per clip, drawn places written without a world pass) is in [CrowdsDesign.md, section 14](CrowdsDesign.md#14-held-gear-for-a-crowd-2026-12-28).

**Checks.** `AnimationGraphTests`: the joints sampled for an attachment are where the full pose has them, for a graph and for a clip; children of the attached entity follow; removing the component lets go. In the scene, every blow of the practising pair touched the other once. The attached models are in a player's package.

## 11. CH5: picking the pose, the preview and the views (built 2026-12-27)

- **Picking.** A click tests the triangles of the pose that is drawn, for heroes and crowds (`PosedSkins`, `PickWorld`); a character's box is tried first, so only the few under the cursor are posed on the CPU. The game's picks, the editor's selection and framing all use it. In the editor, a click on a raised arm selected the Knight.
- **A clip while editing.** Space plays the selected characters' clip; comma and full stop change it. The clip is lent to them only while the frame's poses are made, so the scene, its undo history and its file never change ([EditorDesign.md](EditorDesign.md#characters-in-the-editor-2026-12-27)).
- **The views.** Shift+F10 adds a panel for the three nearest characters (states, fades, parameters, events) and the boxes that decide whether a skinned mesh is drawn (T14).

**Checks.** `PhysicsTests`: a ray hits an arm where the pose has it and misses where the bind pose had it, for a pose of its own and a crowd's shared one; a pose that does not fit the mesh falls back to the mesh as stored.

## 12. CH6: measurements and the exit check (2026-12-27)

**The scene.** `scripts/Benchmark3D.py characters <label>` makes it and prints the rows. `SamplesTool create-cast-model` builds the character no pack had: 150 joints that all move in every clip, 30,000 vertices, fingers, hair, a cloak and a skirt. Fifty of them walk, run, dodge and swing around the camera, each with a sword and a shield, every one drawn as a hero. Nothing of it is tracked in `Content`.

**Results** (laptop, Release, 2560 × 1440, high, GI on, Fifo; 16 seconds for the first two tables)

| Decision 1's scene, ms | Typical | Slow frames | Slowest 1% | Limit | |
| --- | --- | --- | --- | --- | --- |
| Whole frame | 5.4 | 14.4 | 15.0 | 16.6, and 20 for the slowest 1% | passed |
| Animation on the CPU | 0.46 | 0.72 | 0.95 | 1.0 | passed |
| Skinning on the GPU | 0.36 | 0.63 | 0.66 | 0.8 | passed |
| GPU, whole frame | 4.7 | 5.5 | 5.6 | — | |
| Clips, graphs and attachments, frames with a step | 0.20 | 0.32 | 0.41 | — | |

The scene ran at 144 FPS. Its slow frames are longer than either the CPU's or the GPU's work, because the display paces them.

| The same 50 in the middle of the 5,000-unit battle (decision 1 (c), recorded only), ms | Typical | Slow frames | Slowest 1% |
| --- | --- | --- | --- |
| Whole frame | 9.7 | 11.2 | 12.6 |
| GPU, whole frame | 9.3 | 10.1 | 10.6 |
| CPU, whole frame | 5.1 | 8.8 | 9.3 |
| CPU, simulation | 2.8 | 5.1 | 5.6 |
| CPU, animation | 1.4 | 1.9 | 2.1 |

So the frame would hold 60 FPS there, but the simulation, the animation and the CPU's total go over the battle's own CPU limits (3.5, 1.0 and 8.0 ms).

| 5,000 units with graphs, two runs of each, ms in a step | Typical | Slow frames | Limit | |
| --- | --- | --- | --- | --- |
| Playing one clip each | 0.16, 0.15 | 0.21, 0.20 | — | |
| Playing the Knight's graph | 0.34, 0.34 | 0.44, 0.44 | — | |
| **What graphs add** | **0.18** | **0.23** | 0.3 | passed |

CH3's benchmark was over because it counted the whole step, while the limit is what graphs add. A walk over all the characters that found nothing to do is gone too.

| No regression, against the build before CH1 (the battle: before CH4), in turns | Before | Now |
| --- | --- | --- |
| Battle, close view, whole frame, typical / slow | 9.0–9.1 / 11.5–11.6 | 8.8–9.2 / 11.6–11.9 |
| Overlook, GPU | 5.0–5.1 / 5.6 | 4.9–5.1 / 5.1–5.6 |
| Hall, GPU | 5.9–6.1 / 6.9 | 6.0–6.2 / 6.9–7.0 |
| 50k field, GPU, four runs | 9.2–9.4 / 9.8–10.0 | 8.9–9.2 / 9.5–9.8 |
| 50k field, CPU preparation, nine runs | 2.9–3.8 / 3.2–4.5 | 3.0–4.1 / 3.3–4.7 |

No difference beyond noise. The field's CPU time swings by a third between runs of the same build, in every stage alike, which is the laptop's clock.

**The exit checklist**

| Item | Result |
| --- | --- |
| The goal, in one scene | The Characters scene: walks and runs by speed, dodges by direction, swings while walking, the sword hits on its frame, the file reloads while it runs |
| Events on the same step in every run | 900 steps twice, identical |
| A broken graph keeps the last good one | Shown in CH1 and CH3 |
| The sword's collider hits only on its event | The collider is a sensor that nothing asks but the event `blow`; every blow of the practising pair hit once |
| The same rules for a hero and in the crowd | The scene run with every Knight a hero and with every one in the crowd: the same result after 900 steps |
| A guide for designers | [AnimationGuide.md](AnimationGuide.md), complete |

**Checks.** Debug and Release build without warnings; 23 of 23 CPU tests in both, the GPU test, the 3D smoke test and every check of `Test-Editor.py` in Release; Clang on the changed files; a player's package of the scene; on screen, a dodge into a wall stops there.

**Re-checked on 2027-01-01**, after Crowds' CR5–CR9 and LOD layers 1–3, before the joint review (`Benchmark3D.py characters`, GPU at 1,635 MHz at the end): decision 1's scene at 144.7 FPS, whole frame 5.64 / 13.97 / 14.52 ms (typical, slow frames, slowest 1%), animation on the CPU 0.41 / 0.58 / 0.73 ms, skinning on the GPU 0.37 / 0.39 / 0.44 ms, and 5,000 graphs adding 0.20 / 0.23 ms to a step: every limit still holds. The same 50 in the battle, run without the battle's frame cap, read 10.4 / 12.6 / 13.6 ms for the whole frame, with the CPU's simulation at 4.2 / 6.4 ms and animation at 2.3 / 2.9 ms; the CPU's rows read high there, because a GPU drawing as fast as it can takes the CPU's power (the battle's 75 FPS cap, `docs/CrowdsDesign.md`). At the cap they read 7.27 ms for the CPU's whole frame on slow frames, with simulation at 3.65 and animation at 1.71 ms. Section 13 brings them inside the battle's budget.

**Known limits**

- The editor has no panel for a component's values, so a joint's name is set in code or in the scene's text.
- In a crowd only the first layer shows, so a far unit's sword is drawn where its walk holds it, while its hits follow the whole graph.
- A clip cannot turn a character, and the battle does not use graphs or the sword yet.
- The sounds were not listened to; the owner's look covers them.

## 13. Heroes inside the battle (2027-01-01)

The owner's joint review (item 2) asked that decision 1 (c)'s 50 detailed characters in the middle of the 5,000-unit battle be held to the battle's CPU budget, not only recorded. `Benchmark3D.py characters` now runs that scene (`Cast-battle`) at the battle's 75 FPS cap, as the battle is measured.

**What the heroes cost.** Against the battle alone in the same view, at the cap: 0.55 ms of physics (each hero's Jolt character and its sword and shield, kinematic sensors that never sleep), 0.50 ms of the step's clips and graphs, and 0.47 ms of the animation row, most of it sampling the heroes' 150-joint graphs and posing their skins.

**What changed**, each giving the same result as before:
- The step poses a graph character's chain from the chain's samples, decoded once per clip (`SampleKept`, `GraphBinding::Kept`), as a character playing one clip already did, instead of decoding all of the clip's joints. The hand lands within 0.1 mm of where the whole pose puts it (`AnimationGraphTests`).
- Graph characters get pieces of four on the workers, first in the step's work, instead of sitting together at the end of one piece of 64.
- Before physics, the attachments step returns at once when no attachment is new and no character changed skeleton, instead of preparing every character.
- The step marks graph characters as it steps their graphs, so the plain clips no longer look each animator up again.
- Skins are posed in pieces of about 1,024 matrices, so the heroes' long palettes no longer fall to one worker.
- The crowd's search grid is built on a worker while the rest of the physics step runs, only when the game searched on the step before.

**Results**, at the cap, GPU at 1,635 MHz and 78 °C at the end (ms, typical / slow frames / slowest 1%):

| Cast-battle | Before | After | Budget |
| --- | --- | --- | --- |
| Simulation | — / 3.65 / — | 2.55 / 3.30 / 3.90 | 3.5 |
| Animation | — / 1.71 / — | 1.30 / 1.69 / 2.16 | 1.0, over |
| Transforms and render-world sync | | 1.23 / 1.61 / 1.80 | 1.0, over |
| Preparation and recording | | 0.58 / 0.76 / 1.11 | 1.5 |
| CPU, whole frame | — / 7.27 / — | 5.78 / 7.06 / 8.19 | 8.0 |
| Frame | | 14.40 / 15.11 / 15.45 | 16.6 / 20 |

With the heroes the battle now passes its own rule: two rows over, the same two as the battle without heroes (high view 1.51 and 1.82 ms, close view 1.98 and 2.01 ms, on slow frames), and the frame and both whole frames inside. Decision 1's scene (138.3 FPS; animation 0.42 / 0.64 / 0.82 ms, skinning 0.38 / 0.74 / 0.79 ms) still holds every limit. An alternating before-and-after run of the two crowd scenes, three pairs, gave the same step times within 0.05 ms; the 5,000 graphs added 0.21 / 0.30 ms before and 0.23 / 0.34 ms after, against 0.20 / 0.23 ms on a cooler laptop in the morning, so that line reads the laptop's heat (the limit is 0.3). Evidence: `out/benchmark-characters-9p_q2ib6`, `out/benchmark-battle-nan4bfia`.

**Checked:** 900 steps twice of the battle with heroes and of decision 1's scene, with every Knight a hero and with every one in the crowd, all four with identical results; the fighting battle twice over 1,800 ticks (`--repeat-check`); all 24 tests in Debug. An independent review found five problems, all fixed before the measurements above: a skeleton changed in the same step as an attachment was placed a step late; the search grid's job could hang the next step if it failed to queue, and touched its count after the step could free it; two comments; and one function past rule 7's length.

**Left as it is:** the animation row and the transforms row are over in the battle with and without heroes; they are the battle's own rows, recorded at the Crowds exit. Simulation has 0.2 ms to spare on slow frames.

## 14. Joint review (2027-01-01)

The owner held the Characters joint review on 2027-01-01, in three items:

1. **The look** (the two Knights close up, the Characters scene, today's captures): accepted ("Looks decent, i accept it").
2. **50 detailed characters inside the 5,000-unit battle**: not only recorded but held to the battle's budget ("now i understand, we need to make things better"). Built the same day (section 13).
3. **The known limits** (section 12): all four accepted for now. Each waits for the step that lifts it: the editor's value panel; far units' first layer alone, which keeps 5,000 units affordable; a clip that turns a character, and graphs and the sword in the battle, after the melee clip and weapon the owner approves to download; and the sounds, which the owner's own check covers.

