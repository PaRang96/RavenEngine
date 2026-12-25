#include "Renderer/Vulkan/VulkanLights.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include "Raven/Renderer/CameraView.hpp"
#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanFrameTimeline.hpp"
#include "Renderer/Vulkan/VulkanShaderModule.hpp"
#include "Renderer/Visibility.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace Raven
{
	namespace
	{
		// The shaders' shape numbers are the component's.
		static_assert(static_cast<std::uint32_t>(ECS::LocalLightShape::Point) == RAVEN_LIGHT_POINT &&
			static_cast<std::uint32_t>(ECS::LocalLightShape::Sphere) == RAVEN_LIGHT_SPHERE &&
			static_cast<std::uint32_t>(ECS::LocalLightShape::Spot) == RAVEN_LIGHT_SPOT &&
			static_cast<std::uint32_t>(ECS::LocalLightShape::Rect) == RAVEN_LIGHT_RECT);
		// LightClusters.comp.hlsl's group size.
		constexpr std::uint32_t ClusterGroup = 64;
		// A shadow view reaches a little past what it must cover, so the shading filter's texels near a tile's edge
		// stay inside the tile.
		constexpr float ShadowTileMargin = (LocalShadowTile * 0.5f) / (LocalShadowTile * 0.5f - RAVEN_LOCAL_SHADOW_TILE_MARGIN);
		static_assert(RAVEN_LOCAL_SHADOW_TILE_MARGIN >= RAVEN_SHADOW_FILTER_REACH);
		// The nearest a shadow view starts, in metres; nearer casters are kept by depth clamping where it exists.
		constexpr float ShadowNear = 0.05f;
		// Half the field of view a rect light's shadow covers along its forward axis.
		constexpr float RectShadowHalfAngle = 1.0472f;
		// The widest half-angle a spot's shadow can cover.
		constexpr float MaxSpotShadowHalfAngle = 1.3963f;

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

	VulkanLights::VulkanLights(const VulkanDevice& device, VulkanFrameTimeline& timeline, VkDescriptorSetLayout frameLayout, std::span<const std::uint32_t> words)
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
				m_Lights[slot] = std::make_unique<VulkanBuffer>(device, MaxLocalLights * sizeof(GpuLocalLight),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::Persistent);
				m_Decals[slot] = std::make_unique<VulkanBuffer>(device, MaxDecals * sizeof(GpuDecal),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VulkanBuffer::Mapping::Persistent);
				m_Ranges[slot] = std::make_unique<VulkanBuffer>(device, (ClusterCount + 1) * 4 * sizeof(std::uint32_t),
					VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VulkanBuffer::Mapping::DeviceLocal);
				m_Indices[slot] = std::make_unique<VulkanBuffer>(device,
					ClusterCount * (ClusterMaxLights + ClusterMaxDecals) * sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
					VulkanBuffer::Mapping::DeviceLocal);
				m_Matrices[slot] = std::make_unique<VulkanBuffer>(device, MaxShadowTiles * sizeof(Mat4),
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
			m_Decals[slot].reset();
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
		auto pipeline = std::make_shared<Pipeline>();
		pipeline->Device = m_Device;
		pipeline->Handle = CreateComputePipeline(m_DeviceOwner, m_Layout, words, "vkCreateComputePipelines (light clusters)");
		return pipeline;
	}

	void VulkanLights::PreparePipeline(std::span<const std::uint32_t> words, VulkanPipelineSwaps& swaps)
	{
		swaps.Add([this, next = CreatePipeline(words)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipeline));
			m_Pipeline = std::move(next);
		});
	}

	std::array<VkDescriptorBufferInfo, VulkanLights::BufferCount> VulkanLights::GetBuffers(std::size_t slot) const
	{
		return { VkDescriptorBufferInfo{ m_Lights.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Ranges.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Indices.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Matrices.at(slot)->Get(), 0, VK_WHOLE_SIZE },
			VkDescriptorBufferInfo{ m_Decals.at(slot)->Get(), 0, VK_WHOLE_SIZE } };
	}

	std::span<const VulkanLights::ShadowLight> VulkanLights::GetShadows(std::size_t slot) const
	{
		return std::span(m_Shadows.at(slot)).first(m_ShadowCounts.at(slot));
	}

	VulkanLights::Listed VulkanLights::Upload(std::size_t slot, std::span<const LocalLight> lights, std::span<const Decal> decals,
		const Mat4& view, const Mat4& viewProjection, Vec3 cameraPosition, std::uint32_t shadowedLights, std::uint32_t shadowTiles,
		const std::array<Vec3, 2>* reach)
	{
		// The lights whose reach touches the view, nearest first when there are more than the buffer holds; then, for
		// GI's probes (G4), the others whose reach touches the box their grids cover.
		const ViewFrustum frustum(viewProjection);
		m_Order.clear();
		m_Reaching.clear();
		for (std::uint32_t index = 0; index < lights.size(); ++index)
		{
			const auto& light = lights[index];
			const auto& planes = frustum.GetPlanes();
			bool inside = true;
			for (const auto& plane : planes)
				if (plane[0] * light.Position.X + plane[1] * light.Position.Y + plane[2] * light.Position.Z + plane[3] <
					-light.Range)
					inside = false;
			if (light.Lumens <= 0.0f)
				continue;
			const Vec3 offset = light.Position - cameraPosition;
			if (inside)
				m_Order.emplace_back(Dot(offset, offset), index);
			else if (reach)
			{
				// The box's nearest point to the light.
				const auto& [low, high] = *reach;
				const Vec3 nearest{ std::clamp(light.Position.X, low.X, high.X), std::clamp(light.Position.Y, low.Y, high.Y),
					std::clamp(light.Position.Z, low.Z, high.Z) };
				const Vec3 gap = light.Position - nearest;
				if (Dot(gap, gap) <= light.Range * light.Range)
					m_Reaching.emplace_back(Dot(offset, offset), index);
			}
		}
		if (m_Order.size() > MaxLocalLights)
		{
			std::nth_element(m_Order.begin(), m_Order.begin() + MaxLocalLights, m_Order.end());
			m_Order.resize(MaxLocalLights);
		}
		const std::size_t inView = m_Order.size();
		const std::size_t room = MaxLocalLights - inView;
		if (m_Reaching.size() > room)
		{
			std::nth_element(m_Reaching.begin(), m_Reaching.begin() + room, m_Reaching.end());
			m_Reaching.resize(room);
		}
		m_Order.insert(m_Order.end(), m_Reaching.begin(), m_Reaching.end());
		auto* records = reinterpret_cast<GpuLocalLight*>(m_Lights.at(slot)->GetMapped());
		Listed listed;
		listed.Count = static_cast<std::uint32_t>(inView);
		listed.Reaching = static_cast<std::uint32_t>(m_Order.size());
		listed.NearDepth = std::numeric_limits<float>::max();
		for (std::size_t written = 0; written < m_Order.size(); ++written)
		{
			const auto& light = lights[m_Order[written].second];
			// Its reach along the camera's forward axis, for the clusters, which list only the view's lights.
			if (written < inView)
			{
				const float depth = -(view(2, 0) * light.Position.X + view(2, 1) * light.Position.Y +
					view(2, 2) * light.Position.Z + view(2, 3));
				listed.NearDepth = std::min(listed.NearDepth, depth - light.Range);
				listed.FarDepth = std::max(listed.FarDepth, depth + light.Range);
			}
			GpuLocalLight record{};
			record.PositionRange = { light.Position.X, light.Position.Y, light.Position.Z, light.Range };
			// Point, sphere and spot: intensity in candela, as if the light shone everywhere, so a spot's cone does not
			// change its brightness. Rect: the luminance in cd/m² of a panel shining from one side.
			const bool rect = light.Shape == ECS::LocalLightShape::Rect;
			const float strength = rect ? light.Lumens / (std::numbers::pi_v<float> * std::max(light.Width * light.Height, 1.0e-6f)) :
				light.Lumens / (4.0f * std::numbers::pi_v<float>);
			record.Color = { light.Color.X * strength, light.Color.Y * strength, light.Color.Z * strength,
				std::bit_cast<float>(static_cast<std::uint32_t>(light.Shape)) };
			record.Forward = { light.Forward.X, light.Forward.Y, light.Forward.Z, rect ? light.Width * 0.5f : light.Radius };
			record.Right = { light.Right.X, light.Right.Y, light.Right.Z, light.Height * 0.5f };
			const float outer = std::cos(light.OuterAngle);
			const float inner = std::cos(light.InnerAngle);
			record.Cone = { outer, 1.0f / std::max(inner - outer, 1.0e-4f), 0.0f, 0.0f };
			std::memcpy(records + written, &record, sizeof(record));
		}

		// Shadows for the nearest of the view's lights that cast them (V6b).
		m_Casters.clear();
		for (std::uint32_t written = 0; written < inView; ++written)
		{
			const auto& light = lights[m_Order[written].second];
			if (light.CastShadows && light.Range > 2.0f * ShadowNear)
				m_Casters.emplace_back(m_Order[written].first, written);
		}
		const auto casters = std::min<std::size_t>(m_Casters.size(), std::min(shadowedLights, MaxShadowedLights));
		std::partial_sort(m_Casters.begin(), m_Casters.begin() + casters, m_Casters.end());
		auto* matrices = reinterpret_cast<Mat4*>(m_Matrices.at(slot)->GetMapped());
		auto& shadows = m_Shadows.at(slot);
		std::uint32_t shadowCount = 0;
		std::uint32_t tile = 0;
		for (std::size_t caster = 0; caster < casters; ++caster)
		{
			const auto written = m_Casters[caster].second;
			const auto& light = lights[m_Order[written].second];
			const bool cube = light.Shape == ECS::LocalLightShape::Point || light.Shape == ECS::LocalLightShape::Sphere;
			const std::uint32_t tiles = cube ? 6 : 1;
			if (tile + tiles > std::min(shadowTiles, MaxShadowTiles))
				break;
			// A sphere's own ball casts no shadow: its view starts at its surface.
			const float nearPlane = std::min(light.Shape == ECS::LocalLightShape::Sphere ? std::max(light.Radius, ShadowNear) : ShadowNear,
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
				const float half = light.Shape == ECS::LocalLightShape::Rect ? RectShadowHalfAngle :
					std::clamp(light.OuterAngle, 0.01f, MaxSpotShadowHalfAngle);
				tangent = std::tan(half) * ShadowTileMargin;
				const Mat4 matrix = PerspectiveVulkanRH(2.0f * std::atan(tangent), 1.0f, nearPlane, light.Range) *
					LookAtRH(light.Position, light.Position + light.Forward, light.Right);
				std::memcpy(matrices + tile, &matrix, sizeof(matrix));
				// The view's sides and far end; the vertex programs clip casters nearer the light than its near plane.
				const ViewFrustum shadowFrustum(matrix);
				const auto& planes = shadowFrustum.GetPlanes();
				for (std::uint32_t plane = 0; plane < 5; ++plane)
					shadow.Planes[plane] = { static_cast<float>(planes[plane][0]), static_cast<float>(planes[plane][1]),
						static_cast<float>(planes[plane][2]), static_cast<float>(planes[plane][3]) };
				shadow.PlaneCount = 5;
			}
			shadow.Position = light.Position;
			shadow.TexelPerMetre = 2.0f * tangent / static_cast<float>(LocalShadowTile);
			// The record names its first tile, plus one, and a texel's size per metre of distance.
			const Vec4 cone{ std::cos(light.OuterAngle), 1.0f / std::max(std::cos(light.InnerAngle) - std::cos(light.OuterAngle),
				1.0e-4f), std::bit_cast<float>(tile + 1), shadow.TexelPerMetre };
			std::memcpy(&records[written].Cone, &cone, sizeof(cone));
			tile += tiles;
		}
		m_ShadowCounts.at(slot) = shadowCount;
		listed.DecalCount = UploadDecals(slot, decals, frustum, view, cameraPosition, listed);
		return listed;
	}

	// The decals whose boxes touch the view (V8), the nearest MaxDecals when there are more, written in their sort
	// order so each cluster lists them lowest first and a higher order shades over a lower one.
	std::uint32_t VulkanLights::UploadDecals(std::size_t slot, std::span<const Decal> decals, const ViewFrustum& frustum,
		const Mat4& view, Vec3 cameraPosition, Listed& listed)
	{
		m_DecalBounds.clear();
		m_DecalOrder.clear();
		for (std::uint32_t index = 0; index < decals.size(); ++index)
		{
			const auto& world = decals[index].World;
			const Vec3 center{ world(0, 3), world(1, 3), world(2, 3) };
			const Vec3 x{ world(0, 0), world(1, 0), world(2, 0) };
			const Vec3 y{ world(0, 1), world(1, 1), world(2, 1) };
			const Vec3 z{ world(0, 2), world(1, 2), world(2, 2) };
			// The farthest corner of the box from its center.
			float radius = 0.0f;
			for (const Vec3 corner : { x + y + z, x - y + z, y - x + z, z - x - y })
				radius = std::max(radius, std::sqrt(Dot(corner, corner)) * 0.5f);
			m_DecalBounds.push_back({ center.X, center.Y, center.Z, radius });
			if (decals[index].Color.W <= 0.0f)
				continue;
			bool inside = true;
			for (const auto& plane : frustum.GetPlanes())
				if (plane[0] * center.X + plane[1] * center.Y + plane[2] * center.Z + plane[3] < -radius)
					inside = false;
			if (!inside)
				continue;
			const Vec3 offset = center - cameraPosition;
			m_DecalOrder.emplace_back(Dot(offset, offset), index);
		}
		if (m_DecalOrder.size() > MaxDecals)
		{
			std::nth_element(m_DecalOrder.begin(), m_DecalOrder.begin() + MaxDecals, m_DecalOrder.end());
			m_DecalOrder.resize(MaxDecals);
		}
		std::sort(m_DecalOrder.begin(), m_DecalOrder.end(), [decals](const auto& a, const auto& b)
		{
			const auto orderA = decals[a.second].SortOrder;
			const auto orderB = decals[b.second].SortOrder;
			return orderA != orderB ? orderA < orderB : a.second < b.second;
		});
		auto* records = reinterpret_cast<GpuDecal*>(m_Decals.at(slot)->GetMapped());
		std::uint32_t written = 0;
		for (const auto& [distance, index] : m_DecalOrder)
		{
			const auto& decal = decals[index];
			const auto& world = decal.World;
			// The inverse of the box's linear part is the transpose of its normal matrix; the gatherer rejected boxes
			// without one.
			Mat4 normal;
			if (!TryNormalMatrix(world, normal))
				continue;
			GpuDecal record{};
			for (std::size_t row = 0; row < 3; ++row)
			{
				const Vec3 axis{ normal(0, row), normal(1, row), normal(2, row) };
				record.WorldToDecal[row] = { axis.X, axis.Y, axis.Z,
					-(axis.X * world(0, 3) + axis.Y * world(1, 3) + axis.Z * world(2, 3)) };
			}
			record.Color = decal.Color;
			record.Bounds = m_DecalBounds[index];
			record.Picture = { std::bit_cast<float>(decal.Texture), decal.EmissiveLuminance, 0.0f, 0.0f };
			std::memcpy(records + written, &record, sizeof(record));
			++written;
			const auto& bounds = record.Bounds;
			const float depth = -(view(2, 0) * bounds.X + view(2, 1) * bounds.Y + view(2, 2) * bounds.Z + view(2, 3));
			listed.NearDepth = std::min(listed.NearDepth, depth - bounds.W);
			listed.FarDepth = std::max(listed.FarDepth, depth + bounds.W);
		}
		return written;
	}

	void VulkanLights::Record(VkCommandBuffer commands, std::size_t slot, VkDescriptorSet frameSet) const
	{
		const auto& vk = m_DeviceOwner.GetCommands();
		// The index counter starts at zero; earlier frames' shading has finished reading the slot's lists.
		vkCmdFillBuffer(commands, m_Ranges.at(slot)->Get(), ClusterCount * 4 * sizeof(std::uint32_t), sizeof(std::uint32_t), 0u);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_CLEAR_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR,
			VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR,
			VK_ACCESS_2_SHADER_READ_BIT_KHR | VK_ACCESS_2_SHADER_WRITE_BIT_KHR);
		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Pipeline->Handle);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, m_Layout, 0, 1, &frameSet, 0, nullptr);
		vkCmdDispatch(commands, (ClusterCount + ClusterGroup - 1) / ClusterGroup, 1, 1);
		RecordMemoryBarrier(vk, commands, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_WRITE_BIT_KHR,
			VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT_KHR);
	}
}
