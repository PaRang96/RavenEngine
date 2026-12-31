# Physics

Raven simulates collision and rigid bodies with [Jolt Physics](../ThirdParty/JoltPhysics/README.md), inside the engine. The decision, its rules and its measurements are in [GameServicesDesign.md, FD-32](GameServicesDesign.md#fd-32--collision-and-physics). This page describes what a game uses, and how the engine keeps Jolt in step with the components.

## What a game uses

**Components** (`Raven/Components/PhysicsComponents.hpp`, engine components registered with every scene):

| Component | Fields | Notes |
| --- | --- | --- |
| `ColliderComponent` | `Shape` (Box, Sphere, Capsule), `Size`, `Offset`, `Sensor`, `Layer` | Without a rigid body, the collider is static. Box `Size` is the half extent per axis, sphere `Size.X` is the radius, and a capsule lies along local Z with radius `Size.X` and half length `Size.Z`. `Layer` is below 16. |
| `RigidBodyComponent` | `Motion` (Static, Kinematic, Dynamic), `Mass`, `Friction`, `Restitution`, `LinearVelocity`, `AngularVelocity`, `Continuous` | Dynamic bodies are moved by the simulation. Kinematic bodies are moved by game code through their transform and push dynamic bodies. `Continuous` turns on swept collision for fast bodies. |

**Rules:**
- **Scale:** sizes and offsets are multiplied by the entity's world scale. A sphere needs a uniform scale, and a capsule equal X and Y scale. The sample cube mesh is 1 m per side and the sphere 1 m across, so the default sizes match them at any scale.
- **Placement:**
  - A dynamic body must be a scene root.
  - Static and kinematic colliders may be children. They follow their cached world transform, which is one frame behind within the fixed steps.
  - The world is Z-up, with gravity (0, 0, −9.81).
- **Invalid values:** an invalid collider (a non-finite value, a size or mass of zero or less, a bad layer, an unsupported scale, a dynamic child) is logged once with the entity name and the reason. The entity is left out until its components change to valid values.
- **Edits:** the engine writes dynamic bodies' `Position`, `Rotation` and both velocities after every fixed step. Game code may write them too:
  - a changed transform teleports the body;
  - a changed velocity sets it;
  - a changed size, scale, offset or mass rebuilds only that body's shape;
  - a changed motion type or sensor flag rebuilds the body.
  - a kinematic body moves when game code changes its transform, and stops when the transform stops changing. Writing the same transform again (a mutable view, or interpolation's restore) also stops it; it never drifts (review amendment, 2026-11-26, AA2-GP-01).
- **Friction:** a collider without a `RigidBodyComponent` uses the component's defaults: friction 0.5, restitution 0. Adding or removing the component at run time updates the body to match (planning decision 12, 2026-11-26; Jolt's own default of 0.2 is never used).
- **Interpolation:** dynamic and kinematic bodies are drawn with render interpolation without the `InterpolateComponent` tag ([FD-34](GameServicesDesign.md#fd-34--smaller-services)).

**Queries and contacts** (`Raven/Physics/PhysicsQueries.hpp`, `SystemContext::Physics`):
- **Queries:**
  - `CastRay` and `CastShape` return the closest hit: entity, point, normal and distance.
  - `Overlap` returns the entities whose colliders overlap a shape, ordered by persistent ID. Each result stays valid until the calling system returns, also after further queries.
  - `Overlap` also takes an entity in place of a shape: what the entity's own collider touches where it is now, without the entity itself. A sword asks this at the moment of its blow ([AnimationGuide.md](AnimationGuide.md#a-sword-in-the-hand)).
  - Each takes a layer mask. Queries skip sensors; an overlap finds them too with `QuerySensors::Include`, for a trigger volume or a hit shape that must push nobody.
  - Queries see the world after the latest fixed step; edits made since then reach it at the next step.
- **Contact events:**
  - `GetContacts()` returns, during a fixed step, the contacts that began or ended in the previous physics step. The list is ordered by entity pair, and A is the entity with the smaller persistent ID.
  - Begin events carry the point, the normal from A toward B, and whether a sensor took part.
  - A body falling asleep does not end its contacts.
  - A despawned entity's contacts end at the next step.
  - The list is empty in the Control and Update phases.

Physics changes made in fixed-step systems take effect in the same step: each fixed step runs the game's systems, applies their deferred commands, then syncs, simulates and writes back.

## Developer keys

These are actions of the `Engine.Developer` context ([InputProcessing.md](InputProcessing.md#input-mapping-contexts-bindings-and-key-listening-m6c-step-c1-2026-11-25)):

| Key | Action |
| --- | --- |
| F10 | Collider view: each shape by its outline (a box's edges, a sphere's three circles, a capsule's two rings, four sides and rounded ends; static grey, kinematic green, sensor yellow, dynamic orange, sleeping red) and the contact manifolds of the latest step. Lines are depth-tested against the scene. |
| F9 | While paused with F8: run one fixed step (game systems, then physics). |
| Shift+F8 | Restart play: reload the scene from its file and resume. |

The frame trace (`RAVEN_FRAME_TRACE`) records `physics_ns` (the frame's physics steps), `physics_bodies`, `physics_active` and `physics_contacts`.

## Project limits

Jolt's capacities are fixed when the host starts. The project file sets them with `physics-limits <bodies> <body pairs> <contact constraints>`, each from 16 to 4194304. The defaults are 65536, 65536 and 10240 ([SceneWorkflow.md](SceneWorkflow.md#project-data-and-asset-identity)). Reaching the body limit is logged once, and further colliders are left out. Running out of body pairs or contact constraints during a step is logged as a warning, because Jolt then ignores some contacts.

## How the engine keeps Jolt in step

`PhysicsWorld` (`Private/Physics/`) is host-owned, outlives game module replacement, and is the only code that includes Jolt. It follows the render world's pattern:
- **Lifecycle:** it subscribes to the lifecycle journal of the collider, rigid body and transform components to learn which entities gained or lost a body. It reads change ticks to find edited ones.
- **Batched adds:** new bodies are created in persistent-ID order and added in batches (one for static bodies, one for moving ones), so two runs build the same broad phase.
- **Its own write-back:** after writing back, it closes the change tick, so its own writes are never read as game edits; the render world still sees them. An edit is a teleport only when the value differs from what physics last applied or wrote. Rewriting the same value, as render interpolation's restore does, changes nothing.
- **Sensors:** a static sensor is a kinematic body inside Jolt that never sleeps, so it still reports static and sleeping bodies.
- **Contacts:**
  - They are recorded from Jolt's worker threads, then sorted by persistent entity pair after the step.
  - Jolt reports a contact as removed when a body falls asleep. Such pairs stay touching until both bodies are awake and their bounds have separated.
- **Failures:** Jolt's asserts (Debug) and trace output go to the engine log. A Jolt library built with different settings than RavenCore is caught at startup.
- **Threads:** the job system uses up to eight worker threads (hardware threads minus one).
- **New scene:** a new scene (F3, F4, Shift+F8 or a scene reload) rebuilds the world from the components. Jolt's world itself is rebuilt too, so body IDs, broad-phase trees and contact caches start fresh and a restarted scene simulates exactly like a first start (determinism level 1, checked by `DeterminismCheck`).

## Movers

`MoverComponent` (`Raven/Components/PhysicsComponents.hpp`) moves an entity as an upright capsule (FD-47). The capsule is centered on the entity: `Radius`, plus `HalfHeight` for half the length of its straight part along Z.

**What each side writes:**
- **The game, in fixed steps:** `DesiredVelocity`, `MaxSpeed`, `GravityScale`, the capsule, `MaxSlope` and `Layer`.
- **The engine, after each step:** the entity's position, `Velocity`, `Ground` (OnGround, OnSteepGround, NotSupported, InAir) and `GroundNormal`. Rotation stays with the game.

**Steering:**
- **With gravity:**
  - X and Y steer, limited to `MaxSpeed`.
  - A positive `DesiredVelocity.Z` jumps when the mover stands on walkable ground.
  - On walkable ground the mover follows the ground's velocity, so it rides moving platforms.
- **The animation graph, for one step:** `ClipVelocity` and `ClipShare`, when a clip moves the character ([AnimationGuide.md](AnimationGuide.md#movement-from-the-clip)). They take the place of the game's X and Y by that share, and `MaxSpeed` does not limit them.
- **Without gravity** (`GravityScale` 0): all three axes steer.
- **What Jolt handles:** sliding along walls, walking up slopes up to `MaxSlope`, stepping up 0.4 m, sticking to the floor when walking down, and pushing dynamic bodies.
- **Game edits:** writing the transform teleports the mover; writing `Velocity` sets its momentum (a knockback, for example).

**Rules:**
- **Placement:** a mover must be a scene root and cannot also have a `ColliderComponent` or `RigidBodyComponent`. Such an entity is logged and left out until fixed.
- **Interpolation:** movers are drawn with render interpolation without the tag.

**Backend:**
- **Characters:** each mover is a Jolt virtual character, updated in persistent-ID order right before the simulation step.
- **Inner body:** an inner kinematic body on `Layer` lets queries, sensors and contact events see it, and the collider view draws it in green.
- **Movers blocking movers:** a grid of nearby characters handles this, and only this: a mover's queries skip every other mover's inner body, so each pair is solved once. Jolt's own checker compares every pair, which made 500 movers cost 22 ms a step.

### Crowds

`Backend` = `Crowd` moves hundreds to thousands of units (`Private/Physics/CrowdMovers.*`; design and numbers in [CrowdsDesign.md](CrowdsDesign.md), section 9). The components are the same, so a game switches a unit with one setting. What differs:

- **No Jolt body.** Units stand on a grid of walkable ground (`WalkGrid`) made from the scene's static colliders, in cells of 0.5 m or wider. Rays, sensors, contacts and dynamic bodies do not meet them. Crowd units make way for characters; a character walks as if they were not there.
- **Ground:** steps up to 0.4 m and slopes up to 0.87 rad for every unit; `MaxSlope` is not read. One floor over another is not supported: a cell has one height.
- **No jumps.** `DesiredVelocity.Z` is not read; a unit beyond the ground's edge falls.

`Origin` = `Feet` puts the entity at the capsule's lowest point, where most models have theirs. Both backends honour it.

**Sending units somewhere:** `MoverGoalComponent { Goal, Offset, Active }`. Units of one group share one `Goal` and have their own `Offset`; they share one path search around obstacles, whatever their number. While `Active`, it takes the place of `DesiredVelocity`. With `KeepsApart`, units wait behind their own side instead of squeezing through it, as ranks do; leave it off for groups that must pass through each other or a narrow gap, or they jam. A unit within 2 m of its place makes way for its own side's units with further to walk ([CrowdsDesign.md, section 20](CrowdsDesign.md#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29)). The engine writes `Arrived` and `Remaining` (`NoWay` when there is none). At most 64 different goals at once have paths; units beyond them walk straight, and the log says so.

**Finding units:** `SystemContext::Physics` answers many questions in one call, on the workers: `FindNearestUnits` and `FindUnitsInRange`; `GetGroundHeight` reads the grid, and `GetGroundRegion` says which joined patch of it a place is on: units walk between places of one patch, never onto another, such as a rock's top. Give each army its own `Layer`, and a search's `Layers` finds only enemies.

**Repeatable:** units are handled in persistent-ID order and a worker writes only its own unit, so the result does not depend on the threads. Game rules must do their part: a view's order is not the same on every run, so sort by persistent ID whatever changes the result (`Games/Samples/Source/BattleUnits.cpp` sorts its blows, and its orders match units to places in that order). The Battle with formations repeats exactly over 3,600 steps (`scripts/Benchmark3D.py battle --repeat-check`, [CrowdsDesign.md, section 20](CrowdsDesign.md#20-the-exit-check-at-a-frame-rate-cap-2026-12-28-and-29)).

## Picking

Presses and releases of the left and right mouse buttons are picked on Jolt (FD-34) by a `PickWorld` (`Private/Physics/PickWorld.*`), owned by the host next to the physics world. Hits reach game systems as `SystemContext::Picks`, in order, each with its button, whether it is a release, and its pixel in the view; a game tells a click from a drag by how far a press and its release are apart, and reads the view they were picked in from `GameServices::GetPresentedView` ([CrowdsDesign.md, section 19](CrowdsDesign.md#19-the-budget-rule-the-balance-row-and-formations-2026-12-28)). A press or release that hits nothing brings no pick.
- **Separate system:** it is a separate Jolt system that is only queried, never simulated, so renderables never use the simulation's body limit or appear in physics queries.
- **One body per renderable:** every entity with a `StaticMeshComponent` and a world transform has a static body.
- **Crowd units** have none: the ray is tested against their capsules, and a hit names the unit itself, not its mesh child.
- **The place:** `PickHit::Point` is where the ray met the surface.
- **Shared mesh shapes:**
  - Each mesh asset has one exact triangle shape, built from the renderer's CPU copy of the mesh and shared by every entity that draws it.
  - A non-unit or mirrored scale wraps it per entity.
  - A reloaded mesh rebuilds its shape, and a shape no entity uses is released.
- **Matches the frame:**
  - Bodies are brought up to date only when a pick runs, from the world transforms of the frame being drawn.
  - Interpolated entities are picked where the latest fixed step put them: since the GPU blends them between their last two steps ([CrowdsDesign.md, section 18](CrowdsDesign.md#18-blending-on-the-gpu-held-gear-from-its-character-and-parallel-game-systems-2026-12-28)), what is drawn can be up to one step behind, a few centimetres for a walking unit. Crowd units are tested against their capsules at the same place.
  - Both triangle faces count.
  - Only meshes the scene already leases can be hit; picking never loads an asset.
- **Capacity:** it starts at 1024 bodies and grows by rebuilding when the scene has more renderables.
- **Log:** the log line for each pick reports its sync and query time.

## Sample

The Samples game's **Physics** scene (`Levels/Physics.ravenscene`, generated by `SamplesTool create-physics`) has a floor with walls, a ramp, a 15-crate pyramid, six bouncing spheres and three walkers. The walkers are movers that the game's fixed-step `Patrol` system steers around circles. Run it with `RavenEngine.exe --scene e28e2f44-752b-4474-9ce4-0677d5177af2`, or press F4 from Collection.

## Not covered yet

- **Constraints:** joints and constraints are not exposed.
- **Editor picking:** lights and cameras have no pick shapes yet; they come with the first editor that picks them.
- **First pick in a large scene:** it builds every pick body (32 ms at 50k renderables in Release). Later picks only update what changed.
- **Collision layers:** layers do not filter collisions between each other yet; all layers collide, and masks apply to queries only.
- **Other platforms:** macOS and Linux compile the same code but are not verified.
