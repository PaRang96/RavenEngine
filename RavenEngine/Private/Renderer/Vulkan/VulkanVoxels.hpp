#pragma once

#include "Raven/Math/Transform.hpp"
#include "Renderer/GlobalIlluminationView.hpp"
#include "Renderer/Shaders/Raven/Limits.hlsli"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanColorPipeline.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanMemory.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"

#include <array>
#include <initializer_list>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Raven
{
	// The voxel copy of the scene (docs/GlobalIlluminationDesign.md, T4, G1): RAVEN_VOXEL_LEVELS levels of
	// RAVEN_VOXEL_RESOLUTION³ voxels around the camera, 0.25 m to 2 m, each voxel holding the surface's colour with
	// coverage, and the light it emits. GI's rays (G2 on) walk it; the voxel view (F7) shows it.
	//
	// Each level is placed by GlobalIlluminationView: around the camera's view, on the ground an RTS camera looks at
	// (G5b). It moves when its focus is a step (RAVEN_VOXEL_STEP voxels) from its centre. Each level wraps in place
	// (Raven/Voxels.hlsli), so a move fills only the slab of cells it newly covers, one axis a frame, and a change (the
	// GPU scene's Changes) only the box of cells it reached. At most one fill a frame, the one waiting longest: a still
	// scene costs nothing per frame, a pan a slab, and a busy one at most one level's draw. A fill clears its cells, then
	// draws the meshes its box culls three times, along x, y and z, into a pass without attachments whose fragment
	// program writes the voxels inside the box (VulkanColorPipeline::Mode::Voxelize); the M1 has no geometry shader to
	// pick one axis per triangle.
	//
	// The context owns it, so the copy survives the frame renderer's rebuilds. It needs fragmentStoresAndAtomics;
	// without it IsAvailable is false and nothing is created.
	class VulkanVoxels
	{
	public:
		static constexpr std::uint32_t Levels = RAVEN_VOXEL_LEVELS;
		static constexpr std::uint32_t Resolution = RAVEN_VOXEL_RESOLUTION;
		static constexpr float FinestSize = static_cast<float>(RAVEN_VOXEL_SIZE);
		static constexpr std::uint32_t Step = RAVEN_VOXEL_STEP;
		// Packed for atomics (Raven/Voxels.hlsli): colour in 8 bits a channel with the count of surfaces averaged in
		// the top byte, which is coverage; and emitted light as RGB9E5.
		static constexpr VkFormat AlbedoFormat = VK_FORMAT_R32_UINT;
		static constexpr VkFormat EmissionFormat = VK_FORMAT_R32_UINT;

		// Voxelize.vert.hlsl's push constants.
		struct VoxelizeConstants
		{
			// 0 looks along x, 1 along y, 2 along z; RecordDraw pushes it again as the view index.
			std::uint32_t Axis = 0;
			std::uint32_t Level = 0;
			// The cells the fill writes, from the first corner to before the second, packed 8 bits an axis.
			std::uint32_t Region[2]{};
			// The level's lowest corner, and its voxel size in W.
			Vec4 Origin;
		};
		static_assert(sizeof(VoxelizeConstants) == 32);

		// VoxelView.frag.hlsl's push constants; the levels' places come with the frame (VoxelLevels).
		struct ViewConstants
		{
			// From clip space to world space: the inverse of the frame's view-projection, jitter included.
			Mat4 ClipToWorld;
		};

		struct Programs
		{
			std::span<const std::uint32_t> VoxelizeVertex;
			std::span<const std::uint32_t> VoxelizeFragment;
			// The full-screen triangle (ToneMap.vert.hlsl) and the voxel view's ray march.
			std::span<const std::uint32_t> ViewVertex;
			std::span<const std::uint32_t> ViewFragment;
		};

		// A frame's fill: the level, where its lowest corner goes, and the cells it writes there, from Low to before
		// High.
		struct Selection
		{
			enum class Kind : std::uint8_t
			{
				// Every cell: the first fill, a jump, or every object changed.
				Whole,
				// The slab a move along one axis newly covers.
				Move,
				// The box the frame's changes reached.
				Change,
				// One slab of a change too large for one frame's fill.
				Sweep,
			};
			std::uint32_t Level = 0;
			Vec3 Origin;
			std::array<std::uint32_t, 3> Low{};
			std::array<std::uint32_t, 3> High{};
			Kind Fill = Kind::Whole;
		};

		VulkanVoxels(const VulkanDevice& device, VulkanFrameTimeline& timeline, bool fragmentStores,
			VkDescriptorSetLayout bindlessLayout, VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout,
			const Programs& programs);
		~VulkanVoxels();

		bool IsAvailable() const noexcept { return m_Available; }
		// The set of every level's images (RAVEN_VOXEL_SET), for GI's passes that walk the copy.
		VkDescriptorSetLayout GetLayout() const noexcept { return m_Layout; }
		VkDescriptorSet GetSet() const noexcept { return m_Set; }
		// What reloaded programs must match (docs/HotReloadDesign.md, H2).
		static ShaderInterface GetVoxelizeVertexInterface();
		// Every image of the set (RAVEN_VOXEL_SET), for the interfaces of the programs that bind it.
		static std::vector<ShaderImageBinding> GetSetImages();
		static ShaderInterface GetVoxelizeFragmentInterface();
		static ShaderInterface GetViewFragmentInterface();
		// Builds the pipelines and adds their swap; frames in flight keep the previous ones (R3). Empty spans keep a
		// program as it is.
		void PreparePipelines(const Programs& programs, VulkanPipelineSwaps& swaps);
		// The scene pass's colour, motion and depth formats, which the voxel view writes. Builds the view's pipeline
		// when they are new.
		void UseSceneFormats(VkFormat color, VkFormat motion, VkFormat depth);

		// Marks the levels this frame's changes reach; called after every GPU scene plan, drawn or not.
		void MarkChanges(const VulkanGpuScene::Changes& changes);
		// The fill this frame for view, if any level needs one. A change reaching more than one part in fillParts of a
		// level is filled a slab a frame (the tier's VoxelFillParts, G7).
		std::optional<Selection> Select(const GlobalIlluminationView& view, std::uint32_t fillParts);
		// The frame that fills selection was submitted: the level holds what it drew.
		void Submitted(const Selection& selection) noexcept;
		// The selected cells' box as culling planes (x, y, z, w), inside where dot + w >= 0.
		std::array<Vec4, 6> GetCullPlanes(const Selection& selection) const noexcept;
		// Metres along a voxel's side in a level.
		static float VoxelSize(std::uint32_t level) noexcept;
		// Each level's corner and voxel size as the frame sees it, with this frame's selection in place: the frame
		// uniform's VoxelLevels.
		std::array<Vec4, Levels> GetLevels(const std::optional<Selection>& selection) const noexcept;

		// The voxelize pipelines, for RecordDraw's ranges: cut-out materials discard by their alpha.
		const VulkanColorPipeline* GetVoxelizePipeline(bool cutout) const noexcept;
		// Clears the selected cells, then calls drawAxis for x, y and z inside a pass without attachments, with the voxel set
		// bound and the axis's constants pushed, then makes the writes visible to later fragment and compute reads.
		using DrawAxis = std::function<void(std::uint32_t axis)>;
		void RecordVoxelize(VkCommandBuffer commands, const Selection& selection, const DrawAxis& drawAxis) const;
		// The voxel view over the whole scene pass: colour, the camera's motion and depth.
		void RecordView(VkCommandBuffer commands, VkDescriptorSet bindless, VkDescriptorSet frame,
			const ViewConstants& constants) const;

		VulkanVoxels(const VulkanVoxels&) = delete;
		VulkanVoxels& operator=(const VulkanVoxels&) = delete;

	private:
		struct Image
		{
			VkImage Handle = VK_NULL_HANDLE;
			VulkanMemory::Allocation Allocation;
			VkImageView View = VK_NULL_HANDLE;
		};
		struct Level
		{
			Image Albedo;
			Image Emission;
			// One word per block of voxels (RAVEN_VOXEL_BLOCK³, G7): non-zero where any is covered.
			Image Blocks;
			// Where the level's lowest corner is: the place its cells hold.
			Vec3 Origin;
			bool Filled = false;
			// The change count when the level's place first went stale, and when a change first reached it since its last
			// fill of changes; 0 while current.
			std::uint64_t MoveSince = 0;
			std::uint64_t ChangedSince = 0;
			// The changes' box in world space, or every cell.
			bool ChangedAll = false;
			Vec3 ChangedMin;
			Vec3 ChangedMax;
			// A change too large for one frame (G7), filled a slab a frame along SweepAxis from SweepNext, a world
			// coordinate, across its box; changes after it wait in ChangedSince for the next.
			bool Sweeping = false;
			std::uint64_t SweepSince = 0;
			Vec3 SweepMin;
			Vec3 SweepMax;
			std::uint32_t SweepAxis = 0;
			float SweepNext = 0.0f;
		};
		struct Pipelines
		{
			std::shared_ptr<const VulkanColorPipeline> Voxelize;
			std::shared_ptr<const VulkanColorPipeline> VoxelizeCutout;
		};
		struct ViewPipeline;

		// Where level's corner should be for view: where it is while the view's anchor for it stays within a step of its
		// centre, otherwise around that point on the step grid.
		Vec3 PlaceLevel(std::uint32_t level, const GlobalIlluminationView& view) const noexcept;
		// The fills that move level toward target, or fill its changes.
		Selection MoveFill(std::uint32_t level, const Vec3& target) const noexcept;
		std::optional<Selection> ChangeFill(std::uint32_t level) const noexcept;
		// The cells of a world box, widened by one on each side, inside the level; none when it misses them.
		std::optional<Selection> BoxFill(std::uint32_t level, const Vec3& low, const Vec3& high) const noexcept;
		// The running sweep's next slab, at most cells in size; none once it has passed its box.
		std::optional<Selection> SweepFill(std::uint32_t level, std::uint32_t cells) const noexcept;
		void CreateImage(Image& image, VkFormat format, std::uint32_t extent, const char* name);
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
		// Moves every image to the general layout, cleared, the first time a frame uses them.
		void RecordFirstUse(VkCommandBuffer commands) const;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		bool m_Available = false;
		VkDescriptorSetLayout m_BindlessLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_FrameLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_SceneLayout = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
		VkDescriptorPool m_Pool = VK_NULL_HANDLE;
		VkDescriptorSet m_Set = VK_NULL_HANDLE;
		std::array<Level, Levels> m_Levels;
		// Zeros the fills clear their cells from: one level's worth.
		std::unique_ptr<VulkanBuffer> m_Zeros;
		std::shared_ptr<const Pipelines> m_Pipelines;
		std::shared_ptr<const ViewPipeline> m_View;
		// The view's programs, kept to rebuild it for a new depth format.
		std::vector<std::uint32_t> m_ViewVertex;
		std::vector<std::uint32_t> m_ViewFragment;
		std::array<VkFormat, 3> m_SceneFormats{};
		// Counts MarkChanges calls: the age of a level's staleness.
		std::uint64_t m_Changes = 1;
		mutable bool m_FirstUse = true;
	};
}
