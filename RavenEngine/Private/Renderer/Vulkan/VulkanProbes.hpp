#pragma once

#include "Raven/Math/Transform.hpp"
#include "Renderer/GlobalIlluminationView.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanMemory.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"
#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Raven
{
	// The probe grids GI lights the scene from (docs/GlobalIlluminationDesign.md, T1-T3, T10, G2): up to
	// RAVEN_PROBE_CASCADES grids of 16 x 16 x 8 probes around the camera, 1, 4 and 16 m apart, each probe keeping the light
	// arriving from every direction and how far it is to the nearest surface, as octahedral maps in two atlases
	// (Raven/Probes.hlsli). Each frame a fixed number of probes, taken in turn from each cascade (half from the finest),
	// trace RAVEN_PROBE_RAYS rays through the voxel copy (ProbeTrace.comp.hlsl) and blend them into their maps
	// (ProbeBlend.comp.hlsl). The grids scroll a cell at a time and keep their probes still in the world; a probe whose
	// slot the grid gave to another cell counts as missing until its turn comes (the maps' tags). Each probe has a state
	// word the CPU keeps and uploads each frame (Raven/Probes.hlsli, G6): how many updates it has averaged since a change
	// reset it, so a probe near a change follows it within a few updates and then settles, and how long ago it was
	// updated, which the probe age view shows. The blend also classifies and moves each probe it updates (GI-G steps 1 and
	// 2): its placement image says where each probe's maps were traced from and whether it is switched off, and a buffer
	// where its next update traces from; the GPU alone keeps both, and a slot that takes a new cell starts from its grid
	// point (the state word's New bit). Two passes at ambient
	// occlusion's reduced size work on the view's surfaces: one lights them from the probes (ProbeLight.comp.hlsl, G3),
	// one traces their glossy reflections through the voxel copy (Reflections.comp.hlsl, G5).
	//
	// The context owns it, so the maps survive the frame renderer's rebuilds. It needs the voxel copy; without it
	// IsAvailable is false and nothing is created.
	class VulkanProbes
	{
	public:
		static constexpr std::uint32_t Cascades = RAVEN_PROBE_CASCADES;
		static constexpr std::array<std::int32_t, 3> Grid{ RAVEN_PROBE_GRID_X, RAVEN_PROBE_GRID_Y, RAVEN_PROBE_GRID_Z };
		static constexpr std::uint32_t ProbesPerCascade = RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Y * RAVEN_PROBE_GRID_Z;
		static constexpr float Spacing = static_cast<float>(RAVEN_PROBE_SPACING);
		static constexpr std::uint32_t CascadeScale = RAVEN_PROBE_CASCADE_SCALE;
		static constexpr std::uint32_t Rays = RAVEN_PROBE_RAYS;
		static constexpr std::uint32_t MaxUpdates = RAVEN_PROBE_MAX_UPDATES;
		static constexpr std::uint32_t TotalProbes = Cascades * ProbesPerCascade;
		// How many of its past updates a probe still counts after a change (G6). Restart: none, so its next update
		// replaces what it held and the ones after average with it; after a new world, a jump in the sun or sky, or a
		// change near it that nothing changed in the frames before. Follow: two, so its next updates keep two thirds,
		// then three quarters, and so on, until RAVEN_PROBE_HYSTERESIS; while the sun or something near it keeps
		// changing, such as a moving light, which Restart would leave with one update's noise.
		static constexpr std::uint8_t Restart = 0;
		static constexpr std::uint8_t Follow = 2;
		// A change near a probe this many frames or fewer after the last counts as continuing.
		static constexpr std::uint64_t ContinuingFrames = 8;
		// Probe tiles across and down each atlas, and each tile's side with its border.
		static constexpr std::uint32_t TilesAcross = RAVEN_PROBE_GRID_X * RAVEN_PROBE_GRID_Z;
		static constexpr std::uint32_t TilesDown = RAVEN_PROBE_GRID_Y * RAVEN_PROBE_CASCADES;
		static constexpr std::uint32_t IrradianceTile = RAVEN_PROBE_IRRADIANCE + 2;
		static constexpr std::uint32_t DistanceTile = RAVEN_PROBE_DISTANCE + 2;
		// Light as half floats with the tag in alpha; distances as two halves in a word the blend pass writes and
		// shading samples as R16G16_SFLOAT.
		static constexpr VkFormat IrradianceFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		static constexpr VkFormat DistanceStorageFormat = VK_FORMAT_R32_UINT;
		static constexpr VkFormat DistanceSampledFormat = VK_FORMAT_R16G16_SFLOAT;
		// Each probe's placement as half floats: its offset in spacings, and 1 in alpha where it is off.
		static constexpr VkFormat PlacementFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
		// The state word's bit for a slot holding a cell it has not traced (Raven/Probes.hlsli, RavenProbeState::New).
		static constexpr std::uint32_t NewCellBit = 1u << 16;

		// ProbeUpdate.hlsli's push constants, shared by both update passes.
		struct UpdateConstants
		{
			// Per range: its cascade, its first slot, how many slots in turn from there, its first update.
			std::array<std::array<std::uint32_t, 4>, Cascades> Ranges{};
			// The rays' rotation this frame, as three rows.
			std::array<Vec4, 3> Rotation{};
			// The frame's update count, then padding.
			std::array<std::uint32_t, 4> Settings{};
		};
		static_assert(sizeof(UpdateConstants) == 112);

		// ProbeView.frag.hlsl's push constants: from clip space to world space, jitter included, and what the spheres show.
		enum class ViewShows : std::uint32_t
		{
			Light,
			// Frames since each probe's last update (the probe age view, G6).
			Age,
			// On its grid point, moved or switched off (the probe states view, GI-G step 1).
			States,
		};
		struct ViewConstants
		{
			Mat4 ClipToWorld;
			ViewShows Shows = ViewShows::Light;
			std::array<std::uint32_t, 3> Padding{};
		};
		static_assert(sizeof(ViewConstants) == 80);

		// The passes on the view's surfaces (ReducedSurface.hlsli): the probes' light on them (G3), their reflections (G5),
		// and the screen probes' rays and their filter, whose probes the light pass spreads over them (GI-G step 6,
		// ScreenProbes.hlsli).
		enum class SurfacePass : std::uint8_t
		{
			Light,
			Reflections,
			ScreenProbes,
			ScreenProbeFilter,
		};
		static constexpr std::size_t SurfacePasses = 4;
		// Their push constants (ReducedSurfaceConstants): from clip space to world space, jitter included, the scene
		// depth's bindless element and its size, a count of frames, which turns the traced rays, and the previous frame's
		// lit image, which the traced passes reuse where it shows what their rays hit (0 where the previous frame showed
		// another view, or none). With the gather: the screen probes' image the pass reads (the filter's input, the light
		// pass's filtered probes), the light pass's previous light and depth, its history (0 for none), and the probes'
		// tile side in pixels, for the passes that place or read them.
		struct SurfaceConstants
		{
			Mat4 ClipToWorld;
			std::uint32_t Depth = 0;
			std::uint32_t Width = 0;
			std::uint32_t Height = 0;
			std::uint32_t Frame = 0;
			std::uint32_t Previous = 0;
			std::uint32_t Probes = 0;
			std::uint32_t History = 0;
			std::uint32_t PreviousDepth = 0;
			std::uint32_t Tile = 0;
			std::array<std::uint32_t, 3> Padding{};
		};
		static_assert(sizeof(SurfaceConstants) == 112);
		// The light pass's, the reflections' and the filter's groups are 8 x 8 threads. The light pass's each read the
		// probes at one texel of every second and write the 14 x 14 texels between those reads (ProbeLight.comp.hlsl);
		// the reflections' write a texel each; the filter's a probe each. The screen probes' groups are a probe each, a
		// thread per ray, and write the probe's ScreenProbeTexels texels in a row.
		static constexpr std::uint32_t SurfaceGroupSide = 8;
		static constexpr std::uint32_t LightGroupTexels = 2 * (SurfaceGroupSide - 1);
		static constexpr std::uint32_t ScreenProbeRays = RAVEN_SCREEN_PROBE_COLUMNS * RAVEN_SCREEN_PROBE_ROWS;
		static constexpr std::uint32_t ScreenProbeTexels = RAVEN_SCREEN_PROBE_TEXELS;
		// What each surface pass is, by SurfacePass: its layout's name, whether it traces the voxel copy (bound at set
		// 3), its group's threads and the texels one group writes across and down.
		struct SurfacePassShape
		{
			const char* Name;
			bool Traces;
			std::array<std::uint32_t, 2> Threads;
			std::array<std::uint32_t, 2> Texels;
		};
		static constexpr std::array<SurfacePassShape, SurfacePasses> SurfacePassShapes{ {
			{ "probe light", false, { SurfaceGroupSide, SurfaceGroupSide }, { LightGroupTexels, LightGroupTexels } },
			{ "reflections", true, { SurfaceGroupSide, SurfaceGroupSide }, { SurfaceGroupSide, SurfaceGroupSide } },
			{ "screen probes", true, { ScreenProbeRays, 1 }, { ScreenProbeTexels, 1 } },
			{ "screen probe filter", false, { SurfaceGroupSide, SurfaceGroupSide },
				{ SurfaceGroupSide * ScreenProbeTexels, SurfaceGroupSide } } } };
		static constexpr const SurfacePassShape& ShapeOf(SurfacePass pass) noexcept
		{
			return SurfacePassShapes[static_cast<std::size_t>(pass)];
		}

		struct Programs
		{
			std::span<const std::uint32_t> Trace;
			std::span<const std::uint32_t> Blend;
			// The full-screen triangle (ToneMap.vert.hlsl) and the probe view's spheres.
			std::span<const std::uint32_t> ViewVertex;
			std::span<const std::uint32_t> ViewFragment;
			// The probes' light on the view's surfaces (G3), their reflections (G5), and the screen probes' rays and
			// filter (GI-G step 6), in SurfacePass's order.
			std::span<const std::uint32_t> Light;
			std::span<const std::uint32_t> Reflections;
			std::span<const std::uint32_t> ScreenProbes;
			std::span<const std::uint32_t> ScreenProbeFilter;
		};

		// What a frame keeps and updates.
		struct Plan
		{
			// Each cascade's lowest probe's cell, and where it sits in the world with the spacing in W (W 0 for a cascade
			// the frame does not keep): the frame uniform's ProbeCascades.
			std::array<std::array<std::int32_t, 3>, Cascades> Origins{};
			std::array<Vec4, Cascades> Placements{};
			// Where each cascade's turn continues next frame.
			std::array<std::uint32_t, Cascades> Cursors{};
			UpdateConstants Update;
			std::uint32_t Updates = 0;
			// A grid jumped a whole grid or more, so its tags could match another cell's: every map is cleared.
			bool Reset = false;
		};

		VulkanProbes(const VulkanDevice& device, VulkanFrameTimeline& timeline, VulkanTextureDescriptors& bindless, bool available,
			VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout voxelLayout, const Programs& programs);
		~VulkanProbes();

		bool IsAvailable() const noexcept { return m_Available; }
		// The box a plan's grids cover, a spacing past their outer probes, as its low and high corners; none without
		// grids. The lights reaching it light the probes' rays (G4).
		static std::optional<std::array<Vec3, 2>> GetReach(const Plan& plan) noexcept;
		// What reloaded programs must match (docs/HotReloadDesign.md, H2).
		static ShaderInterface GetTraceInterface();
		static ShaderInterface GetBlendInterface();
		static ShaderInterface GetViewFragmentInterface();
		static ShaderInterface GetSurfaceInterface(SurfacePass pass);
		// Builds the pipelines and adds their swap; frames in flight keep the previous ones (R3). Empty spans keep a
		// program as it is.
		void PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps);
		// The scene pass's colour, motion and depth formats, which the probe view draws into.
		void UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth);

		// The frame's grids and updates for view (each grid around its anchor): cascades grids, updates probes in all
		// (at most MaxUpdates).
		Plan PlanFrame(const GlobalIlluminationView& view, std::uint32_t cascades, std::uint32_t updates) const;
		// The frame that carries plan was submitted: its grids, turns and probes' states are where the next frame continues.
		void Submitted(const Plan& plan) noexcept;
		// Something changed the light (G6), as of the grids last submitted. Everywhere: every probe counts at most history
		// of its past updates (Restart, Follow). In the box from low to high: each probe whose cell lies within a spacing
		// of it restarts, or follows if a change reached it in the last ContinuingFrames frames.
		void Forget(std::uint8_t history) noexcept;
		void Forget(const Vec3& low, const Vec3& high) noexcept;
		// The atlases' bindless elements: the frame uniform's Probes.
		std::uint32_t GetIrradianceElement() const noexcept { return m_Irradiance.Element; }
		std::uint32_t GetDistanceElement() const noexcept { return m_Distance.Element; }
		// The placement image's bindless element: the frame uniform's ProbePlacements.
		std::uint32_t GetPlacementElement() const noexcept { return m_Placement.Element; }

		// Outside rendering: traces and blends plan's updates, then makes the maps visible to later fragment and compute
		// reads. The voxel copy is current by then.
		void RecordUpdate(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame, VkDescriptorSet voxels,
			const Plan& plan) const;
		// After the render graph compiles, and whenever it is rebuilt: the image each slot's pass writes.
		void BindSurfaceTarget(SurfacePass pass, std::size_t slot, VkImageView target);
		// Outside rendering: a pass on the surfaces in the scene depth, over the slot's image, whose extent is extent. The
		// maps and the voxel copy are current by then.
		void RecordSurfacePass(SurfacePass pass, VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
			VkDescriptorSet frame, VkDescriptorSet voxels, const SurfaceConstants& constants, VkExtent2D extent) const;
		// The probe view's spheres, inside the scene pass, tested against its depth.
		void RecordView(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
			const ViewConstants& constants) const;

		VulkanProbes(const VulkanProbes&) = delete;
		VulkanProbes& operator=(const VulkanProbes&) = delete;

	private:
		struct Atlas
		{
			VkImage Handle = VK_NULL_HANDLE;
			VulkanMemory::Allocation Allocation;
			// The view the blend pass writes, and the one shading samples (the same for the light).
			VkImageView Storage = VK_NULL_HANDLE;
			VkImageView Sampled = VK_NULL_HANDLE;
			std::uint32_t Element = 0;
		};
		struct Pipelines;
		struct ViewPipeline;
		struct SurfacePipeline;
		// A pass on the view's surfaces: its pipeline layout, its image's set per frame slot, and its pipeline.
		struct Surface
		{
			VkPipelineLayout Layout = VK_NULL_HANDLE;
			std::array<VkDescriptorSet, FramesInFlight> Targets{};
			std::shared_ptr<const SurfacePipeline> Pipeline;
		};

		void CreateAtlas(Atlas& atlas, std::uint32_t tile, VkFormat storage, VkFormat sampled, const char* name);
		void BuildViewPipeline();
		// The view's pipeline from these programs; null until the scene formats and both programs are known.
		std::shared_ptr<const ViewPipeline> CreateViewPipeline(std::span<const std::uint32_t> vertex,
			std::span<const std::uint32_t> fragment) const;
		// The new view programs and their pipeline, built by PreparePipelines; none when neither program changed.
		struct PreparedView
		{
			std::vector<std::uint32_t> Vertex;
			std::vector<std::uint32_t> Fragment;
			std::shared_ptr<const ViewPipeline> Pipeline;
		};
		std::optional<PreparedView> PrepareView(std::span<const std::uint32_t> vertex,
			std::span<const std::uint32_t> fragment) const;
		void UseView(PreparedView view) noexcept;
		// Whether plan gives the slot at index of cascade a cell other than the one it held last frame, or clears it.
		bool TakesNewCell(const Plan& plan, std::uint32_t cascade, std::uint32_t index) const noexcept;
		// Moves the atlases and the placement image to the general layout, cleared, the first time a frame uses them.
		void RecordFirstUse(VkCommandBuffer commands) const;
		void RecordClear(VkCommandBuffer commands) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VulkanTextureDescriptors& m_Bindless;
		VkDevice m_Device = VK_NULL_HANDLE;
		bool m_Available = false;
		VkDescriptorSetLayout m_FrameLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_VoxelLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		VkDescriptorSet m_Set = VK_NULL_HANDLE;
		VkPipelineLayout m_UpdateLayout = VK_NULL_HANDLE;
		Atlas m_Irradiance;
		Atlas m_Distance;
		// One texel per probe tile, so an atlas of tiles one texel wide.
		Atlas m_Placement;
		std::unique_ptr<VulkanBuffer> m_Rays;
		// Where each probe's next update traces from (RAVEN_PROBE_MOVE_BINDING), which only the update passes use.
		std::unique_ptr<VulkanBuffer> m_Moves;
		// The probes' state words (RAVEN_PROBE_STATE_BINDING), and the words the frame being recorded uploads.
		std::unique_ptr<VulkanBuffer> m_States;
		mutable std::vector<std::uint32_t> m_Words;
		std::shared_ptr<const Pipelines> m_Pipelines;
		std::shared_ptr<const ViewPipeline> m_View;
		// The passes on the view's surfaces, by SurfacePass, and their images' set layout and pool.
		VkDescriptorSetLayout m_SurfaceTargetLayout = VK_NULL_HANDLE;
		VkDescriptorPool m_SurfacePool = VK_NULL_HANDLE;
		std::array<Surface, SurfacePasses> m_Surfaces{};
		std::vector<std::uint32_t> m_ViewVertex;
		std::vector<std::uint32_t> m_ViewFragment;
		std::array<VkFormat, 3> m_SceneFormats{};
		// The last submitted grids and turns, and how many frames have updated probes: it seeds the rays' rotation.
		std::array<std::array<std::int32_t, 3>, Cascades> m_Origins{};
		std::array<bool, Cascades> m_Placed{};
		std::array<std::uint32_t, Cascades> m_Cursors{};
		std::uint64_t m_Frames = 0;
		// Per probe (RavenProbeIndex): updates averaged since its last reset, and the frame of its last update (Never for
		// none since its slot took its cell).
		static constexpr std::uint64_t Never = ~std::uint64_t{ 0 };
		std::vector<std::uint8_t> m_History;
		std::vector<std::uint64_t> m_Updated;
		// Per probe, the frame a change in a box last reached it (Never for none).
		std::vector<std::uint64_t> m_Changed;
		mutable bool m_FirstUse = true;
	};
}
