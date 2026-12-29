#pragma once

#include "Renderer/RenderWorldState.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanMesh.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Raven
{
	class VulkanColorPipeline;

	// Bindings of the scene set that material shaders read (Shaders/GpuScene.hlsli).
	inline constexpr std::uint32_t RavenSceneMaterialsBinding = 2;
	inline constexpr std::uint32_t RavenSceneMeshesBinding = 3;
	inline constexpr std::uint32_t RavenSceneCommandsBinding = 4;
	inline constexpr std::uint32_t RavenSceneMaterialValuesBinding = 7;
	inline constexpr std::uint32_t RavenScenePreviousObjectsBinding = 8;
	inline constexpr std::uint32_t RavenScenePreviousPositionsBinding = 9;
	inline constexpr std::uint32_t RavenSceneSkinnedVerticesBinding = 10;
	class VulkanSkinning;
	class VulkanUploadRing;
	struct VulkanMeshData;

	// GPU side of a RenderWorld (docs/GpuDrivenDesign.md, G2/G3/G5): resident object and material
	// buffers, a resident per-group mesh table, compute culling into fixed-count indirect commands
	// laid out contiguously per pipeline, and one indirect draw per pipeline range
	// (docs/RenderingContentDesign.md, B0 contract 3). Blended sprites are culled and sorted back to
	// front on the CPU and drawn by one instanced draw (B0 contract 4). The context owns one; it
	// follows whichever world it is given.
	//
	// The world's buffers are shared; each view has its own visible list, indirect commands and sets
	// (docs/VisualQualityDesign.md, T3). View 0 is the camera, which alone draws blended sprites and
	// reports its visible count; shadow views follow. With occlusion culling the camera has a second, late list
	// (docs/CrowdsDesign.md, section 21).
	class VulkanGpuScene
	{
	public:
		using MeshResolver = std::function<const VulkanMeshData*(MeshHandle)>;
		static constexpr std::size_t FrameSlots = FramesInFlight;

		// The compute programs, replaced together on a reload.
		struct ComputeWords
		{
			std::span<const std::uint32_t> Scatter;
			std::span<const std::uint32_t> Place;
			std::span<const std::uint32_t> Cull;
			// The camera's late list, the only program that writes the marks (CullLate.comp.hlsl).
			std::span<const std::uint32_t> CullLate;
			std::span<const std::uint32_t> Pyramid;
		};

		// The pyramid program reads the depth image through the bindless set, set 1 of the compute passes.
		VulkanGpuScene(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout bindlessLayout,
			const ComputeWords& words);
		~VulkanGpuScene();

		// Set 2 of the lit pipeline and set 0 of the culling passes.
		VkDescriptorSetLayout GetLayout() const noexcept { return m_Layout; }

		// The camera's view; shadow views take the indices after it.
		static constexpr std::uint32_t CameraView = 0;
		// What a culling view draws (Cull.comp.hlsl, RAVEN_CULL_*).
		enum class CullKind : std::uint32_t
		{
			// Meshes set to only cast a shadow are left out (V6b).
			Camera = RAVEN_CULL_CAMERA,
			// Casters: meshes set to cast no shadow are left out, and only it draws meshes that only cast one.
			Shadow = RAVEN_CULL_SHADOW,
			// The outlined meshes the camera draws (docs/VisualQualityDesign.md, V8).
			Outline = RAVEN_CULL_OUTLINE,
			// The camera's meshes without those kept out of GI's voxel copy (docs/CrowdsDesign.md, CR4).
			Voxels = RAVEN_CULL_VOXELS,
		};
		// The camera's culling phases with occlusion culling (RAVEN_OCCLUSION_*, docs/CrowdsDesign.md, section 21): every
		// other view culls with Off. Early keeps what the camera drew in the previous frame; Late culls the rest of the
		// frustum against the depth pyramid, after the early list's depth, and marks every object for the next frame.
		enum class OcclusionPhase : std::uint32_t
		{
			Off = RAVEN_OCCLUSION_OFF,
			Early = RAVEN_OCCLUSION_EARLY,
			Late = RAVEN_OCCLUSION_LATE,
		};
		// Creates views up to count (never fewer than the camera's); their buffers follow the world.
		void ReserveViews(std::uint32_t count);
		std::uint32_t GetViewCount() const noexcept { return static_cast<std::uint32_t>(m_Views.size()); }

		// How far a simpler mesh LOD may stray from the full mesh in a view (docs/CrowdsDesign.md, CR2), in metres: Base,
		// plus Slope for each metre between Eye and the object. The default draws every mesh in full.
		struct LodTolerance
		{
			Vec3 Eye{};
			float Base = 0.0f;
			float Slope = 0.0f;
			// Objects smaller than this many times that distance, corner to corner, are left out (CR4).
			float SmallestSize = 0.0f;
		};

		// One view to cull this frame: its planes, (x, y, z, w) with visible bounds where dot + w >= 0, were
		// pushed into the slot's upload ring at PlaneOffset. A camera has its frustum's six; a shadow cascade its
		// caster volume (docs/VisualQualityDesign.md, T8). The cull shader reads any count; the renderer's upload
		// reservation bounds them.
		struct CullView
		{
			std::uint32_t View = CameraView;
			VkDeviceSize PlaneOffset = 0;
			std::uint32_t PlaneCount = 0;
			CullKind Kind = CullKind::Camera;
			LodTolerance Tolerance;
			// A late list is culled by RecordOcclusion; RecordPrepare only starts its commands from the templates.
			OcclusionPhase Phase = OcclusionPhase::Off;
			// The late list's: where the four rows of the matrix the depth was drawn with were pushed into the ring.
			VkDeviceSize OcclusionOffset = 0;
		};

		// What the late list is culled against: the depth image's bindless element and size, and Slack, which the
		// pyramid takes off every depth (DepthPyramid.comp.hlsl).
		struct Occlusion
		{
			std::uint32_t Depth = 0;
			VkExtent2D Extent{};
			float Slack = 0.0f;
			CullView Late;
		};
		// One side of a pyramid level for a depth image side of depth: half the level before, rounded up, from half the
		// image at level 0. RavenPyramidSize (GpuScene.hlsli) is the shaders' copy.
		static std::uint32_t PyramidLevelSize(std::uint32_t depth, std::uint32_t level) noexcept;
		// The depth pyramid's texels for a depth image of extent, every level.
		static std::uint64_t PyramidTexels(VkExtent2D extent) noexcept;

		// What reloaded shaders must match (docs/HotReloadDesign.md, H2): the scene buffers as
		// this class writes them, bound at the given set, and each compute pass's interface.
		static std::vector<ShaderBufferLayout> GetBufferLayouts(std::uint32_t set);
		static ShaderInterface GetScatterInterface();
		static ShaderInterface GetPlaceInterface();
		static ShaderInterface GetCullInterface();
		static ShaderInterface GetPyramidInterface();
		// Replaces the compute pipelines; frames in flight keep the previous ones (R3).
		void ReplacePipelines(const ComputeWords& words);

		// Plans this frame's upload and returns the ring bytes it needs. A null world draws nothing.
		// The mesh table is resolved again only when the world's groups or meshRevision (bumped by
		// the context when mesh contents are swapped or released) changed. The camera orders the
		// blended sprites: ascending layer and order, then far to near, then first appearance. Skinned
		// objects draw the vertices `skinning` planned for the same world.
		VkDeviceSize Plan(RenderWorld::State* world, const MeshResolver& resolveMesh, std::uint64_t meshRevision,
			const VulkanSkinning& skinning, const Mat4& view, const Mat4& viewProjection);
		// Writes the planned records into the slot's ring after its Begin, and names the ring and
		// buffers in the slot's set. The slot's previous frame has completed. The depth pyramid is kept for a depth
		// image of depthExtent; an empty one keeps none.
		void Upload(std::size_t slot, VulkanUploadRing& ring, const VulkanSkinning& skinning, VkExtent2D depthExtent);
		// Called as soon as the slot's ring Begin reports a new buffer, so the slot's sets are rewritten at its next
		// Upload even if this frame ends before it. Slots are those of the frame renderer (FrameSlots).
		void RingReplaced(std::size_t slot) noexcept { m_Slots[slot].RingStale = true; }
		// Outside rendering: apply uploads, then cull every given view into its indirect commands, but for a late list,
		// whose commands only start from the templates.
		void RecordPrepare(VkCommandBuffer commands, std::size_t slot, std::span<const CullView> views) const;
		// Outside rendering, after the camera's early list has drawn its depth: builds the depth pyramid from it, then
		// culls the late list (docs/CrowdsDesign.md, section 21).
		void RecordOcclusion(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet bindless,
			const Occlusion& occlusion) const;
		// Inside rendering, with the lit pipeline's bindless and frame sets: every pipeline range of view
		// with the pipeline pipelineFor gives it, skipping ranges it gives none. Material shaders (B4) pick
		// one per range; debug views draw the meshes with one. The vertex program is told pushedView, by default
		// the view itself; a local light's cube faces draw one view's list each with their own (V6b).
		using PipelineFor = std::function<const VulkanColorPipeline*(const DrawPipelineKey&)>;
		void RecordDraw(VkCommandBuffer commands, std::size_t slot, std::uint32_t view, const PipelineFor& pipelineFor,
			VkDescriptorSet textures, VkDescriptorSet frame, VkBuffer vertices, VkBuffer indices,
			std::optional<std::uint32_t> pushedView = std::nullopt) const;
		// The camera's visible blended sprites, back to front in one draw (B0 contract 4).
		void RecordBlended(VkCommandBuffer commands, std::size_t slot, const VulkanColorPipeline& pipeline,
			VkDescriptorSet textures, VkDescriptorSet frame, VkBuffer vertices, VkBuffer indices) const;
		// After culling: copy the camera's commands for the visible-count readback, and the late list's when given.
		void RecordReadback(VkCommandBuffer commands, std::size_t slot, std::optional<std::uint32_t> lateView) const;
		// The frame was submitted: its upload is now part of the GPU state.
		// readBack says whether the frame recorded RecordReadback, so ReadVisible has counts for it, and lateReadBack
		// whether that included a late list.
		void Commit(std::size_t slot, bool readBack, bool lateReadBack) noexcept;
		// Meshes drawn by the camera in the slot's previous submitted frame, both lists (sprites are not counted); read
		// after the slot's wait.
		std::uint32_t ReadVisible(std::size_t slot) const noexcept;
		// Indirect commands: one for each LOD of each group's mesh, whether or not a view draws with it.
		std::uint32_t GetDrawCount() const noexcept { return m_CommandCount; }
		// Commands of opaque and cut-out sprites, which debug views do not draw again.
		std::uint32_t GetSpriteCommandCount() const noexcept { return m_SpriteCommands; }
		std::uint32_t GetBlendedCount() const noexcept { return static_cast<std::uint32_t>(m_BlendSlots.size()); }
		VkDeviceSize GetPlannedBytes() const noexcept { return m_PlannedBytes; }
		std::uint32_t GetObjectCount() const noexcept { return m_ObjectCount; }
		// Whether the planned world has any outlined object (V8).
		bool HasOutlines() const noexcept { return m_OutlineCount != 0; }

		// A world-space box an object filled before or after this frame's changes.
		struct ChangedBounds
		{
			Vec3 Min;
			Vec3 Max;
		};
		// What the planned frame changed, for copies of the world kept on the GPU, such as the voxel copy
		// (docs/GlobalIlluminationDesign.md, G1): every place an object left or entered, or All when the change is
		// not one of places (a new world, mesh or material: Replaced, which GI's probes start again from, G6) or too many
		// objects moved to list. A character's mesh changes places as its pose moves it. Objects kept out of the voxel copy
		// (GpuObjectNoBounce) are no part of it.
		struct Changes
		{
			bool All = false;
			bool Replaced = false;
			std::span<const ChangedBounds> Bounds;
		};
		Changes GetChanges() const noexcept { return { m_ChangedAll, m_ChangedReplaced, m_ChangedBounds }; }
		// Beyond this many changed objects in a frame, Changes says All instead of listing them.
		static constexpr std::size_t MaxListedChanges = 4096;

		VulkanGpuScene(const VulkanGpuScene&) = delete;
		VulkanGpuScene& operator=(const VulkanGpuScene&) = delete;

	private:
		struct MeshEntry
		{
			// 0 for a group without a mesh.
			std::uint32_t LodCount = 0;
			std::int32_t VertexOffset = 0;
			// The first indirect command of its mesh (B0 contract 3), the full mesh's; its simpler LODs' follow. Groups that
			// differ only in their skin share them.
			std::uint32_t CommandIndex = 0;
			// RavenMeshData's words of the same names (GpuScene.hlsli).
			std::uint32_t Skin = 0;
			// The bounds in the object's space: a skinned mesh's change with its pose (SkinnedMesh::Bounds).
			Vec4 Center;
			Vec3 HalfExtent;
			std::uint32_t SkinDetail = 0;
			// MeshLod::Error of each simpler LOD.
			std::array<float, RAVEN_MESH_LODS - 1> LodErrors{};
		};

		// One indirect command: a LOD of a mesh, for every group with the same pipeline.
		struct Command
		{
			// The mesh's full LOD's command, which holds the objects below.
			std::uint32_t First = 0;
			std::uint32_t FirstIndex = 0;
			std::uint32_t IndexCount = 0;
			std::int32_t VertexOffset = 0;
			// The objects of its groups, counted anew for each template.
			std::uint32_t Objects = 0;
		};

		// A device-local buffer that grows by replacement; the old one is retired (R3).
		struct Storage
		{
			std::shared_ptr<const VulkanBuffer> Buffer;
			VkDeviceSize Capacity = 0;
		};

		// A run of commands that share one pipeline.
		struct CommandRange
		{
			DrawPipelineKey Pipeline;
			std::uint32_t First = 0;
			std::uint32_t Count = 0;
		};

		// What one view culls into: its visible list and commands, and the sets that name them.
		struct ViewBuffers
		{
			Storage Visible;
			Storage Commands;
			VkDescriptorPool Pool = VK_NULL_HANDLE;
			std::array<VkDescriptorSet, FrameSlots> Sets{};
			// The buffer revision each slot's set was last written with; 0 for never.
			std::array<std::uint64_t, FrameSlots> WrittenRevision{};
		};

		struct Slot
		{
			// Set when the slot's ring buffer was replaced (its Begin said so; a swapchain rebuild empties every
			// ring, which then comes back at the same size), until every view's set names the new one.
			bool RingStale = true;
			std::shared_ptr<const VulkanBuffer> Readback;
			std::uint32_t ReadbackGroups = 0;
			// Whether the readback's second half holds the late list's commands.
			bool ReadbackLate = false;
			// Which of the read-back commands draw sprites.
			std::vector<std::uint8_t> ReadbackSprites;
			// Ring offsets of this frame's upload.
			VkDeviceSize MeshOffset = 0;
			VkDeviceSize TemplateOffset = 0;
			VkDeviceSize ObjectOffset = 0;
			VkDeviceSize SlotOffset = 0;
			VkDeviceSize MaterialOffset = 0;
			VkDeviceSize ValuesOffset = 0;
			VkDeviceSize BlendOffset = 0;
			VkDeviceSize PlacementSlotOffset = 0;
			VkDeviceSize PlacementOffset = 0;
			VkDeviceSize MotionOffset = 0;
			VkDeviceSize HeldOffset = 0;
			VkBuffer Ring = VK_NULL_HANDLE;
			// Whether the previous transforms are copied after this frame's upload rather than before it.
			bool PreviousAfterUpload = true;
		};

		// One blended sprite in this frame's sort, as two unsigned keys: layer and order, then far-to-near
		// depth and first appearance.
		struct BlendEntry
		{
			std::uint64_t Primary;
			std::uint64_t Secondary;
			std::uint32_t Slot;
		};

		struct ComputePipelines;
		std::shared_ptr<const ComputePipelines> CreatePipelines(const ComputeWords& words) const;
		// Culls one view with the bound culling pipeline; depthExtent is the late list's depth image size.
		void RecordCull(VkCommandBuffer commands, std::size_t slot, const CullView& view, VkExtent2D depthExtent) const;
		void PlanBlended(const RenderWorld::State& world, const MeshResolver& resolveMesh, const Mat4& view,
			const Mat4& viewProjection);
		// Whether this frame records uploads and culling; a world without objects needs none.
		bool Prepares() const noexcept { return m_World && (m_ObjectCount != 0 || m_CommandCount != 0); }
		bool Reserve(Storage& storage, VkDeviceSize bytes, VkBufferUsageFlags usage);
		// Upload's three parts: grow every buffer this frame needs (the pyramid for depthExtent's depth), push the
		// frame's records to the ring, then rewrite the slot's sets that name a replaced buffer.
		void ReserveBuffers(Slot& slot, const VulkanSkinning& skinning, VkExtent2D depthExtent);
		void PushRecords(Slot& slot, VulkanUploadRing& ring) const;
		void WriteSets(std::size_t slot);
		// Rebuilds the command order, ranges and mesh table from the world's groups.
		void PlanLayout(const RenderWorld::State& world, const MeshResolver& resolveMesh);
		// The mesh table entry of a group whose commands start at `command`.
		MeshEntry EntryOf(const DrawGroup& group, std::uint32_t command, const MeshResolver& resolveMesh) const;
		// Points the skinned groups' entries at this frame's vertices and bounds.
		void PlanSkins(const RenderWorld::State& world, const MeshResolver& resolveMesh, const VulkanSkinning& skinning);
		// Fills Changes for the planned world, after the mesh table follows it.
		void PlanChanges(const RenderWorld::State& world);
		// The world-space box of an object as its record and its group's mesh place it; empty (Min above Max) for a
		// group without a mesh.
		ChangedBounds BoundsOf(const GpuObjectData& object) const noexcept;
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkDescriptorSetLayout m_Layout = VK_NULL_HANDLE;
		VkPipelineLayout m_PipelineLayout = VK_NULL_HANDLE;
		std::shared_ptr<const ComputePipelines> m_Pipelines;
		Storage m_Objects;
		// The object records as the previous frame drew them, for motion vectors (docs/VisualQualityDesign.md, V-C).
		Storage m_Previous;
		// The skinned vertices' previous positions, as VulkanSkinning last handed them over.
		std::shared_ptr<const VulkanBuffer> m_PreviousPositions;
		VkBuffer m_SkinnedVertices = VK_NULL_HANDLE;
		// Where objects that follow a moving entity are drawn, and the moving entities' two steps
		// (docs/CrowdsDesign.md, section 18).
		Storage m_Placements;
		Storage m_Motions;
		// The joints that held objects are drawn at this frame, uploaded whole.
		Storage m_HeldJoints;
		Storage m_Materials;
		// The material shaders' parameter values (B0 contract 1).
		Storage m_Values;
		Storage m_Meshes;
		// The command templates; copied over each view's commands every frame, since Cull accumulates.
		Storage m_Templates;
		// Occlusion culling's depth pyramid, and each object slot's mark for the camera's early list (section 21).
		Storage m_Pyramid;
		Storage m_Seen;
		std::vector<ViewBuffers> m_Views;
		// Counts buffer replacements (Reserve), so a view's sets are rewritten only after one (CQ2-RFRAME-03).
		std::uint64_t m_BufferRevision = 1;
		std::array<Slot, FrameSlots> m_Slots{};

		// The current frame's plan. The mesh table, command order, ranges and templates persist
		// between plans and are rebuilt only when their revisions change.
		RenderWorld::State* m_World = nullptr;
		std::vector<MeshEntry> m_MeshTable;
		// The groups that draw, by pipeline, and their commands: one for each LOD of a pipeline's meshes.
		std::vector<std::uint32_t> m_CommandGroups;
		std::vector<Command> m_Commands;
		// The groups of skinned objects, whose entries follow every frame's pose.
		std::vector<std::uint32_t> m_SkinnedGroups;
		// Per command: whether it draws sprites.
		std::vector<std::uint8_t> m_CommandSprites;
		std::vector<CommandRange> m_Ranges;
		std::vector<VkDrawIndexedIndirectCommand> m_TemplateRecords;
		// Whether groups that share a mesh, or any mesh's contents, changed since the last committed frame.
		bool m_SharedMeshesChanged = false;
		bool m_UploadMeshes = false;
		bool m_UploadTemplates = false;
		std::vector<std::uint32_t> m_DirtySlots;
		std::vector<GpuObjectData> m_DirtyRecords;
		// This frame's placements: all of them, or the changed ones; and whether the motions upload and Place runs.
		bool m_AllPlacements = false;
		std::vector<std::uint32_t> m_DirtyPlacementSlots;
		std::vector<GpuObjectPlacement> m_DirtyPlacementRecords;
		bool m_UploadMotions = false;
		bool m_Places = false;
		float m_Alpha = 1.0f;
		std::uint64_t m_UploadedMotions = ~0ull;
		std::uint32_t m_ObjectCount = 0;
		std::uint32_t m_OutlineCount = 0;
		std::uint32_t m_GroupSlots = 0;
		std::uint32_t m_CommandCount = 0;
		std::uint32_t m_SpriteCommands = 0;
		std::uint64_t m_MeshRevision = 0;
		std::uint32_t m_MaterialCount = 0;
		bool m_AllMaterials = false;
		bool m_UploadValues = false;
		std::uint64_t m_UploadedValuesRevision = ~0ull;
		std::vector<std::uint32_t> m_MaterialSlots;
		std::vector<GpuMaterialData> m_MaterialRecords;
		// This frame's blended sprites, back to front, after the culled instance regions in the camera's Visible.
		std::vector<BlendEntry> m_BlendEntries;
		std::vector<std::uint32_t> m_BlendSlots;
		std::uint32_t m_BlendBase = 0;
		VulkanMeshPool::Ranges m_BlendMesh{};
		bool m_Full = false;
		// The object records upload whole: on a full upload, or when most of them changed.
		bool m_AllObjects = false;
		// Each object's box as of the last plan, by slot, while m_BoundsKnown; this frame's Changes.
		std::vector<ChangedBounds> m_ObjectBounds;
		bool m_BoundsKnown = false;
		std::vector<ChangedBounds> m_ChangedBounds;
		bool m_ChangedAll = true;
		bool m_ChangedReplaced = true;
		VkDeviceSize m_PlannedBytes = 0;

		// What the GPU holds after the last committed frame.
		const RenderWorld::State* m_UploadedWorld = nullptr;
		std::uint64_t m_UploadedGeneration = 0;
		// Set when the material buffer was replaced but the frame filling it has not been committed.
		bool m_PendingMaterials = true;
		// What the resident mesh table and templates were built from; a replaced buffer forgets.
		std::uint64_t m_UploadedLayout = ~0ull;
		std::uint64_t m_UploadedSharedLayout = ~0ull;
		std::uint64_t m_UploadedCounts = ~0ull;
		std::uint64_t m_UploadedMeshRevision = ~0ull;
		// Set when a buffer was replaced but the frame filling it has not been committed.
		bool m_PendingFull = true;
	};
}
