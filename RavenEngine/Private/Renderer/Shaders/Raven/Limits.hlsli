// Engine limits and pinned values that C++ and HLSL share (docs/CodingRules.md, rule 1). C++ includes this file
// too (Renderer/Vulkan/VulkanFrameData.hpp and others), so it holds only #defines of plain numbers that both
// languages read alike. These are the engine's internal limits, not a contract for game shaders.
#ifndef RAVEN_LIMITS_HLSLI
#define RAVEN_LIMITS_HLSLI

// The local lights' clusters (docs/VisualQualityDesign.md, V6): tiles across and down the view, depth slices into
// it, and the most lights and decals (V8) one cluster lists.
#define RAVEN_CLUSTER_TILES_X 16
#define RAVEN_CLUSTER_TILES_Y 9
#define RAVEN_CLUSTER_SLICES 24
#define RAVEN_CLUSTER_MAX_LIGHTS 64
#define RAVEN_CLUSTER_MAX_DECALS 32

// Bloom's chain (docs/VisualQualityDesign.md, V8, T11): at most this many levels, from half the scene's render size down to
// 1/64, each half the one before; the quality tier draws this many or fewer (V10). The glow is the mean of the levels
// drawn, so it keeps the light it spreads.
#define RAVEN_BLOOM_LEVELS 6

// Outlines (docs/VisualQualityDesign.md, V8). An object record's outline word holds the display color's sRGB bytes in
// bits 0-23 (red lowest), the width in pixels less one from bit 24, ALWAYS when it shows through what stands in front,
// and PRESENT, so a black one-pixel outline is not zero.
#define RAVEN_OUTLINE_MAX_WIDTH 8
#define RAVEN_OUTLINE_WIDTH_SHIFT 24
#define RAVEN_OUTLINE_ALWAYS 0x08000000
#define RAVEN_OUTLINE_PRESENT 0x10000000
// The view index the outline pass pushes to the vertex program: the camera without its jitter. It is past every
// local shadow tile's index.
#define RAVEN_OUTLINE_VIEW 65535
// The LOD view's (docs/CrowdsDesign.md, CR2): the camera, with each object's LOD in place of its base color's texture,
// or RAVEN_NO_LODS for a mesh that has only itself.
#define RAVEN_LOD_VIEW 65534
#define RAVEN_NO_LODS 255
// The edge pass's tile, in pixels square (OutlineEdges.comp.hlsl, V10): one group each, loaded into group-shared memory
// with a border of RAVEN_OUTLINE_MAX_WIDTH. At 16 a group of 256 threads loads a 32 x 32 span, four texels per pixel;
// at 8 it would load 24 x 24 for 64 pixels, nine per pixel.
#define RAVEN_OUTLINE_TILE 16

// The versions of a mesh the GPU picks from by size on screen, the full one included (docs/CrowdsDesign.md, CR2). A
// mesh record holds the others' errors in a float4.
#define RAVEN_MESH_LODS 5

// What a culling view draws (Cull.comp.hlsl): the camera skips meshes that only cast shadows; a shadow view skips
// those that cast none; the outline view keeps only outlined meshes the camera would draw; the voxel copy skips what
// the camera skips and those kept out of it.
#define RAVEN_CULL_CAMERA 0
#define RAVEN_CULL_SHADOW 1
#define RAVEN_CULL_OUTLINE 2
#define RAVEN_CULL_VOXELS 3

// The camera's culling phases with occlusion culling (docs/CrowdsDesign.md, section 21): none; the early list, what the
// camera drew in the previous frame; the late list, the rest of the frustum that the depth pyramid does not hide.
#define RAVEN_OCCLUSION_OFF 0
#define RAVEN_OCCLUSION_EARLY 1
#define RAVEN_OCCLUSION_LATE 2
// The depth pyramid's levels, the first half the depth's size, and those one dispatch builds (DepthPyramid.comp.hlsl):
// 16 x 16 threads reduce a tile of 32 x 32 texels five times.
#define RAVEN_PYRAMID_LEVELS 10
#define RAVEN_PYRAMID_LEVELS_PER_DISPATCH 5
#define RAVEN_PYRAMID_GROUP 16

// LocalLightComponent's shapes, pinned to ECS::LocalLightShape.
#define RAVEN_LIGHT_POINT 0
#define RAVEN_LIGHT_SPHERE 1
#define RAVEN_LIGHT_SPOT 2
#define RAVEN_LIGHT_RECT 3

// Ambient occlusion's noise tile (docs/VisualQualityDesign.md, V7): the trace takes its slice and step offsets from the
// texel's place in a tile this many texels on a side, and the blur averages a window of the same size, which holds every
// place in the tile once. Odd, so the window has a centre; HLSL only.
#define RAVEN_AMBIENT_TILE 5

// Texels along each side of a local light's shadow tile (V6b).
#define RAVEN_LOCAL_SHADOW_TILE 512
// Frame view indices from here on draw a local light's shadow tile: the index less this one (V6b).
#define RAVEN_FIRST_LOCAL_SHADOW_VIEW 5

// The shadow filter (RavenShadowFilter) reads texels up to this many from the receiver's position, rounded up: its
// 3 x 3 bilinear tent spans 1.5 texels each way.
#define RAVEN_SHADOW_FILTER_REACH 2
// The hard filter (RavenShadowFilterHard), one bilinear lookup that low quality uses for local lights (V10), reads
// texels up to this many away. The margins below are sized for the wider filter, so they hold for both.
#define RAVEN_SHADOW_HARD_FILTER_REACH 1
// A receiver moves along its normal by this many shadow texels, and by as many more again at grazing light, so a
// surface does not shadow itself.
#define RAVEN_SHADOW_NORMAL_OFFSET 1.5
#define RAVEN_SHADOW_GRAZING_OFFSET 1.5
// Shadow texels a cascade's caster volume reaches past its slice: at least the largest normal offset plus the
// filter's reach, so every caster a filtered receiver can see is drawn.
#define RAVEN_SHADOW_CASTER_MARGIN 5
// Texels a local light's shadow view reaches past what it must cover, at least the filter's reach, so the filter
// near a tile's edge never reads the neighbouring tile.
#define RAVEN_LOCAL_SHADOW_TILE_MARGIN 4

// Automatic exposure's luminance histogram (V5): bins over log2 luminance in cd/m² from the minimum across the
// range, sampling one pixel in each block of this many texels across.
#define RAVEN_EXPOSURE_BINS 128
#define RAVEN_EXPOSURE_MIN_LOG -10.0
#define RAVEN_EXPOSURE_LOG_RANGE 30.0
#define RAVEN_EXPOSURE_SAMPLE_STRIDE 4

// CameraToneMapper's curves, pinned to ECS::CameraToneMapper.
#define RAVEN_TONE_MAPPER_AGX 0
#define RAVEN_TONE_MAPPER_NEUTRAL 1
#define RAVEN_TONE_MAPPER_ACES 2

// How the output pass shows the scene image (docs/VisualQualityDesign.md, V10, T14): through the camera's look, as the
// values it holds (ambient occlusion, roughness and metallic views), or as overdraw counts on a color scale.
#define RAVEN_SHOW_LOOK 0
#define RAVEN_SHOW_VALUES 1
#define RAVEN_SHOW_OVERDRAW 2

// The voxel copy (docs/GlobalIlluminationDesign.md, T4, G1): a clipmap of levels around the camera, each this many
// voxels along every side, the finest this many metres across and each level twice the one before. A level's corner
// moves in steps of RAVEN_VOXEL_STEP voxels, so it stays put while the camera moves within one step. The set
// (RAVEN_VOXEL_SET) binds each level's colour with coverage in alpha, then each level's emitted light, then each level's
// blocks, as storage images. A block word stands for RAVEN_VOXEL_BLOCK³ voxels, non-zero where any of them is covered,
// so a walk crosses empty space a block at a time (G7); fills cover whole blocks, which the level's steps keep aligned.
#define RAVEN_VOXEL_LEVELS 4
#define RAVEN_VOXEL_RESOLUTION 64
#define RAVEN_VOXEL_SIZE 0.25
#define RAVEN_VOXEL_STEP 8
#define RAVEN_VOXEL_SET 3
#define RAVEN_VOXEL_ALBEDO 0
#define RAVEN_VOXEL_EMISSION 4
#define RAVEN_VOXEL_BLOCKS 8
#define RAVEN_VOXEL_BLOCK 4
#define RAVEN_VOXEL_BLOCK_SHIFT 2
// Metres a ray through the copy may go: past every level, so a walk ends where the copy does. A ray that went this far
// saw the sky.
#define RAVEN_VOXEL_TRACE_LIMIT 1.0e4

// Glossy reflections (docs/GlobalIlluminationDesign.md, G5) give way to the probes' light from this roughness, fully at
// the second, from which surfaces need no traced reflection.
#define RAVEN_REFLECTION_ROUGH_START 0.4
#define RAVEN_REFLECTION_ROUGH_END 0.8

// The probe grids (docs/GlobalIlluminationDesign.md, T1, T2, G2): RAVEN_PROBE_CASCADES grids of RAVEN_PROBE_GRID_X x
// _Y x _Z probes around the camera (Z up), the finest RAVEN_PROBE_SPACING metres apart and each cascade
// RAVEN_PROBE_CASCADE_SCALE times the one before. Each probe keeps its light as an octahedral map of RAVEN_PROBE_IRRADIANCE
// texels along each side and its distances as one of RAVEN_PROBE_DISTANCE, each with a border of one texel, in two
// atlases: a row of probe tiles per Y, X and Z across, cascades one below another. An update traces RAVEN_PROBE_RAYS
// rays from each of at most RAVEN_PROBE_MAX_UPDATES probes a frame. The update passes bind the rays and both atlases'
// storage at RAVEN_PROBE_SET, and each probe's state word (RavenProbeState), which the CPU writes each frame and the probe
// views read too; then the probes' placements as the blend writes them (one texel per probe tile, which shading reads
// through the bindless array), and where each probe's next update traces from (GI-G steps 1 and 2). The grid's sides are
// powers of two: the shaders wrap cells into slots by masks.
#define RAVEN_PROBE_CASCADES 3
#define RAVEN_PROBE_GRID_X 16
#define RAVEN_PROBE_GRID_Y 16
#define RAVEN_PROBE_GRID_Z 8
#define RAVEN_PROBE_SPACING 1.0
#define RAVEN_PROBE_CASCADE_SCALE 4
#define RAVEN_PROBE_IRRADIANCE 8
#define RAVEN_PROBE_DISTANCE 16
#define RAVEN_PROBE_RAYS 64
#define RAVEN_PROBE_MAX_UPDATES 512
#define RAVEN_PROBE_SET 2
#define RAVEN_PROBE_RAY_BINDING 0
#define RAVEN_PROBE_IRRADIANCE_BINDING 1
#define RAVEN_PROBE_DISTANCE_BINDING 2
#define RAVEN_PROBE_STATE_BINDING 3
#define RAVEN_PROBE_PLACEMENT_BINDING 4
#define RAVEN_PROBE_MOVE_BINDING 5
// The share of a probe's previous light and distances an update keeps once it has settled. After a change resets a
// probe (G6), its updates average what they trace instead, n of them keeping n / (n + 1), until that share reaches this.
#define RAVEN_PROBE_HYSTERESIS 0.9
// The blend pass's group: one probe's distance texels.
#define RAVEN_PROBE_BLEND_GROUP 256

// The texels each screen probe of GI's gather keeps in a row of the probes' image (docs/GlobalIlluminationDesign.md,
// GI-G step 6, ScreenProbes.hlsli).
#define RAVEN_SCREEN_PROBE_TEXELS 4
// The candidate pixels across and down each screen probe's tile, and its rays, one in each cell of the same split of
// the hemisphere (ScreenProbes.hlsli, ScreenProbes.comp.hlsl). RendererConfig::ScreenProbeTileStep is a multiple of both.
#define RAVEN_SCREEN_PROBE_COLUMNS 8
#define RAVEN_SCREEN_PROBE_ROWS 4
// The low bits of the trace's ranking word that hold a candidate's cell (ScreenProbes.comp.hlsl): every cell fits them.
#define RAVEN_SCREEN_PROBE_CELL_BITS 8

// Material record flag bits (GpuMaterialLit, GpuMaterialCutout in Renderer/RenderWorldState.hpp).
#define RAVEN_MATERIAL_LIT 1
#define RAVEN_MATERIAL_CUTOUT 2

// Object record flag bits (GpuObjectHidden, GpuObjectNonFinite, GpuObjectNoShadow, GpuObjectShadowOnly,
// GpuObjectSkinned, GpuObjectNoBounce).
#define RAVEN_OBJECT_HIDDEN 1
#define RAVEN_OBJECT_NON_FINITE 2
#define RAVEN_OBJECT_NO_SHADOW 4
#define RAVEN_OBJECT_SHADOW_ONLY 8
#define RAVEN_OBJECT_SKINNED 32
#define RAVEN_OBJECT_NO_BOUNCE 64
// A placement (GpuScene.hlsli) of a sprite, whose record keeps its texture rectangle where a mesh's normal matrix goes
// (docs/CrowdsDesign.md, section 18).
#define RAVEN_PLACEMENT_SPRITE 1
// What Scatter.comp.hlsl writes: object records or placements.
#define RAVEN_SCATTER_OBJECTS 0
#define RAVEN_SCATTER_PLACEMENTS 1
// In a mesh entry's Skin (GpuScene.hlsli): the skin is one its objects share (docs/CrowdsDesign.md, CR3).
#define RAVEN_SHARED_SKIN 0x80000000u
// A skinned mesh's Flags (Skinning.comp.hlsl): its copy holds nothing yet, and it is a shared skin, whose earlier positions
// nobody reads.
#define RAVEN_SKINNING_FIRST 1
#define RAVEN_SKINNING_SHARED 2

// Byte offsets within a vertex of the mesh pool (ColorVertex), for the skinning program (Skinning.comp.hlsl).
#define RAVEN_VERTEX_STRIDE 60
#define RAVEN_VERTEX_POSITION 0
#define RAVEN_VERTEX_NORMAL 24
#define RAVEN_VERTEX_TANGENT 44
// Bytes of a skinned vertex (SkinnedVertex.hlsli).
#define RAVEN_SKINNED_STRIDE 20
// The skinning program's groups: vertices in each, and how many the dispatch has across, the rest of them down, since
// a device may take no more than 65,535 along one axis.
#define RAVEN_SKINNING_GROUP 64
#define RAVEN_SKINNING_ACROSS 256

#endif
