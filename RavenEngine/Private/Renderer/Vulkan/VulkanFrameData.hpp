#pragma once

#include "Raven/Math/Transform.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>

namespace Raven
{

	// Camera, lighting and time written once per frame, read by the lit vertex and fragment shaders at set 1
	// (docs/RendererDesign.md, R4). Matrices are column-major, matching float4[4] columns in HLSL.
	struct FrameUniformData
	{
		Mat4 ViewProjection;
		Mat4 View;
		Vec4 CameraPosition;
		// The sun's travel direction (docs/VisualQualityDesign.md, V-D).
		Vec4 SunDirection;
		// RGB: the sun's illuminance in lux times its color; W: the illuminance in lux.
		Vec4 SunIlluminance;
		// RGB: the sky's luminance in cd/m² times its color.
		Vec4 SkyLuminance;
		// X: the factor from cd/m² to exposed values (ExposureFromEv100); Y: the camera's EV100.
		Vec4 Exposure;
		// X: seconds since the renderer started; Y: seconds since the previous frame (B0 contract 1).
		Vec4 Time;
		// The sun's shadow cascades (docs/VisualQualityDesign.md, T8): world to each cascade's clip space.
		Mat4 ShadowViewProjection[4];
		// View depth in metres where each cascade ends.
		Vec4 ShadowEnds;
		// View depth where each cascade starts fading into the next one, or out for the last.
		Vec4 ShadowBlendStarts;
		// Metres covered by one shadow texel in each cascade.
		Vec4 ShadowTexels;
		// X: the shadow atlas's bindless element and Y the cascade count, both as bits; Z: one over the
		// atlas's size in texels; W: the cascade's share of the atlas along each side.
		Vec4 Shadow;
		// X: the debug view as bits (VulkanFrameDebugView).
		Vec4 Debug;
		// The previous frame's view-projection without jitter, for temporal anti-aliasing's motion vectors
		// (docs/VisualQualityDesign.md, V-C) and GI's reuse of the previous frame; this frame's after a camera cut.
		Mat4 PreviousViewProjection;
		// X, Y: this frame's sub-pixel jitter in clip space, which ViewProjection includes; Z, W: one over the
		// render size in pixels.
		Vec4 Jitter;
		// The sky's light (docs/VisualQualityDesign.md, V4), as bits: X the reflection map's bindless element,
		// Y the diffuse map's, Z the split-sum table's, W the reflection map's level count. X zero: the sky
		// lights every surface evenly with SkyLuminance.
		Vec4 Environment;
		// The local lights' clusters (docs/VisualQualityDesign.md, V6): X, Y the scale and bias that turn log2 of view
		// depth into a depth slice; Z, W a tile's size in pixels.
		Vec4 Clusters;
		// The projection's X and Y scales (rows 0 and 1, columns 0 and 1), and the clusters' near and far depth.
		Vec4 ClusterProjection;
		// X: the local light count, Y: 1 for a perspective camera, Z: the decal count, W: 1 for the soft local shadow
		// filter and 0 for the hard one (V10), all as bits.
		Vec4 LocalLights;
		// The local lights' shadow atlas (docs/VisualQualityDesign.md, V6b): X its bindless element as bits, Y its
		// tiles per row as bits, Z and W one over its width and height in texels.
		Vec4 LocalShadows;
		// Ambient occlusion (docs/VisualQualityDesign.md, V7): X the blurred image's bindless element as bits, 0 for
		// none; Y how many output pixels one of its texels covers along each side (V10); Z, W its width and height in
		// texels.
		Vec4 AmbientOcclusion;
		// Height fog (V7): X the extinction at the base height in 1/m, 0 for no fog; Y how fast it thins with height,
		// in 1/m; Z the base height in metres; W the sun's forward scattering (Henyey-Greenstein g).
		Vec4 Fog;
		// RGB: the fog's albedo, the share of light it scatters rather than absorbs, per channel.
		Vec4 FogColor;
		// Outlines (docs/VisualQualityDesign.md, V8): X the scene depth's bindless element as bits, for passes after the
		// scene; Z, W the projection's (2, 2) and (2, 3), which turn a depth into metres from the camera.
		Vec4 Outline;
		// The game's screen mask (V8): X its grid's bindless element as bits, 0 for none; Y a hidden place's brightness
		// and Z its saturation.
		Vec4 Mask;
		// The mask's rectangle: X, Y its lowest corner in world metres; Z, W one over its size.
		Vec4 MaskArea;
		// The voxel copy (docs/GlobalIlluminationDesign.md, T4, G1): each level's lowest corner in world metres and its
		// voxel size in W, 0 for a level not filled yet or a frame without the copy.
		Vec4 VoxelLevels[RAVEN_VOXEL_LEVELS];
		// The probe grids (T1, G2): each cascade's lowest probe's world position and the spacing in W, 0 for a cascade
		// the frame does not keep.
		Vec4 ProbeCascades[RAVEN_PROBE_CASCADES];
		// X, Y: the light and distance atlases' bindless elements as bits, 0 without probes; Z: how many local lights
		// the probes' rays see (G4), as bits; W: the probes' light on the view's surfaces, the reduced image's bindless
		// element as bits (G3, ProbeLight.comp.hlsl), 0 where the scene pass lights from the sky alone.
		Vec4 Probes;
		// Glossy reflections (G5, Reflections.comp.hlsl): X the reduced image's bindless element as bits, 0 where the scene
		// pass reflects the sky alone.
		Vec4 Reflections;
		// The probes' placements (GI-G steps 1 and 2): X the placement image's bindless element as bits, 0 without probes.
		Vec4 ProbePlacements;
	};

	// The local light grid (docs/VisualQualityDesign.md, V6): tiles across and down the view, depth slices into it,
	// and the most lights one cluster lists.
	inline constexpr std::uint32_t ClusterTilesX = RAVEN_CLUSTER_TILES_X;
	inline constexpr std::uint32_t ClusterTilesY = RAVEN_CLUSTER_TILES_Y;
	inline constexpr std::uint32_t ClusterSlices = RAVEN_CLUSTER_SLICES;
	inline constexpr std::uint32_t ClusterCount = ClusterTilesX * ClusterTilesY * ClusterSlices;
	inline constexpr std::uint32_t ClusterMaxLights = RAVEN_CLUSTER_MAX_LIGHTS;
	inline constexpr std::uint32_t MaxLocalLights = 1024;
	// Decals (V8) share the grid: the most one cluster lists and the most a frame draws.
	inline constexpr std::uint32_t ClusterMaxDecals = RAVEN_CLUSTER_MAX_DECALS;
	inline constexpr std::uint32_t MaxDecals = 1024;
	// Local lights' shadows (V6b): the nearest shadow-casting lights in view, each a tile of the atlas per view it
	// needs (six for point and sphere lights, one for spot and rect), so eight point lights fill the atlas's 8 x 6. These
	// are the most; the quality tier draws fewer lights and sizes the atlas's rows to them (V10).
	inline constexpr std::uint32_t MaxShadowedLights = 8;
	inline constexpr std::uint32_t LocalShadowTile = RAVEN_LOCAL_SHADOW_TILE;
	inline constexpr std::uint32_t LocalShadowTilesPerRow = 8;
	inline constexpr std::uint32_t LocalShadowTileRows = 6;
	inline constexpr std::uint32_t MaxShadowTiles = LocalShadowTilesPerRow * LocalShadowTileRows;

	// One local light as lit shaders read it (Raven/Frame.hlsli's RavenLightData).
	struct GpuLocalLight
	{
		// XYZ: world position; W: range in metres.
		Vec4 PositionRange;
		// RGB: luminous intensity in candela times the color (point, sphere, spot) or luminance in cd/m² times the
		// color (rect); W: the shape, as bits.
		Vec4 Color;
		// XYZ: where a spot or rect faces; W: a sphere's radius or a rect's half width.
		Vec4 Forward;
		// XYZ: a rect's width axis; W: its half height.
		Vec4 Right;
		// X: cosine of a spot's outer angle; Y: one over the cosine span to its inner angle; Z: its first shadow tile
		// plus one as bits, 0 for none; W: the shadow texel's size per metre of distance.
		Vec4 Cone;
	};
	static_assert(sizeof(GpuLocalLight) == 80);

	// One decal as lit shaders read it (Raven/Frame.hlsli's RavenDecalData, docs/VisualQualityDesign.md, V8).
	struct GpuDecal
	{
		// World to the decal's unit box, as three rows of an affine matrix.
		std::array<Vec4, 3> WorldToDecal{};
		// RGB: linear tint; W: opacity.
		Vec4 Color;
		// XYZ: the box's center; W: the radius of the sphere around it.
		Vec4 Bounds;
		// X: the picture's bindless element as bits, 0 for none; Y: emitted luminance in cd/m².
		Vec4 Picture;
	};
	static_assert(sizeof(GpuDecal) == 96);

	// What Frame.hlsli's Debug.x selects.
	enum class VulkanFrameDebugView : std::uint32_t
	{
		None = 0,
		// Each shadow cascade tints what it shades.
		ShadowCascades = 1,
		// Surfaces show the ambient occlusion they receive (V7).
		AmbientOcclusion = 2,
		// Lit surfaces show their roughness or metalness (V10).
		Roughness = 3,
		Metallic = 4,
		// Lit surfaces show the light they reflect (G5).
		Reflections = 5,
		// Lit surfaces show only the light they receive from the sky and the probes, diffuse and reflected (G6).
		Indirect = 6,
	};

	static_assert(std::is_standard_layout_v<FrameUniformData>);
	static_assert(std::is_trivially_copyable_v<FrameUniformData>);
	static_assert(sizeof(FrameUniformData) == 816 + 16 * (RAVEN_VOXEL_LEVELS + RAVEN_PROBE_CASCADES + 3));
	static_assert(offsetof(FrameUniformData, View) == 64);
	static_assert(offsetof(FrameUniformData, CameraPosition) == 128);
	static_assert(offsetof(FrameUniformData, Exposure) == 192);
	static_assert(offsetof(FrameUniformData, Time) == 208);
	static_assert(offsetof(FrameUniformData, ShadowViewProjection) == 224);
	static_assert(offsetof(FrameUniformData, Shadow) == 528);
	static_assert(offsetof(FrameUniformData, PreviousViewProjection) == 560);

	// Set layout for the frame uniform. It outlives passes because retained pipelines use it.
	class VulkanFrameLayout
	{
	public:
		explicit VulkanFrameLayout(const VulkanDevice& device);
		~VulkanFrameLayout();

		VkDescriptorSetLayout Get() const noexcept { return m_Layout; }

		VulkanFrameLayout(const VulkanFrameLayout&) = delete;
		VulkanFrameLayout& operator=(const VulkanFrameLayout&) = delete;

	private:
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
	};

	// One persistently mapped upload buffer per frame slot. Each frame bump-allocates its
	// uniform and instance data from the start; the slot wait covers the previous contents.
	class VulkanUploadRing
	{
	public:
		static constexpr VkDeviceSize Alignment = 16;
		static constexpr VkBufferUsageFlags Usage =
			VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
			// GPU scene uploads are copied or scattered from the ring (docs/GpuDrivenDesign.md, G2).
			VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;

		static constexpr VkDeviceSize Align(VkDeviceSize value) noexcept
		{
			return (value + Alignment - 1) & ~(Alignment - 1);
		}

		// Starts a frame needing up to `required` bytes. Returns true when the buffer was
		// replaced; the old one is retired, and descriptors that name it must be rewritten.
		bool Begin(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDeviceSize required);
		// Copies bytes at the next aligned offset and returns that offset.
		VkDeviceSize Push(std::span<const std::byte> bytes);

		VkBuffer Get() const noexcept { return m_Buffer ? m_Buffer->Get() : VK_NULL_HANDLE; }
		VkDeviceSize GetCapacity() const noexcept { return m_Buffer ? m_Buffer->GetSize() : 0; }

	private:
		std::shared_ptr<VulkanBuffer> m_Buffer;
		VkDeviceSize m_Offset = 0;
	};
}
