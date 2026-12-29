# Animation guide for designers

How to set up a character that walks, falls, dodges and swings a sword that hits, in one text file. The example is the Knight of the Characters scene: `Games/Samples/Content/Animation/Knight.ravenanim`, played by `Games/Samples/Source/Characters.cpp`. Its design is in [CharactersDesign.md](CharactersDesign.md).

## See it

```powershell
.\out\build\x64-release\RavenEngine\RavenEngine.exe --scene a4d1c3be-57f2-4b0e-8c69-2f9e01b7d35a
```

One Knight walks a round by itself: it stands, walks, runs, climbs the ramp, falls off its end, and dodges and swings now and then. Two practise on each other: each flinches when the other's sword touches it. You walk the fourth. Every footstep you hear comes from the graph.

| Key | What it does |
| --- | --- |
| Arrow keys | Walk |
| Right Shift, held | Run |
| F | Swing, also while walking. Whoever the sword touches flinches |
| C | Dodge the way the arrow keys point, or back without one |
| H | Take a hit |
| W A S D, right mouse button | The camera |
| F8 | Pause |
| Shift+F10 | What the graph is doing ([below](#look-inside)) |

Keep the engine running, change a number in `Knight.ravenanim` and save. The Knights carry on from where they are with the new values.

## The idea

- **Game code sets parameters**: how fast the character goes, whether it is in the air, that it swings now. It names no clips.
- **The graph chooses the clips** from those parameters: which ones, how they mix, and when one gives way to another.
- **The graph answers with events**: a foot lands, the blow falls. Game code plays the sound or deals the damage.

So a designer changes how a character moves without a programmer, and a programmer changes the rules without breaking the look.

## The file

Text, one setting on each line. `#` starts a comment. The first two lines are the header and the file's own ID, which never changes; a new file needs a new one.

### Parameters

| Line | Meaning |
| --- | --- |
| `parameter speed 0 smooth 0.12` | A number, its value at the start, and about how many seconds blends take to follow it. Without `smooth` they follow at once |
| `flag airborne` | On or off. `flag airborne on` starts on |
| `trigger attack wait 0.2` | Fired by the game for a moment. If no transition can use it yet, it waits this many seconds and then passes. Without `wait` it lasts one step |

### States

A state is what the character does now. The first state of a layer is where it starts.

| Line in a state | Meaning |
| --- | --- |
| `clip <ID> loop` | One clip, again and again. `loop` may be left out |
| `clip <ID> once speed 1.5` | One clip to its end, where it holds its last frame; here one and a half times as fast |
| `blend speed` | Several clips mixed along a parameter; the lines below it place them |
| `empty` | Nothing: the layers below show. Not in the first layer |

A clip's ID is in the `.ravenasset` file beside its model, on the line `clip "Walking_A" <ID>`. The clips must be made for the character's own rig, in the same format (FBX with FBX, glTF with glTF).

### Blends

```text
state Move
  blend speed
    0.0 clip <idle>
    1.6 clip <walk>
    4.0 clip <run>
```

At speed 1.6 only the walk shows; at 2.8 it is half walk, half run. **Place each clip at the speed it was made for**, or the feet slide.

All clips of a blend stay in step: when the walk's left foot lands, so does the run's. That works when their cycles begin on the same foot.

With two parameters, each clip has two numbers, for example forward and sideways:

```text
  blend forward side
    0 0 clip <idle>
    1 0 clip <walk forward>
    -1 0 clip <walk back>
    0 1 clip <step right>
    0 -1 clip <step left>
```

### Events

`event <name> <seconds>` tells the game when the clip on the line above it reaches that moment.

```text
state Swing
  clip <swing> once
    event blow 0.38
```

- The time is in the clip's own seconds, whatever the state's speed. `event step 0` comes as the clip starts.
- **It comes exactly once each time round**, on the same step in every run, near the camera or far away.
- In a blend, each clip has its own events, and only the clip that shows most sends them. So a character that stands makes no footsteps.
- A state that is fading out sends none: a swing cut short by a hit does not land.
- An event after its clip's end never comes, and the log says so once.

To find the moment, pause with F8 and step with F9 while Shift+F10 shows the state's time, or change the number while the engine runs until it fits.

### Movement from the clip

`clip <ID> once movement` lets the clip move the character, as far as it was made to. `movement 3` goes three times as far. On a blend it ends the `blend` line: `blend ahead side once movement 3`.

- For dodges, lunges and steps, whose feet must match the ground. Walking and running are easier to steer by the game's own speed.
- Walls and slopes stop the character as always, and so do other units. Its `MaxSpeed` does not hold the clip back.
- While the state fades in or out, the character's movement is shared between the clip and the game in the same way. When a `once` clip has ended, the game has it back.
- Height comes from physics, and turning from the game: only the way over the ground is taken from the clip.
- With a clip that stays in place, the character stands still.
- Only the first layer can move the character. It needs a `MoverComponent`.

### Transitions

`transition Move -> Fall when airborne fade 0.15`

| Part | Meaning |
| --- | --- |
| `Move -> Fall` | From one state to another. `any ->` leaves every state |
| `when airborne and speed > 0.5` | All of it must hold. Flags and triggers by name, `not airborne` for off, numbers with `>` or `<` |
| `at end` | When a `once` clip has finished. It may follow a `when` |
| `fade 0.15` | How long the change takes. Without it the change is a cut |

The first transition that can go wins, so put the special case above the general one. A state that is still fading out can be gone back to without a jump.

### Layers

A layer plays over the layers before it.

- `layer Arms mask chest` moves only the joint `chest` and everything below it: arms, hands, head. The legs keep walking.
- More `mask` lines add joints or weaken them: `mask head weight 0.5`. The last line that covers a joint decides.
- `layer Flinch additive` adds what its clip changes, counted from the clip's first frame, on top of whatever plays. Good for a hit, a breath or a lean.
- `weight 0.5` on the `layer` line shows the whole layer at half strength.

The first layer moves the whole body, so it has no mask.

## A sword in the hand

An attachment holds an object on a joint. The object is a child of the character with a `JointAttachmentComponent`, whose `Joint` is the joint's name in the model file, for example `handslot.r`. Shift+F10 draws the joints. From then on the object's own position, turn and size count from that joint instead of from the character.

- Anything can be held: a mesh, a light, a collider, or an empty entity with children of its own.
- If two joints have the same name, put the parent's name in front: `arm.r/hand`.
- A joint name the model does not have is named once in the log, and the object stays at the character's own origin, between its feet.
- To let go, remove the component; to hand the object over, give it another parent.
- The editor cannot set the joint's name yet: it has no panel for a component's values. Until then a programmer sets it in code, or writes it into the scene's text form (`RavenSceneTool dump` and `apply`, [DataModelDesign.md](DataModelDesign.md)).

**To make it hit,** give the sword a `ColliderComponent` with `Sensor` on, about as large as the blade, and an event on the frame of the blow. The game asks what the blade touches at that event and at no other time, so walking past someone with a drawn sword hurts nobody. F10 draws the blade's box.

## Try a clip in the editor

Start with `--edit` and select a character. It stands as the scene has it; nothing you play here changes the scene or its file.

| Key | What it does |
| --- | --- |
| Space | Plays the clip on the selected character, or stops |
| . and , | The next and the previous clip: those of its graph, or without a graph those in the same file as its clip |

A small panel at the top of the view names the clip, its length and the moment it is at. Clicking selects a character by the pose it is in, so a raised arm can be clicked. Playing the scene (F8) ends the preview.

## Look inside

Shift+F10 shows the three nearest characters while the game plays: each layer's state and how long it has been there, a fade and what it comes from, the parameters as the game set them, and the last events with how long ago they came. It also draws every joint, and the box that decides whether the character is drawn.

## Limits

16 parameters, 4 layers, 64 states in a layer, 8 clips in a blend, 8 events on a clip.

## When something is wrong

A mistake never plays something else silently. The log and the panel on screen name the file and the line, for example `Knight.ravenanim line 13: no parameter is called "sped"`, and the last good version keeps playing until it is repaired. A state removed while a character is in it sends that character back to the layer's first state.

If the game sets a parameter the graph does not have, one warning lists the ones it has.

## Near and far

A character near the camera shows everything above. One of a crowd, far away, shows the first layer's strongest clip without fades, so that thousands of them stay cheap. The game's rules are the same for both. `AnimatorComponent`'s `Hero` keeps a character in full detail at any distance.

## For programmers

Give the character's entity an `AnimationGraphComponent` beside its `AnimatorComponent` and set `Graph`. Then, in a fixed-step system:

```cpp
Set(graph, "speed", speed);
Set(graph, "airborne", mover.Ground == ECS::MoverGround::InAir);
if (swings)
	Fire(graph, "attack");
if (InState(graph, "Swing", 1))	// layer 1, the second
	...
for (const auto& event : context.Animation.GetEvents())
	if (event.Name == "blow")
		for (const auto hit : context.Physics.Overlap(sword, 1u << HitLayer, QuerySensors::Include))	// what the blade touches now
			...
```

The names become numbers when the game compiles, so there is no lookup by text while it plays. The graph steps after the game's systems and physics, on the same fixed step in every run, so its events reach the game's systems one step later, as contacts do. They are ordered by the characters' permanent IDs. While a clip moves a character, keep setting `DesiredVelocity` as usual: `MoverComponent`'s `ClipVelocity` and `ClipShare` take its place for that step. `AnimatorComponent::Speed` still sets how fast everything runs: 0 holds the pose.

An attached entity's place, its collider's too, is the joint's at the last fixed step, whether the character is near or in a crowd, so the rules never depend on the camera. Only what is drawn follows the smoother pose between two steps.
