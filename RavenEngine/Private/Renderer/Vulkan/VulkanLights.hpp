#pragma once

#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/SceneLighting.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "Renderer/Visibility.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"
#include "Renderer/Vulkan/VulkanBuffer.hpp"
#include "Renderer/Vulkan/VulkanDevice.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanPipelineSwaps.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Raven
{

	// The first GPU-scene view of the shadowed local lights, after the camera and the sun's cascades; as a pushed
	// view, the first tile's (RAVEN_FIRST_LOCAL_SHADOW_VIEW in Raven/Frame.hlsli).
	inline constexpr std::uint32_t FirstLocalShadowView = 1 + MaxShadowCascades;
	static_assert(FirstLocalShadowView == RAVEN_FIRST_LOCAL_SHADOW_VIEW);

	// The local lights of a frame and their clusters (docs/VisualQualityDesign.md, V6). The lights touching the
	// camera's view, at most MaxLocalLights and the nearest first, go to the slot's mapped light buffer; a compute
	// pass then lists, for each cell of a 16 x 9 grid of tiles cut into 24 depth slices, the lights whose range
	// reaches it, so each pixel shades only its own cell's lights (clustered forward shading: Olsson 2012; Doom 2016,
	// Godot 4). The light, range and index buffers are the frame set's bindings 1 to 3.
	//
	// Decals (V8): the boxes touching the view, at most MaxDecals and the nearest first, go to the slot's mapped decal
	// buffer (binding 5) in their sort order, and the same pass lists each cluster's decals after its lights.
	//
	// Shadows (V6b): the nearest of the listed lights that cast shadows, as many as the quality tier allows (V10) and at
	// most MaxShadowedLights, get tiles of the local
	// shadow atlas, six cube faces for a point or sphere light and one view for a spot or rect, whose world-to-clip
	// matrices are the frame set's binding 4. A light's record names its first tile.
	class VulkanLights
	{
	public:
		static constexpr std::size_t FrameSlots = FramesInFlight;
		// The frame set's bindings from 1: lights, cluster ranges, indices, shadow matrices and decals.
		static constexpr std::uint32_t BufferCount = 5;

		// A light whose shadow the frame draws: its tiles, and the planes, (x, y, z, w) with casters where
		// dot + w >= 0, of the space its casters can occupy.
		struct ShadowLight
		{
			std::uint32_t FirstTile = 0;
			std::uint32_t TileCount = 0;
			std::array<Vec4, 6> Planes{};
			std::uint32_t PlaneCount = 0;
			// Where its view looks from, and the metres one texel covers at a distance of one.
			Vec3 Position{};
			float TexelPerMetre = 0.0f;
		};

		VulkanLights(const VulkanDevice& device, VulkanFrameTimeline& timeline,
			VkDescriptorSetLayout frameLayout, std::span<const std::uint32_t> words);
		~VulkanLights();

		static ShaderInterface GetInterface();
		// Builds the pipeline and adds its swap; frames in flight keep the previous one (R3).
		void PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps);

		// The frame set's bindings 1 to BufferCount for a slot.
		std::array<VkDescriptorBufferInfo, BufferCount> GetBuffers(std::size_t slot) const;
		// The listed lights and decals and the view depths, in metres, between which they reach.
		struct Listed
		{
			// The lights that reach the view, which the clusters list; then all the buffer holds, with those reaching
			// only the probes' box (G4).
			std::uint32_t Count = 0;
			std::uint32_t Reaching = 0;
			std::uint32_t DecalCount = 0;
			float NearDepth = 0.0f;
			float FarDepth = 0.0f;
		};
		// Writes the lights and decals that reach the camera's frustum into the slot's buffers, and the shadow tiles of
		// the nearest lights that cast shadows: at most shadowedLights of them (up to MaxShadowedLights) in at most
		// shadowTiles tiles. With reach (a box's low and high corners, GI's probes), the other lights that reach the box
		// follow in the buffer. The slot's previous frame has completed.
		Listed Upload(std::size_t slot, std::span<const LocalLight> lights, std::span<const Decal> decals, const Mat4& view,
			const Mat4& viewProjection, Vec3 cameraPosition, std::uint32_t shadowedLights, std::uint32_t shadowTiles,
			const std::array<Vec3, 2>* reach = nullptr);
		// The lights whose shadows the slot's frame draws, after its Upload.
		std::span<const ShadowLight> GetShadows(std::size_t slot) const;
		// Outside rendering, before the scene pass: lists each cluster's lights and decals. frameSet is the slot's frame
		// set.
		void Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet frameSet) const;

		VulkanLights(const VulkanLights&) = delete;
		VulkanLights& operator=(const VulkanLights&) = delete;

	private:
		struct Pipeline;
		std::shared_ptr<const Pipeline> CreatePipeline(std::span<const std::uint32_t> words) const;
		std::uint32_t UploadDecals(std::size_t slot, std::span<const Decal> decals, const ViewFrustum& frustum, const Mat4& view,
			Vec3 cameraPosition, Listed& listed);
		void Destroy() noexcept;

		const VulkanDevice& m_DeviceOwner;
		VulkanFrameTimeline& m_Timeline;
		VkDevice m_Device = VK_NULL_HANDLE;
		VkPipelineLayout m_Layout = VK_NULL_HANDLE;
		std::shared_ptr<const Pipeline> m_Pipeline;
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Lights;
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Decals;
		// Per cluster its first light index and count and its first decal index and count; one more element's first
		// word counts the indices written.
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Ranges;
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Indices;
		// Each shadow tile's world-to-clip matrix.
		std::array<std::unique_ptr<VulkanBuffer>, FrameSlots> m_Matrices;
		std::array<std::array<ShadowLight, MaxShadowedLights>, FrameSlots> m_Shadows{};
		std::array<std::uint32_t, FrameSlots> m_ShadowCounts{};
		std::vector<std::pair<float, std::uint32_t>> m_Order;
		std::vector<std::pair<float, std::uint32_t>> m_Reaching;
		std::vector<std::pair<float, std::uint32_t>> m_Casters;
		// The decals in view: their squared distance from the camera and their index.
		std::vector<std::pair<float, std::uint32_t>> m_DecalOrder;
		// Each decal's bounding sphere, center and radius.
		std::vector<Vec4> m_DecalBounds;
	};
}
