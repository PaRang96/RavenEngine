# KayKit Knight and its clips

A rigged character from [KayKit - Character Pack : Adventurers](https://kaylousberg.itch.io/kaykit-adventurers) 2.0 by Kay Lousberg (www.kaylousberg.com), released under [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) (no conditions; the pack's `License.txt` says credit is optional). Downloaded on 2026-12-20 from itch.io as the free tier, `KayKit_Adventurers_2.0_FREE.zip` (13,024,345 bytes, SHA-256 `abe48f4763fba0896bab486ee9e6d08ca6b5b3884b9601f235c8847ae94dc479`), for skeletal animation's real test character (owner approval, docs/SkeletalAnimationDesign.md, AN-F). Unmodified.

The Knight is the same character in both formats: a binary FBX 7400 and a glTF binary with its texture embedded, both exported from Blender. Its skeleton, Rig_Medium, has 23 joints, or 24 with the armature node; every vertex has at most 4 weights. Neither file has clips: the pack keeps them in separate files on the same rig, two of which are added here, from the same download, for the runtime's clip binding (docs/SkeletalAnimationDesign.md, A2). Each holds the rig with a mannequin mesh and its clips: `Rig_Medium_General` 15 (idles, hits, deaths, spawns, interactions) and `Rig_Medium_MovementBasic` 11 (walks, runs, jumps, a T-pose). A clip plays on the Knight of its own format: FBX and glTF turn the rig's root differently, by 90°, and the binding refuses the other format's clips. The FBX names its texture by the artist's own path, so the Physics scene gives it the glTF's material.

| File | From the pack | Bytes | SHA-256 |
| --- | --- | --- | --- |
| `Knight.fbx` | `Characters/fbx/Knight.fbx` | 486,428 | `e293bb352e62ddaa9ef79734026a9a86ddee71c2bca93f99b2c449afccdf62ab` |
| `Knight.glb` | `Characters/gltf/Knight.glb` | 341,688 | `e484370733824a0740683e7f6040aae0d20e5efd4107dde1175d6a2ad7e2f199` |
| `Rig_Medium_General.fbx` | `Animations/fbx/Rig_Medium/Rig_Medium_General.fbx` | 2,382,700 | `0a3420d6cbbf00694e625d84e55c2afbf0a7284c4280c46642f62f066dbd3950` |
| `Rig_Medium_MovementBasic.fbx` | `Animations/fbx/Rig_Medium/Rig_Medium_MovementBasic.fbx` | 1,821,068 | `6b0339d304a07d87ac0a02028d1822078e581924eddf9c7c7f2049132ad89ec4` |
| `Rig_Medium_General.glb` | `Animations/gltf/Rig_Medium/Rig_Medium_General.glb` | 828,240 | `5f725c0f745f36078c7238968cd5c04843cbc6260689eb6e7f5e2bbd7ffdd7ad` |
| `Rig_Medium_MovementBasic.glb` | `Animations/gltf/Rig_Medium/Rig_Medium_MovementBasic.glb` | 689,624 | `11422afd50abf7e8c92ea107e2e0bc94abd38023d6d15f55ad580347efbfa29e` |

`Knight.materials` and `Knight.images` are written by importing `Knight.glb` (`RavenSceneTool <Content> import-model Meshes/KayKit/Knight.glb`), and each clip file's `.materials` (the mannequin's one material) by importing it the same way.
