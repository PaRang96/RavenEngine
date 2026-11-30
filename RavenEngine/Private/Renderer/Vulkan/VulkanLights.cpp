#include "Renderer/Vulkan/VulkanLights.hpp"

#include "Raven/Renderer/CameraView.hpp"
#include "Renderer/Vulkan/LitShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanPhysicalDevice.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"
#include "Renderer/Visibility.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		constexpr float Pi = 3.14159265f;
		// LightClusters.comp.hlsl's group size.
		constexpr std::uint32_t ClusterGroup = 64;
		// A shadow view reaches a little past what it must cover, so the shading filter's texels near a tile's edge
		// stay inside the tile.
		constexpr float ShadowTileMargin = (LocalShadowTile * 0.5f) / (LocalShadowTile * 0.5f - 4.0f);
		// The nearest a shadow view starts, in metres; nearer casters are kept by depth clamping where it exists.
		constexpr float ShadowNear = 0.05f;
		// Half the field of view a rect light's shadow covers along its forward axis.
		constexpr float RectShadowHalfAngle = 1.0472f;
		// The widest half-angle a spot's shadow can cover.
		constexpr float MaxSpotShadowHalfAngle = 1.3963f;

		void Barrier(const VulkanDeviceCommands& vk, VkCommandBuffer commands, VkPipelineStageFlags2KHR sourceStages,
			VkAccessFlags2KHR sourceAccess, VkPipelineStageFlags2KHR destinationStages, VkAccessFlags2KHR destinationAccess)
		{
			VkMemoryBarrier2KHR barrier{};
			barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2_KHR;
			barrier.srcStageMask = sourceStages;
			barrier.srcAccessMask = sourceAccess;
			barrier.dstStageMask = destinationStages;
			barrier.dstAccessMask = destinationAccess;
			VkDependencyInfoKHR dependency{};
			dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
			dependency.memoryBarrierCount = 1;
			dependency.pMemoryBarriers = &barrier;
			vk.PipelineBarrier2(commands, &dependency);
		}
	}

	struct VulkanLights::Pipeline
	{
		VkDevice Device = VK_NULL_HANDLE;
		VkPipeline Handle = VK_NULL_HANDLE;

		~Pipeline()
		{
			if (Handle != VK_NULL_HANDLE)
				vkDestroyPipeline(Device, Handle, nullptr);
		}
	};

	VulkanLights::VulkanLights(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		VulkanFrameTimeline& timeline, VkDescriptorSetLayout frameLayout, std::span<const std::uint32_t> words)
		: m_DeviceOwner(device), m_Timeline(timeline), m_Device(device.Get())
	{
		try
		{
			// The frame set at set 0, as the lit pipelines have it at set 1.
			VkPipelineLayoutCreateInfo layout{};
			layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
			layout.setLayoutCount = 1;
			layout.pSetLayouts = &frameLayout;
			CheckVulkanResult(vkCreatePipelineLayout(m_Device, &layout, nullptr, &m_Layout), "vkCreatePipelineLayout (light clusters)");
			for (std::size_t slot = 0; slot < FrameSlots; ++slot)
			{
				m_Lights[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice, MaxLocalLights * sizeof(GpuLocalLight),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::Persistent);
				m_Ranges[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice, (ClusterCount + 1) * 2 * sizeof(std::uint32_t),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VulkanBuffer::Mapping::DeviceLocal);
				m_Indices[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice,
					ClusterCount * ClusterMaxLights * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
					VulkanBuffer::Mapping::DeviceLocal);
				m_Matrices[slot] = std::make_unique<VulkanBuffer>(device, physicalDevice, MaxShadowTiles * sizeof(Mat4),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::Persistent);
			}
			m_Pipeline = CreatePipeline(words);
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	VulkanLights::~VulkanLights()
	{
		Destroy();
	}

	void VulkanLights::Destroy() noexcept
	{
		m_Pipeline.reset();
		for (std::size_t slot = 0; slot < FrameSlots; ++slot)
		{
			m_Lights[slot].reset();
			m_Ranges[slot].reset();
			m_Indices[slot].reset();
			m_Matrices[slot].reset();
		}
		if (m_Layout != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_Device, m_Layout, nullptr);
		m_Layout = VK_NULL_HANDLE;
	}

	ShaderInterface VulkanLights::GetInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Compute;
		result.Buffers.push_back({ 0, 0, 0, FrameOffsets() });
		for (auto& buffer : LocalLightBuffers(0))
			result.Buffers.push_back(std::move(buffer));
		result.LocalSize = { ClusterGroup, 1, 1 };
		return result;
	}

	std::shared_ptr<const VulkanLights::Pipeline> VulkanLights::CreatePipeline(std::span<const std::uint32_t> words) const
	{
		const VulkanShaderModule module(m_DeviceOwner, words);
		VkComputePipelineCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
		info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
		info.stage.module = module.Get();
		info.stage.pName = "CSMain";
		info.layout = m_Layout;
		auto pipeline = std::make_shared<Pipeline>();
		pipeline->Device = m_Device;
		CheckVulkanResult(vkCreateComputePipelines(m_Device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline->Handle),
			"vkCreateComputePipelines (light clusters)");
		return pipeline;
	}

	void VulkanLights::ReplacePipeline(std::span<const std::uint32_t> words)
	{
		auto next = CreatePipeline(words);
		m_Timeline.Retire(std::move(m_Pipeline));
		m_Pipeline = std::move(next);
	}

	std::array<VkDescriptorBufferInfo, 4> VulkanLights::GetBuffers(std::size_t slot) const
	{
		return { VkDescriptorBufferInfo{ m_Lights.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Ranges.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Indices.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Matrices.at(slot)->Get(), 0, VK_WHOLE_SIZE } };
	}

	std::span<const VulkanLights::ShadowLight> VulkanLights::GetShadows(std::size_t slot) const
	{
		return std::span(m_Shadows.at(slot)).first(m_ShadowCounts.at(slot));
	}

	VulkanLights::Listed VulkanLights::Upload(std::size_t slot, std::span<const LocalLight> lights, const Mat4& view,
		const Mat4& viewProjection, Vec3 cameraPosition)
	{
		// The lights whose reach touches the view, nearest first when there are more than the buffer holds.
		const ViewFrustum frustum(viewProjection);
		m_Order.clear();
		for (std::uint32_t index = 0; index < lights.size(); ++index)
		{
			const auto& light = lights[index];
			const auto& planes = frustum.GetPlanes();
			bool inside = true;
			for (const auto& plane : planes)
				if (plane[0] * light.Position.X + plane[1] * light.Position.Y + plane[2] * light.Position.Z + plane[3] <
					-light.Range)
					inside = false;
			if (!inside || light.Lumens <= 0.0f)
				continue;
			const Vec3 offset = light.Position - cameraPosition;
			m_Order.emplace_back(Dot(offset, offset), index);
		}
		if (m_Order.size() > MaxLocalLights)
		{
			std::nth_element(m_Order.begin(), m_Order.begin() + MaxLocalLights, m_Order.end());
			m_Order.resize(MaxLocalLights);
		}
		auto* records = reinterpret_cast<GpuLocalLight*>(m_Lights.at(slot)->GetMapped());
		Listed listed;
		listed.Count = static_cast<std::uint32_t>(m_Order.size());
		listed.NearDepth = std::numeric_limits<float>::max();
		for (std::size_t written = 0; written < m_Order.size(); ++written)
		{
			const auto& light = lights[m_Order[written].second];
			// Its reach along the camera's forward axis.
			const float depth = -(view(2, 0) * light.Position.X + view(2, 1) * light.Position.Y +
				view(2, 2) * light.Position.Z + view(2, 3));
			listed.NearDepth = std::min(listed.NearDepth, depth - light.Range);
			listed.FarDepth = std::max(listed.FarDepth, depth + light.Range);
			GpuLocalLight record{};
			record.PositionRange = { light.Position.X, light.Position.Y, light.Position.Z, light.Range };
			// Point, sphere and spot: intensity in candela, as if the light shone everywhere, so a spot's cone does not
			// change its brightness. Rect: the luminance in cd/m² of a panel shining from one side.
			const bool rect = light.Shape == 3;
			const float strength = rect ? light.Lumens / (Pi * std::max(light.Width * light.Height, 1.0e-6f)) :
				light.Lumens / (4.0f * Pi);
			record.Color = { light.Color.X * strength, light.Color.Y * strength, light.Color.Z * strength,
				std::bit_cast<float>(light.Shape) };
			record.Forward = { light.Forward.X, light.Forward.Y, light.Forward.Z, rect ? light.Width * 0.5f : light.Radius };
			record.Right = { light.Right.X, light.Right.Y, light.Right.Z, light.Height * 0.5f };
			const float outer = std::cos(light.OuterAngle);
			const float inner = std::cos(light.InnerAngle);
			record.Cone = { outer, 1.0f / std::max(inner - outer, 1.0e-4f), 0.0f, 0.0f };
			std::memcpy(records + written, &record, sizeof(record));
		}

		// Shadows for the nearest listed lights that cast them (V6b).
		m_Casters.clear();
		for (std::uint32_t written = 0; written < m_Order.size(); ++written)
		{
			const auto& light = lights[m_Order[written].second];
			if (light.CastShadows && light.Range > 2.0f * ShadowNear)
				m_Casters.emplace_back(m_Order[written].first, written);
		}
		const auto casters = std::min<std::size_t>(m_Casters.size(), MaxShadowedLights);
		std::partial_sort(m_Casters.begin(), m_Casters.begin() + casters, m_Casters.end());
		auto* matrices = reinterpret_cast<Mat4*>(m_Matrices.at(slot)->GetMapped());
		auto& shadows = m_Shadows.at(slot);
		std::uint32_t shadowCount = 0;
		std::uint32_t tile = 0;
		for (std::size_t caster = 0; caster < casters; ++caster)
		{
			const auto written = m_Casters[caster].second;
			const auto& light = lights[m_Order[written].second];
			const bool cube = light.Shape == 0 || light.Shape == 1;
			const std::uint32_t tiles = cube ? 6 : 1;
			if (tile + tiles > MaxShadowTiles)
				break;
			// A sphere's own ball casts no shadow: its view starts at its surface.
			const float nearPlane = std::min(light.Shape == 1 ? std::max(light.Radius, ShadowNear) : ShadowNear,
				light.Range * 0.5f);
			auto& shadow = shadows[shadowCount++];
			shadow.FirstTile = tile;
			shadow.TileCount = tiles;
			float tangent = ShadowTileMargin;
			if (cube)
			{
				// Faces +X, -X, +Y, -Y, +Z, -Z, as the shading picks them by the major axis.
				const Mat4 projection = PerspectiveVulkanRH(2.0f * std::atan(tangent), 1.0f, nearPlane, light.Range);
				static constexpr std::array<Vec3, 6> directions{ { { 1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f },
					{ 0.0f, 1.0f, 0.0f }, { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f } } };
				for (std::uint32_t face = 0; face < 6; ++face)
				{
					const Vec3 up = face < 4 ? Vec3{ 0.0f, 0.0f, 1.0f } : Vec3{ 0.0f, 1.0f, 0.0f };
					const Mat4 matrix = projection * LookAtRH(light.Position, light.Position + directions[face], up);
					std::memcpy(matrices + tile + face, &matrix, sizeof(matrix));
				}
				// Casters lie within the light's reach.
				const auto& p = light.Position;
				const float r = light.Range;
				shadow.Planes = { { { 1.0f, 0.0f, 0.0f, r - p.X }, { -1.0f, 0.0f, 0.0f, r + p.X },
					{ 0.0f, 1.0f, 0.0f, r - p.Y }, { 0.0f, -1.0f, 0.0f, r + p.Y },
					{ 0.0f, 0.0f, 1.0f, r - p.Z }, { 0.0f, 0.0f, -1.0f, r + p.Z } } };
				shadow.PlaneCount = 6;
			}
			else
			{
				// A spot covers its cone; a rect, which lights its whole front, a wide cone along its forward axis.
				const float half = light.Shape == 3 ? RectShadowHalfAngle :
					std::clamp(light.OuterAngle, 0.01f, MaxSpotShadowHalfAngle);
				tangent = std::tan(half) * ShadowTileMargin;
				const Mat4 matrix = PerspectiveVulkanRH(2.0f * std::atan(tangent), 1.0f, nearPlane, light.Range) *
					LookAtRH(light.Position, light.Position + light.Forward, light.Right);
				std::memcpy(matrices + tile, &matrix, sizeof(matrix));
				// The view's sides and far end; casters nearer the light than its near plane still cast.
				const auto& planes = ViewFrustum(matrix).GetPlanes();
				for (std::uint32_t plane = 0; plane < 5; ++plane)
					shadow.Planes[plane] = { static_cast<float>(planes[plane][0]), static_cast<float>(planes[plane][1]),
						static_cast<float>(planes[plane][2]), static_cast<float>(planes[plane][3]) };
				shadow.PlaneCount = 5;
			}
			// The record names its first tile, plus one, and a texel's size per metre of distance.
			const Vec4 cone{ std::cos(light.OuterAngle), 1.0f / std::max(std::cos(light.InnerAngle) - std::cos(light.OuterAngle),
				1.0e-4f), std::bit_cast<float>(tile + 1), 2.0f * tangent / static_cast<float>(LocalShadowTile) };
			std::memcpy(&records[written].Cone, &cone, sizeof(cone));
			tile += tiles;
		}
		m_ShadowCounts.at(slot) = shadowCount;
		return listed;
	}

	void VulkanLights::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet frameSet) const
	{
		const auto& vk = m_DeviceOwner.GetCommands();
		// The index counter starts at zero; earlier frames' shading has finished reading the slot's lists.
		vkCmdFillBuffer(commands, m_Ranges.at(slot)->Get(), ClusterCount * 2 * sizeof(std::uint32_t), sizeof(std::uint32_t), 0u);
		Barrier(vk, commands, VK_PIPELINE_STAGE_2_CLEAR_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline->Handle);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, 1, &frameSet, 0, nullptr);
		vkCmdDispatch(commands, (ClusterCount + ClusterGroup - 1) / ClusterGroup, 1, 1);
		Barrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR);
	}
}
