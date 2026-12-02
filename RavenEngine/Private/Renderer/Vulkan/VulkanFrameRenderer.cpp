#include "Renderer/Vulkan/VulkanFrameRenderer.hpp"
#include "Renderer/Vulkan/LitShaderInterfaces.hpp"
#include "Renderer/Vulkan/VulkanTextureDescriptors.hpp"
#include "Core/FrameTrace.hpp"
#include "Raven/Renderer/LightUnits.hpp"
#include "Renderer/Visibility.hpp"

#include "Renderer/Vulkan/VulkanCommands.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace Raven
{
	namespace
	{
		// Ambient occlusion's reach in metres (docs/VisualQualityDesign.md, V7): occluders within it darken a
		// surface's ambient light, the scale of corners, furniture and a unit's footprint. The quality settings
		// (V10) may change it.
		constexpr float AmbientRadius = 1.0f;

		// The inverse of a 4 x 4 matrix by cofactors, in double precision; identity for a singular one.
		Mat4 InverseMatrix(const Mat4& matrix)
		{
			std::array<double, 16> m{};
			for (std::size_t column = 0; column < 4; ++column)
				for (std::size_t row = 0; row < 4; ++row)
					m[column * 4 + row] = matrix(row, column);
			std::array<double, 16> inverse{};
			inverse[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
			inverse[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
			inverse[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
			inverse[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
			inverse[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
			inverse[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
			inverse[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
			inverse[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
			inverse[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
			inverse[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
			inverse[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
			inverse[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
			inverse[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
			inverse[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
			inverse[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
			inverse[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
			const double determinant = m[0] * inverse[0] + m[1] * inverse[4] + m[2] * inverse[8] + m[3] * inverse[12];
			if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-30)
				return Mat4::Identity();
			Mat4 result;
			for (std::size_t column = 0; column < 4; ++column)
				for (std::size_t row = 0; row < 4; ++row)
					result(row, column) = static_cast<float>(inverse[column * 4 + row] / determinant);
			return result;
		}


		// Depth-only formats keep a stencil contract out of the scene pass. The first one the device can
		// attach; D32 keeps reverse-Z precise (T5).
		VkFormat SelectDepthFormat(const VulkanPhysicalDevice& physicalDevice)
		{
			for (const auto format : { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM })
			{
				VkFormatProperties properties{};
				vkGetPhysicalDeviceFormatProperties(physicalDevice.Handle, format, &properties);
				if ((properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0)
					return format;
			}
			throw std::runtime_error("No supported depth attachment format");
		}

		// A swapchain format that stores values as written needs the output pass to encode sRGB.
		bool StoresEncodedSrgb(VkFormat format) noexcept
		{
			return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB ||
				format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
		}
	}

	VulkanFrameRenderer::LitPipelineFactory::LitPipelineFactory(const VulkanDevice& device,
		VkFormat colorFormat, VkFormat depthFormat, VkDescriptorSetLayout textureLayout,
		VkDescriptorSetLayout frameLayout, VkDescriptorSetLayout sceneLayout, bool lines, bool depthClamp)
		: m_Device(device), m_ColorFormat(colorFormat), m_DepthFormat(depthFormat), m_TextureLayout(textureLayout),
		  m_FrameLayout(frameLayout), m_SceneLayout(sceneLayout), m_Lines(lines), m_DepthClamp(depthClamp)
	{
	}

	std::shared_ptr<const VulkanFrameRenderer::LitPipelines> VulkanFrameRenderer::LitPipelineFactory::Create(
		const LitShaders& shaders) const
	{
		const auto create = [&](std::span<const std::uint32_t> fragment, VulkanColorPipeline::Mode mode, bool cutout = false)
		{
			return std::make_shared<const VulkanColorPipeline>(m_Device, m_ColorFormat, SceneMotionFormat, m_DepthFormat,
				m_TextureLayout,
				m_FrameLayout, m_SceneLayout, shaders.Vertex, fragment, LitVertexInterface().Inputs, mode, cutout);
		};
		auto pipelines = std::make_shared<LitPipelines>();
		pipelines->Shaded = create(shaders.Shaded, VulkanColorPipeline::Mode::Prepassed);
		pipelines->ShadedCutout = create(shaders.Shaded, VulkanColorPipeline::Mode::Fill, true);
		pipelines->Unlit = create(shaders.Unlit, VulkanColorPipeline::Mode::Fill);
		pipelines->Normals = create(shaders.Normals, VulkanColorPipeline::Mode::Fill);
		if (m_Lines)
			pipelines->Lines = create(shaders.Wireframe, VulkanColorPipeline::Mode::Lines);
		// The shadow atlas has the scene's depth format.
		pipelines->Shadow = std::make_shared<const VulkanColorPipeline>(m_Device, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
			m_DepthFormat,
			m_TextureLayout, m_FrameLayout, m_SceneLayout, shaders.ShadowVertex, std::span<const std::uint32_t>{},
			ShadowVertexInterface().Inputs, VulkanColorPipeline::Mode::Shadow, false, m_DepthClamp);
		pipelines->ShadowCutout = std::make_shared<const VulkanColorPipeline>(m_Device, VK_FORMAT_UNDEFINED,
			VK_FORMAT_UNDEFINED, m_DepthFormat,
			m_TextureLayout, m_FrameLayout, m_SceneLayout, shaders.ShadowVertex, shaders.Shadow,
			ShadowVertexInterface().Inputs, VulkanColorPipeline::Mode::Shadow, false, m_DepthClamp);
		// The depth prepass runs the lit vertex program itself, so the shaded pass meets exactly the depth it wrote.
		pipelines->Depth = std::make_shared<const VulkanColorPipeline>(m_Device, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED,
			m_DepthFormat, m_TextureLayout, m_FrameLayout, m_SceneLayout, shaders.Vertex, std::span<const std::uint32_t>{},
			LitVertexInterface().Inputs, VulkanColorPipeline::Mode::Depth);
		return pipelines;
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterialDepth(
		std::span<const std::uint32_t> vertex) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, m_DepthFormat,
			m_TextureLayout, m_FrameLayout, m_SceneLayout, vertex, std::span<const std::uint32_t>{}, LitVertexInterface().Inputs,
			VulkanColorPipeline::Mode::Depth);
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterialShadow(
		std::span<const std::uint32_t> vertex) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device, VK_FORMAT_UNDEFINED, VK_FORMAT_UNDEFINED, m_DepthFormat,
			m_TextureLayout,
			m_FrameLayout, m_SceneLayout, vertex, std::span<const std::uint32_t>{}, LitVertexInterface().Inputs,
			VulkanColorPipeline::Mode::Shadow, false, m_DepthClamp);
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterial(
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device, m_ColorFormat, SceneMotionFormat, m_DepthFormat,
			m_TextureLayout,
			m_FrameLayout, m_SceneLayout, vertex, fragment, LitVertexInterface().Inputs, VulkanColorPipeline::Mode::Prepassed);
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateSprite(
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment, VulkanColorPipeline::Mode mode,
		bool cutout) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device, m_ColorFormat, SceneMotionFormat, m_DepthFormat,
			m_TextureLayout,
			m_FrameLayout, m_SceneLayout, vertex, fragment, SpriteVertexInterface().Inputs, mode, cutout);
	}

	VulkanFrameRenderer::LitPipelineFactory VulkanFrameRenderer::GetLitPipelineFactory() const
	{
		return { m_DeviceOwner, SceneColorFormat, m_DepthFormat, m_Bindless.GetBindlessLayout(), m_FrameLayout,
			m_Scene.GetLayout(), m_PhysicalDevice.FillModeNonSolid, m_PhysicalDevice.DepthClamp };
	}

	VulkanFrameRenderer::Pipelines VulkanFrameRenderer::GetPipelines() const
	{
		return { m_LitPipelines, m_SpritePipelines, m_DebugLines, m_Overlay, m_ToneMap, m_Temporal, m_Smaa, m_Sky,
			m_AntiAliasing.Mode, m_OutputFormat, m_DepthFormat };
	}

	bool VulkanFrameRenderer::IsCurrent(const LitPipelineFactory& factory) const noexcept
	{
		// A pipeline built before a resize stays valid while the attachment formats match.
		return factory.m_ColorFormat == SceneColorFormat && factory.m_DepthFormat == m_DepthFormat;
	}

	void VulkanFrameRenderer::UseLitPipelines(std::shared_ptr<const LitPipelines> pipelines) noexcept
	{
		// Submitted frames may still use the previous pipelines (R3).
		m_Timeline.Retire(std::move(m_LitPipelines));
		m_LitPipelines = std::move(pipelines);
	}

	void VulkanFrameRenderer::ReplaceSpritePipelines(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		using Mode = VulkanColorPipeline::Mode;
		const auto factory = GetLitPipelineFactory();
		auto candidate = std::make_shared<SpritePipelines>();
		candidate->Opaque = factory.CreateSprite(vertex, fragment, Mode::Fill, false);
		candidate->Cutout = factory.CreateSprite(vertex, fragment, Mode::Fill, true);
		candidate->Blend = factory.CreateSprite(vertex, fragment, Mode::Blend, false);
		// Submitted frames may still draw with the previous pipelines (R3).
		m_Timeline.Retire(std::move(m_SpritePipelines));
		m_SpritePipelines = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceDebugLinePipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		auto candidate = std::make_shared<const VulkanDebugLinePipeline>(m_DeviceOwner, SceneColorFormat, SceneMotionFormat,
			m_DepthFormat,
			m_FrameLayout, vertex, fragment);
		m_Timeline.Retire(std::move(m_DebugLines));
		m_DebugLines = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceOverlayPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		// The overlay draws in display space on the swapchain image, after the output pass's tone map.
		auto candidate = std::make_shared<const VulkanOverlayPipeline>(m_DeviceOwner, m_OutputFormat, VK_FORMAT_UNDEFINED,
			m_Bindless.GetBindlessLayout(), vertex, fragment);
		m_Timeline.Retire(std::move(m_Overlay));
		m_Overlay = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceToneMapPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		auto candidate = std::make_shared<const VulkanToneMapPipeline>(m_DeviceOwner, GetToneMapFormat(),
			m_Bindless.GetBindlessLayout(), vertex, fragment);
		m_Timeline.Retire(std::move(m_ToneMap));
		m_ToneMap = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceSkyPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		// Inside the scene pass: the scene's color, motion and depth.
		auto candidate = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, SceneColorFormat,
			m_Bindless.GetBindlessLayout(), vertex, fragment, static_cast<std::uint32_t>(sizeof(SkyConstants)), "sky",
			VulkanFullscreenPipeline::SceneTargets{ SceneMotionFormat, m_DepthFormat, m_FrameLayout });
		m_Timeline.Retire(std::move(m_Sky));
		m_Sky = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceSmaaPipelines(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> edges, std::span<const std::uint32_t> weights, std::span<const std::uint32_t> blend)
	{
		const auto layout = m_Bindless.GetBindlessLayout();
		constexpr auto bytes = static_cast<std::uint32_t>(sizeof(SmaaConstants));
		auto candidate = std::make_shared<SmaaPipelines>();
		candidate->Edges = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, VK_FORMAT_R8G8_UNORM, layout,
			vertex, edges, bytes, "SMAA edges");
		candidate->Weights = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, VK_FORMAT_R8G8B8A8_UNORM,
			layout, vertex, weights, bytes, "SMAA weights");
		candidate->Blend = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, m_OutputFormat, layout, vertex,
			blend, bytes, "SMAA blend");
		m_Timeline.Retire(std::move(m_Smaa));
		m_Smaa = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceTemporalPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		// The resolved image keeps the scene's HDR format.
		auto candidate = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, SceneColorFormat,
			m_Bindless.GetBindlessLayout(), vertex, fragment, static_cast<std::uint32_t>(sizeof(TemporalConstants)),
			"temporal anti-aliasing");
		m_Timeline.Retire(std::move(m_Temporal));
		m_Temporal = std::move(candidate);
	}

	VulkanFrameRenderer::VulkanFrameRenderer(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		const VulkanSwapchain& swapchain, std::uint32_t graphicsFamily, VulkanTextureDescriptors& bindless,
		VkDescriptorSetLayout frameLayout, VulkanGpuScene& scene, VulkanDepthRange& depthRange,
		VulkanEnvironment& environment, VulkanExposure& exposure, VulkanLights& lights, VulkanAmbientOcclusion& ambient,
		const Shaders& shaders,
		VulkanFrameTimeline& timeline, std::uint32_t shadowResolution, const AntiAliasingSetup& antiAliasing,
		const Pipelines* reuse)
		: m_DeviceOwner(device), m_PhysicalDevice(physicalDevice), m_Timeline(timeline), m_Bindless(bindless),
		  m_Device(device.Get()), m_FrameLayout(frameLayout), m_Scene(scene), m_DepthRange(depthRange),
		  m_Environment(environment), m_Exposure(exposure), m_Lights(lights), m_Ambient(ambient),
		  m_Extent(swapchain.GetExtent()),
		  m_ShadowResolution(shadowResolution), m_AntiAliasing(antiAliasing)
	{
		if (m_Device == VK_NULL_HANDLE || swapchain.Get() == VK_NULL_HANDLE ||
			swapchain.GetImageViews().empty() || m_Extent.width == 0 || m_Extent.height == 0 || shadowResolution == 0)
			throw std::runtime_error("A drawable swapchain is required for the frame renderer");

		try
		{
			// The camera, each shadow cascade and each shadowed local light cull into their own commands (T3, V6b).
			m_Scene.ReserveViews(FirstLocalShadowView + MaxShadowedLights);
			m_OutputFormat = swapchain.GetFormat();
			m_DepthFormat = SelectDepthFormat(physicalDevice);
			if (reuse && reuse->Lit && reuse->Sprites && reuse->DebugLines && reuse->Overlay && reuse->ToneMap && reuse->Temporal &&
				reuse->Smaa && reuse->Sky && reuse->Smoothing == m_AntiAliasing.Mode &&
				reuse->OutputFormat == m_OutputFormat && reuse->DepthFormat == m_DepthFormat)
			{
				// Resizing keeps the attachment formats, so the existing pipelines remain valid.
				m_LitPipelines = reuse->Lit;
				m_SpritePipelines = reuse->Sprites;
				m_DebugLines = reuse->DebugLines;
				m_Overlay = reuse->Overlay;
				m_ToneMap = reuse->ToneMap;
				m_Temporal = reuse->Temporal;
				m_Smaa = reuse->Smaa;
				m_Sky = reuse->Sky;
			}
			else
			{
				UseLitPipelines(GetLitPipelineFactory().Create(shaders.Lit));
				ReplaceSpritePipelines(shaders.SpriteVertex, shaders.SpriteFragment);
				ReplaceDebugLinePipeline(shaders.DebugLineVertex, shaders.DebugLineFragment);
				ReplaceOverlayPipeline(shaders.OverlayVertex, shaders.OverlayFragment);
				ReplaceToneMapPipeline(shaders.ToneMapVertex, shaders.ToneMapFragment);
				ReplaceTemporalPipeline(shaders.ToneMapVertex, shaders.TemporalFragment);
				ReplaceSmaaPipelines(shaders.ToneMapVertex, shaders.SmaaEdgesFragment, shaders.SmaaWeightsFragment,
					shaders.SmaaBlendFragment);
				ReplaceSkyPipeline(shaders.ToneMapVertex, shaders.SkyFragment);
			}

			m_ImageCount = swapchain.GetImages().size();
			if (m_ImageCount != swapchain.GetImageViews().size())
				throw std::runtime_error("Swapchain images and views do not match");
			BuildGraph(swapchain);

			VkCommandPoolCreateInfo poolInfo{};
			poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
			poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
			poolInfo.queueFamilyIndex = graphicsFamily;
			CheckCreation(vkCreateCommandPool(m_Device, &poolInfo, nullptr, &m_CommandPool),
				m_CommandPool, "vkCreateCommandPool");

			std::array<VkCommandBuffer, VulkanRenderGraph::FrameSlots> commands{};
			VkCommandBufferAllocateInfo allocation{};
			allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			allocation.commandPool = m_CommandPool;
			allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			allocation.commandBufferCount = static_cast<std::uint32_t>(commands.size());
			CheckVulkanResult(vkAllocateCommandBuffers(m_Device, &allocation, commands.data()), "vkAllocateCommandBuffers");

			// One frame-uniform set per slot; each names its slot's upload ring (R4).
			// The frame uniform and the local lights' four buffers (V6) per slot.
			const std::array<VkDescriptorPoolSize, 2> frameSizes{ {
				{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, static_cast<std::uint32_t>(m_Frames.size()) },
				{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(4 * m_Frames.size()) } } };
			VkDescriptorPoolCreateInfo framePoolInfo{};
			framePoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			framePoolInfo.maxSets = static_cast<std::uint32_t>(m_Frames.size());
			framePoolInfo.poolSizeCount = static_cast<std::uint32_t>(frameSizes.size());
			framePoolInfo.pPoolSizes = frameSizes.data();
			CheckCreation(vkCreateDescriptorPool(m_Device, &framePoolInfo, nullptr, &m_FramePool),
				m_FramePool, "vkCreateDescriptorPool (frame)");
			std::array<VkDescriptorSetLayout, VulkanRenderGraph::FrameSlots> frameLayouts{};
			frameLayouts.fill(m_FrameLayout);
			std::array<VkDescriptorSet, VulkanRenderGraph::FrameSlots> frameSets{};
			VkDescriptorSetAllocateInfo frameAllocation{};
			frameAllocation.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			frameAllocation.descriptorPool = m_FramePool;
			frameAllocation.descriptorSetCount = static_cast<std::uint32_t>(frameSets.size());
			frameAllocation.pSetLayouts = frameLayouts.data();
			CheckVulkanResult(vkAllocateDescriptorSets(m_Device, &frameAllocation, frameSets.data()),
				"vkAllocateDescriptorSets (frame)");

			VkSemaphoreCreateInfo semaphoreInfo{};
			semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			for (std::size_t index = 0; index < m_Frames.size(); ++index)
			{
				auto& frame = m_Frames[index];
				frame.Commands = commands[index];
				frame.FrameSet = frameSets[index];
				// The slot's local lights, clusters and shadow matrices stay where they are; only the uniform moves
				// with the ring.
				const auto buffers = m_Lights.GetBuffers(index);
				std::array<VkWriteDescriptorSet, 4> writes{};
				for (std::uint32_t binding = 0; binding < writes.size(); ++binding)
				{
					writes[binding].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
					writes[binding].dstSet = frame.FrameSet;
					writes[binding].dstBinding = binding + 1;
					writes[binding].descriptorCount = 1;
					writes[binding].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
					writes[binding].pBufferInfo = &buffers[binding];
				}
				vkUpdateDescriptorSets(m_Device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
				CheckCreation(vkCreateSemaphore(m_Device, &semaphoreInfo, nullptr,
					&frame.ImageAvailable), frame.ImageAvailable, "vkCreateSemaphore (acquire)");
			}

			m_RenderFinished.resize(m_ImageCount, VK_NULL_HANDLE);
			for (auto& semaphore : m_RenderFinished)
				CheckCreation(vkCreateSemaphore(m_Device, &semaphoreInfo, nullptr, &semaphore),
					semaphore, "vkCreateSemaphore (present)");
		}
		catch (...)
		{
			Destroy();
			throw;
		}
	}

	void VulkanFrameRenderer::BuildGraph(const VulkanSwapchain& swapchain)
	{
		m_Graph = std::make_unique<VulkanRenderGraph>(m_DeviceOwner, m_PhysicalDevice, m_Bindless, m_Extent, m_OutputFormat,
			swapchain.GetImages(), swapchain.GetImageViews());
		DeclareImages();
		AddPreparePasses();
		AddShadowPasses();
		AddScenePasses();
		AddOutputPasses();
		auto& graph = *m_Graph;
		graph.Compile();
		// The frame trace has a column for each pass, up to MaxTimedPasses.
		if (graph.GetPassNames().size() > MaxTimedPasses)
			throw std::logic_error("The frame's render graph has " + std::to_string(graph.GetPassNames().size()) +
				" passes; the frame trace times at most " + std::to_string(MaxTimedPasses));
		for (std::size_t slot = 0; slot < VulkanRenderGraph::FrameSlots; ++slot)
			m_Ambient.BindTargets(slot, graph.GetView(m_AmbientTraced, slot), graph.GetView(m_AmbientBlurred, slot));
	}

	void VulkanFrameRenderer::DeclareImages()
	{
		auto& graph = *m_Graph;
		m_SceneColor = graph.AddImage({ "Scene color", SceneColorFormat });
		m_SceneMotion = graph.AddImage({ "Scene motion", SceneMotionFormat });
		const auto mode = m_AntiAliasing.Mode;
		// The anti-aliased scene; each slot's copy is the next frame's history (V-C).
		if (mode == AntiAliasing::Temporal)
			m_Resolved = graph.AddImage({ "Resolved color", SceneColorFormat });
		if (mode == AntiAliasing::Smaa)
		{
			m_Display = graph.AddImage({ "Display color", SmaaDisplayFormat });
			m_SmaaEdges = graph.AddImage({ "SMAA edges", VK_FORMAT_R8G8_UNORM });
			m_SmaaWeights = graph.AddImage({ "SMAA weights", VK_FORMAT_R8G8B8A8_UNORM });
		}
		m_SceneDepth = graph.AddImage({ "Scene depth", m_DepthFormat });
		m_ShadowAtlas = graph.AddImage({ "Shadow atlas", m_DepthFormat, { m_ShadowResolution * 2, m_ShadowResolution * 2 } });
		m_LocalShadowAtlas = graph.AddImage({ "Local shadow atlas", m_DepthFormat,
			{ LocalShadowTile * LocalShadowTilesPerRow, LocalShadowTile * LocalShadowTileRows } });
		// Ambient occlusion at half resolution, traced then blurred (docs/VisualQualityDesign.md, V7).
		m_AmbientTraced = graph.AddImage({ "Ambient occlusion", AmbientFormat, {}, 2 });
		m_AmbientBlurred = graph.AddImage({ "Ambient occlusion, blurred", AmbientFormat, {}, 2 });
	}

	// Uploads, culling, the local lights' clusters and the sky's maps: compute work before any drawing.
	void VulkanFrameRenderer::AddPreparePasses()
	{
		auto& graph = *m_Graph;
		graph.AddPass({ "Prepare", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordPrepare(context); } });

		// Each cluster's list of the local lights that reach it (V6).
		graph.AddPass({ "Lights", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context)
			{
				if (m_LightCounts[context.Slot] != 0)
					m_Lights.Record(context.Commands, context.Slot, m_Recording.Slot->FrameSet);
			} });

		// The sky's maps, rebuilt only when the sky or the sun changed (V4).
		graph.AddPass({ "Environment", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context)
			{
				if (const auto& inputs = m_Recording.Queue->Environment)
					m_Environment.Record(context.Commands, context.Slot, m_Recording.Bindless, *inputs);
			} });
	}

	// The sun's cascades and the nearest shadowed local lights' tiles.
	void VulkanFrameRenderer::AddShadowPasses()
	{
		auto& graph = *m_Graph;
		// Reverse-Z: cleared to the far plane, so texels no caster covers stay lit.
		VulkanRenderGraph::Attachment shadows{ m_ShadowAtlas, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		shadows.Clear.depthStencil = { 0.0f, 0 };
		graph.AddPass({ "Shadows", {}, shadows, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordShadows(context); } });

		// The nearest shadowed local lights' tiles (V6b), cleared the same way.
		VulkanRenderGraph::Attachment localShadows{ m_LocalShadowAtlas, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		localShadows.Clear.depthStencil = { 0.0f, 0 };
		graph.AddPass({ "Local shadows", {}, localShadows, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordLocalShadows(context); } });
	}

	// The camera's depth, ambient occlusion from it, the lit scene, and the measurements later frames use.
	void VulkanFrameRenderer::AddScenePasses()
	{
		auto& graph = *m_Graph;
		VulkanRenderGraph::Attachment color{ m_SceneColor, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		// The clear color in linear light, as the 8-bit sRGB target received it before.
		color.Clear.color = { { 0.03f, 0.08f, 0.18f, 1.0f } };
		// The camera's depth first (V6 light cost): the scene pass then lights each pixel once. Reverse-Z (T5): the
		// far plane is depth 0.
		VulkanRenderGraph::Attachment prepass{ m_SceneDepth, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		prepass.Clear.depthStencil = { 0.0f, 0 };
		graph.AddPass({ "Depth", {}, prepass, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordDepth(context); } });
		// Ambient occlusion from the camera's depth, traced at half resolution and then blurred by depth (V7).
		graph.AddPass({ "Ambient occlusion", {}, std::nullopt, false, { { m_SceneDepth, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordAmbientTrace(context); }, { m_AmbientTraced } });
		graph.AddPass({ "Ambient occlusion blur", {}, std::nullopt, false, { { m_AmbientTraced, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordAmbientBlur(context); }, { m_AmbientBlurred } });
		VulkanRenderGraph::Attachment depth{ m_SceneDepth, VK_ATTACHMENT_LOAD_OP_LOAD, {} };
		// Surfaces that write no motion leave it to the camera (RavenCameraMotion).
		VulkanRenderGraph::Attachment motion{ m_SceneMotion, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		motion.Clear.color = { { 65504.0f, 65504.0f, 0.0f, 0.0f } };
		graph.AddPass({ "Scene", { color, motion }, depth, false,
			{ { m_ShadowAtlas, RenderImageRead::Fragment }, { m_LocalShadowAtlas, RenderImageRead::Fragment },
				{ m_AmbientBlurred, RenderImageRead::Fragment } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordScene(context); } });

		// The scene's luminance, which automatic exposure adapts to (V5); it records nothing for a manual camera.
		graph.AddPass({ "Exposure", {}, std::nullopt, false, { { m_SceneColor, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context)
			{
				const auto& queue = *m_Recording.Queue;
				if (!queue.Look.AutoExposure || !MeasuresExposure(m_Recording.View))
					return;
				m_Exposure.Record(context.Commands, context.Slot, m_Recording.Bindless,
					{ m_Graph->GetBindlessElement(m_SceneColor, context.Slot), m_Extent.width, m_Extent.height,
						1.0f / std::max(queue.Frame.Exposure.X, 1.0e-30f) });
			} });

		// The depth the camera drew, which later frames fit their shadow cascades to (T8).
		graph.AddPass({ "Depth range", {}, std::nullopt, false, { { m_SceneDepth, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context)
			{
				m_DepthRange.Record(context.Commands, context.Slot, m_Recording.Bindless,
					{ m_Graph->GetBindlessElement(m_SceneDepth, context.Slot), m_Extent.width, m_Extent.height, 0 });
			} });
	}

	// The scene reaches the display through the anti-aliasing chosen (V-C).
	void VulkanFrameRenderer::AddOutputPasses()
	{
		auto& graph = *m_Graph;
		const auto mode = m_AntiAliasing.Mode;
		// Full-screen passes write every pixel, so their targets' previous contents are not loaded.
		const VulkanRenderGraph::Attachment output{ VulkanRenderGraph::Output, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} };
		if (mode == AntiAliasing::Temporal)
		{
			// Temporal anti-aliasing resolves the scene with the previous frame's resolved image (V-C).
			graph.AddPass({ "Temporal", { { m_Resolved, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} } }, std::nullopt, false,
				{ { m_SceneColor, RenderImageRead::Fragment }, { m_SceneMotion, RenderImageRead::Fragment },
					{ m_SceneDepth, RenderImageRead::Fragment }, { m_Resolved, RenderImageRead::FragmentPrevious } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordTemporal(context); } });
			graph.AddPass({ "Output", { output }, std::nullopt, false, { { m_Resolved, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
		}
		else if (mode == AntiAliasing::Smaa)
		{
			// SMAA works on the tone-mapped, gamma-encoded image; its last pass writes the display (T18). Pixels
			// without edges discard in the first pass, so its target starts cleared.
			graph.AddPass({ "Tone map", { { m_Display, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} } }, std::nullopt, false,
				{ { m_SceneColor, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordToneMap(context, m_SceneColor, true); } });
			graph.AddPass({ "SMAA edges", { { m_SmaaEdges, VK_ATTACHMENT_LOAD_OP_CLEAR, {} } }, std::nullopt, false,
				{ { m_Display, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context)
				{
					const auto constants = GetSmaaConstants(context);
					m_Smaa->Edges->Record(context.Commands, m_Recording.Bindless, std::as_bytes(std::span(&constants, 1)));
				} });
			graph.AddPass({ "SMAA weights", { { m_SmaaWeights, VK_ATTACHMENT_LOAD_OP_CLEAR, {} } }, std::nullopt, false,
				{ { m_SmaaEdges, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context)
				{
					const auto constants = GetSmaaConstants(context);
					m_Smaa->Weights->Record(context.Commands, m_Recording.Bindless, std::as_bytes(std::span(&constants, 1)));
				} });
			graph.AddPass({ "Output", { output }, std::nullopt, false,
				{ { m_Display, RenderImageRead::Fragment }, { m_SmaaWeights, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
		}
		else
			graph.AddPass({ "Output", { output }, std::nullopt, false, { { m_SceneColor, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
	}

	void VulkanFrameRenderer::RecordToneMap(const VulkanRenderGraph::PassContext& context, VulkanRenderGraph::ImageId input,
		bool encodeSrgb) const
	{
		// The camera's look (V5): white balance as gains that make the chosen temperature white at unchanged
		// luminance, contrast, saturation, the tone curve and the grading table.
		const auto& look = m_Recording.Queue->Look;
		const Vec3 white = ColorFromTemperature(6500.0f);
		const Vec3 chosen = ColorFromTemperature(look.WhiteBalance);
		VulkanToneMapPipeline::Constants constants;
		constants.Input = m_Graph->GetBindlessElement(input, context.Slot);
		constants.EncodeSrgb = encodeSrgb ? 1u : 0u;
		static_assert(static_cast<std::uint32_t>(ECS::CameraToneMapper::AgX) == RAVEN_TONE_MAPPER_AGX &&
			static_cast<std::uint32_t>(ECS::CameraToneMapper::Neutral) == RAVEN_TONE_MAPPER_NEUTRAL &&
			static_cast<std::uint32_t>(ECS::CameraToneMapper::Aces) == RAVEN_TONE_MAPPER_ACES);
		constants.Curve = static_cast<std::uint32_t>(look.ToneMapper);
		constants.Table = look.GradingTable;
		constants.Balance = { white.X / chosen.X, white.Y / chosen.Y, white.Z / chosen.Z, look.Contrast };
		constants.Saturation = look.Saturation;
		m_ToneMap->Record(context.Commands, m_Recording.Bindless, constants);
	}

	VulkanFrameRenderer::SmaaConstants VulkanFrameRenderer::GetSmaaConstants(const VulkanRenderGraph::PassContext& context) const
	{
		SmaaConstants constants{};
		const auto width = static_cast<float>(context.Extent.width);
		const auto height = static_cast<float>(context.Extent.height);
		constants.Metrics = { 1.0f / width, 1.0f / height, width, height };
		constants.Color = m_Graph->GetBindlessElement(m_Display, context.Slot);
		constants.Edges = m_Graph->GetBindlessElement(m_SmaaEdges, context.Slot);
		constants.Weights = m_Graph->GetBindlessElement(m_SmaaWeights, context.Slot);
		constants.Area = m_AntiAliasing.SmaaArea;
		constants.Search = m_AntiAliasing.SmaaSearch;
		// The display image holds encoded values; an sRGB swapchain would encode them again.
		constants.DecodeSrgb = StoresEncodedSrgb(m_OutputFormat) ? 1u : 0u;
		return constants;
	}

	VulkanFrameRenderer::~VulkanFrameRenderer()
	{
		Destroy();
	}

	void VulkanFrameRenderer::Destroy() noexcept
	{
		for (const auto semaphore : m_RenderFinished)
			if (semaphore != VK_NULL_HANDLE)
				vkDestroySemaphore(m_Device, semaphore, nullptr);
		m_RenderFinished.clear();
		for (const auto& frame : m_Frames)
			if (frame.ImageAvailable != VK_NULL_HANDLE)
				vkDestroySemaphore(m_Device, frame.ImageAvailable, nullptr);
		if (m_CommandPool != VK_NULL_HANDLE)
			vkDestroyCommandPool(m_Device, m_CommandPool, nullptr);
		if (m_FramePool != VK_NULL_HANDLE)
			vkDestroyDescriptorPool(m_Device, m_FramePool, nullptr);
		m_CommandPool = VK_NULL_HANDLE;
		m_FramePool = VK_NULL_HANDLE;
		for (auto& frame : m_Frames)
		{
			frame.Ring = {};
			frame.ImageAvailable = VK_NULL_HANDLE;
		}
		m_Graph.reset();
		m_MaterialPipelines.clear();
		m_MaterialShadows.clear();
		m_MaterialDepths.clear();
		m_SpritePipelines.reset();
		m_DebugLines.reset();
		m_Overlay.reset();
		m_ToneMap.reset();
		m_Temporal.reset();
		m_Smaa.reset();
		m_Sky.reset();
		m_LitPipelines.reset();
	}

	VulkanFrameRenderer::RingOffsets VulkanFrameRenderer::Upload(Frame& frame, const VulkanDrawQueue& queue, RenderView view)
	{
		// The slot's shadow atlas and the debug view complete the frame uniform.
		auto frameData = queue.Frame;
		frameData.Shadow.X = std::bit_cast<float>(m_Graph->GetBindlessElement(m_ShadowAtlas, m_FrameIndex));
		frameData.Debug.X = std::bit_cast<float>(static_cast<std::uint32_t>(view == RenderView::ShadowCascades ?
			VulkanFrameDebugView::ShadowCascades : view == RenderView::AmbientOcclusion ? VulkanFrameDebugView::AmbientOcclusion :
			VulkanFrameDebugView::None));
		// The sky's maps for this slot; until they exist, or while a photograph loads, the sky lights evenly.
		const auto maps = queue.Environment ? m_Environment.GetMaps(m_FrameIndex) : VulkanEnvironment::Maps{};
		frameData.Environment = { std::bit_cast<float>(maps.Specular), std::bit_cast<float>(maps.Diffuse),
			std::bit_cast<float>(maps.Table), std::bit_cast<float>(VulkanEnvironment::SpecularLevels) };
		// The local lights that reach the view (V6).
		const Vec3 viewer{ queue.Frame.CameraPosition.X, queue.Frame.CameraPosition.Y, queue.Frame.CameraPosition.Z };
		const auto listed = m_Lights.Upload(m_FrameIndex, queue.LocalLights, queue.Frame.View, queue.UnjitteredViewProjection,
			viewer);
		m_LightCounts[m_FrameIndex] = listed.Count;
		frameData.LocalLights.X = std::bit_cast<float>(listed.Count);
		// Ambient occlusion where the view has the depth prepass it is traced from (V7).
		const auto ambientExtent = m_Graph->GetExtent(m_AmbientBlurred);
		frameData.AmbientOcclusion = { std::bit_cast<float>(UsesDepthPrepass(view) ?
			m_Graph->GetBindlessElement(m_AmbientBlurred, m_FrameIndex) : 0u), 0.0f,
			static_cast<float>(ambientExtent.width), static_cast<float>(ambientExtent.height) };
		if (listed.Count != 0)
		{
			// The depth slices cover only the depths the lights reach: nearer and farther pixels, which no light
			// reaches, fall into the first and last slices.
			const float nearDepth = std::max(std::max(listed.NearDepth, frameData.ClusterProjection.Z), 0.01f);
			const float farDepth = std::max(std::min(listed.FarDepth, frameData.ClusterProjection.W), nearDepth * 1.5f);
			const float scale = static_cast<float>(ClusterSlices) / std::log2(farDepth / nearDepth);
			frameData.Clusters.X = scale;
			frameData.Clusters.Y = -std::log2(nearDepth) * scale;
		}
		frameData.LocalShadows = { std::bit_cast<float>(m_Graph->GetBindlessElement(m_LocalShadowAtlas, m_FrameIndex)),
			std::bit_cast<float>(LocalShadowTilesPerRow), 1.0f / static_cast<float>(LocalShadowTile * LocalShadowTilesPerRow),
			1.0f / static_cast<float>(LocalShadowTile * LocalShadowTileRows) };
		const auto localShadows = m_Lights.GetShadows(m_FrameIndex);
		const auto uniform = std::as_bytes(std::span(&frameData, 1));
		const auto lines = std::as_bytes(queue.DebugLines);
		const auto overlay = std::as_bytes(queue.Overlay);
		VkDeviceSize required = VulkanUploadRing::Align(VulkanUploadRing::Align(
			VulkanUploadRing::Align(uniform.size()) + lines.size()) + overlay.size()) + m_Scene.GetPlannedBytes();
		for (const auto& upload : queue.Uploads)
			required += VulkanUploadRing::Align(upload.Pixels.size());
		required += (1 + MaxShadowCascades) * VulkanUploadRing::Align(MaxShadowCullPlanes * sizeof(Vec4));
		required += MaxShadowedLights * VulkanUploadRing::Align(sizeof(VulkanLights::ShadowLight::Planes));
		if (frame.Ring.Begin(m_DeviceOwner, m_PhysicalDevice, m_Timeline, required))
		{
			// The slot's previous submission has completed, so its set is not in use.
			const VkDescriptorBufferInfo buffer{ frame.Ring.Get(), 0, sizeof(FrameUniformData) };
			VkWriteDescriptorSet write{};
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = frame.FrameSet;
			write.descriptorCount = 1;
			write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
			write.pBufferInfo = &buffer;
			vkUpdateDescriptorSets(m_Device, 1, &write, 0, nullptr);
		}
		// The frame set names offset 0, so the uniform is always pushed first.
		if (frame.Ring.Push(uniform) != 0)
			throw std::logic_error("The frame uniform must start the upload ring");
		RingOffsets offsets;
		offsets.DebugLines = frame.Ring.Push(lines);
		offsets.Overlay = frame.Ring.Push(overlay);
		offsets.Uploads.clear();
		for (const auto& upload : queue.Uploads)
			offsets.Uploads.push_back(frame.Ring.Push(upload.Pixels));
		// The views' culling planes: the camera's frustum, then each cascade's caster volume.
		std::array<Vec4, 6> camera{};
		const ViewFrustum cameraFrustum(queue.Frame.ViewProjection);
		const auto& frustum = cameraFrustum.GetPlanes();
		for (std::size_t plane = 0; plane < camera.size(); ++plane)
			camera[plane] = { static_cast<float>(frustum[plane][0]), static_cast<float>(frustum[plane][1]),
				static_cast<float>(frustum[plane][2]), static_cast<float>(frustum[plane][3]) };
		offsets.CullPlanes[0] = frame.Ring.Push(std::as_bytes(std::span(camera)));
		for (std::uint32_t cascade = 0; cascade < queue.Shadows.Count; ++cascade)
			offsets.CullPlanes[1 + cascade] = frame.Ring.Push(std::as_bytes(std::span(queue.Shadows.CullPlanes[cascade])
				.first(queue.Shadows.CullPlaneCounts[cascade])));
		// Then each shadowed local light's reach (V6b).
		for (std::size_t light = 0; light < localShadows.size(); ++light)
			offsets.CullPlanes[FirstLocalShadowView + light] = frame.Ring.Push(std::as_bytes(
				std::span(localShadows[light].Planes).first(localShadows[light].PlaneCount)));
		m_Scene.Upload(m_FrameIndex, frame.Ring);
		return offsets;
	}

	void VulkanFrameRenderer::RecordPrepare(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		// GPU-driven lit meshes: apply this frame's uploads and cull into indirect commands for the camera and
		// each shadow cascade (G5, T8), then copy the camera's commands for the visible-count readback.
		const auto& shadows = recording.Queue->Shadows;
		const auto& planes = recording.Offsets->CullPlanes;
		std::array<VulkanGpuScene::CullView, FirstLocalShadowView + MaxShadowedLights> views{};
		std::uint32_t viewCount = 0;
		views[viewCount++] = { VulkanGpuScene::CameraView, planes[0], 6 };
		for (std::uint32_t cascade = 0; cascade < shadows.Count; ++cascade)
			views[viewCount++] = { 1 + cascade, planes[1 + cascade], shadows.CullPlaneCounts[cascade], true };
		const auto localShadows = m_Lights.GetShadows(context.Slot);
		for (std::uint32_t light = 0; light < localShadows.size(); ++light)
			views[viewCount++] = { FirstLocalShadowView + light, planes[FirstLocalShadowView + light],
				localShadows[light].PlaneCount, true };
		m_Scene.RecordPrepare(commands, context.Slot, std::span(views.data(), viewCount));
		m_Scene.RecordReadback(commands, context.Slot);

		// Texture regions for this frame, such as new glyphs, copied from the ring. Earlier frames that
		// sampled these images were submitted to the same queue, so the barrier orders after them.
		const auto& vk = m_DeviceOwner.GetCommands();
		const VkImageSubresourceRange colorRange{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
		const auto transition = [&vk, commands](const VkImageMemoryBarrier2KHR& barrier)
		{
			VkDependencyInfoKHR dependency{};
			dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO_KHR;
			dependency.imageMemoryBarrierCount = 1;
			dependency.pImageMemoryBarriers = &barrier;
			vk.PipelineBarrier2(commands, &dependency);
		};
		const auto& queue = *recording.Queue;
		for (std::size_t index = 0; index < queue.Uploads.size(); ++index)
		{
			const auto& upload = queue.Uploads[index];
			VkImageMemoryBarrier2KHR toCopy{};
			toCopy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2_KHR;
			toCopy.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR;
			toCopy.srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR;
			toCopy.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT_KHR;
			toCopy.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR;
			toCopy.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toCopy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			toCopy.image = upload.Image;
			toCopy.subresourceRange = colorRange;
			transition(toCopy);
			VkBufferImageCopy region{};
			region.bufferOffset = recording.Offsets->Uploads[index];
			region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
			region.imageOffset = { static_cast<std::int32_t>(upload.X), static_cast<std::int32_t>(upload.Y), 0 };
			region.imageExtent = { upload.Width, upload.Height, 1 };
			vkCmdCopyBufferToImage(commands, recording.Slot->Ring.Get(), upload.Image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
				1, &region);
			VkImageMemoryBarrier2KHR toRead = toCopy;
			toRead.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT_KHR;
			toRead.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT_KHR;
			toRead.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT_KHR;
			toRead.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT_KHR;
			toRead.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
			toRead.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			transition(toRead);
		}
	}

	void VulkanFrameRenderer::RecordShadows(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		const auto& lit = *m_LitPipelines;
		const auto& shadows = recording.Queue->Shadows;
		// Meshes cast; sprites do not. Material shaders with a vertex offset cast with their own vertex program;
		// cut-out materials of the engine's program discard by their alpha.
		const auto casterFor = [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
		{
			if (key.Kind != DrawKindMesh)
				return nullptr;
			if (key.Shader != 0 && key.Shader <= m_MaterialPipelines.size() && m_MaterialPipelines[key.Shader - 1])
				return key.Shader <= m_MaterialShadows.size() && m_MaterialShadows[key.Shader - 1] ?
					m_MaterialShadows[key.Shader - 1].get() : lit.Shadow.get();
			return key.Blend == DrawBlendCutout ? lit.ShadowCutout.get() : lit.Shadow.get();
		};
		for (std::uint32_t cascade = 0; cascade < shadows.Count; ++cascade)
		{
			// Each cascade draws into its quarter of the atlas.
			const VkViewport viewport{ static_cast<float>((cascade & 1u) * m_ShadowResolution),
				static_cast<float>((cascade >> 1u) * m_ShadowResolution), static_cast<float>(m_ShadowResolution),
				static_cast<float>(m_ShadowResolution), 0.0f, 1.0f };
			const VkRect2D scissor{ { static_cast<std::int32_t>(viewport.x), static_cast<std::int32_t>(viewport.y) },
				{ m_ShadowResolution, m_ShadowResolution } };
			vkCmdSetViewport(commands, 0, 1, &viewport);
			vkCmdSetScissor(commands, 0, 1, &scissor);
			m_Scene.RecordDraw(commands, context.Slot, 1 + cascade, casterFor, recording.Bindless, recording.Slot->FrameSet,
				meshes.GetVertices(), meshes.GetIndices());
		}
	}

	void VulkanFrameRenderer::RecordLocalShadows(const VulkanRenderGraph::PassContext& context) const
	{
		const auto shadows = m_Lights.GetShadows(context.Slot);
		if (shadows.empty())
			return;
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		const auto& lit = *m_LitPipelines;
		// The same casters as the sun's cascades (RecordShadows).
		const auto casterFor = [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
		{
			if (key.Kind != DrawKindMesh)
				return nullptr;
			if (key.Shader != 0 && key.Shader <= m_MaterialPipelines.size() && m_MaterialPipelines[key.Shader - 1])
				return key.Shader <= m_MaterialShadows.size() && m_MaterialShadows[key.Shader - 1] ?
					m_MaterialShadows[key.Shader - 1].get() : lit.Shadow.get();
			return key.Blend == DrawBlendCutout ? lit.ShadowCutout.get() : lit.Shadow.get();
		};
		for (std::uint32_t light = 0; light < shadows.size(); ++light)
		{
			// Every tile of a light draws the casters its one culled list holds; the vertex program picks the
			// tile's matrix by the pushed view.
			for (std::uint32_t face = 0; face < shadows[light].TileCount; ++face)
			{
				const auto tile = shadows[light].FirstTile + face;
				const VkViewport viewport{ static_cast<float>((tile % LocalShadowTilesPerRow) * LocalShadowTile),
					static_cast<float>((tile / LocalShadowTilesPerRow) * LocalShadowTile), static_cast<float>(LocalShadowTile),
					static_cast<float>(LocalShadowTile), 0.0f, 1.0f };
				const VkRect2D scissor{ { static_cast<std::int32_t>(viewport.x), static_cast<std::int32_t>(viewport.y) },
					{ LocalShadowTile, LocalShadowTile } };
				vkCmdSetViewport(commands, 0, 1, &viewport);
				vkCmdSetScissor(commands, 0, 1, &scissor);
				m_Scene.RecordDraw(commands, context.Slot, FirstLocalShadowView + light, casterFor, recording.Bindless,
					recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), FirstLocalShadowView + tile);
			}
		}
	}

	void VulkanFrameRenderer::RecordDepth(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& recording = m_Recording;
		if (!UsesDepthPrepass(recording.View))
			return;
		const auto& meshes = *recording.Meshes;
		const auto& lit = *m_LitPipelines;
		// Every opaque mesh range, with its material's own vertex program where it moves vertices. Material shaders
		// draw cut-out materials opaque, as in the scene pass; the engine's cut-out ranges skip the prepass.
		m_Scene.RecordDraw(context.Commands, context.Slot, VulkanGpuScene::CameraView,
			[&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				if (key.Kind != DrawKindMesh)
					return nullptr;
				if (key.Shader != 0 && key.Shader <= m_MaterialPipelines.size() && m_MaterialPipelines[key.Shader - 1])
					return key.Shader <= m_MaterialDepths.size() && m_MaterialDepths[key.Shader - 1] ?
						m_MaterialDepths[key.Shader - 1].get() : lit.Depth.get();
				return key.Blend == DrawBlendCutout ? nullptr : lit.Depth.get();
			}, recording.Bindless, recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices());
	}

	void VulkanFrameRenderer::RecordAmbientTrace(const VulkanRenderGraph::PassContext& context) const
	{
		// The debug views without the depth prepass have no depth to trace.
		const auto& recording = m_Recording;
		if (!UsesDepthPrepass(recording.View))
			return;
		const auto& projection = recording.Queue->Projection;
		const auto extent = m_Graph->GetExtent(m_AmbientTraced);
		VulkanAmbientOcclusion::TraceConstants constants;
		constants.Depth = m_Graph->GetBindlessElement(m_SceneDepth, context.Slot);
		constants.Width = m_Extent.width;
		constants.Height = m_Extent.height;
		// The noise turns each frame only for temporal anti-aliasing, which averages it; otherwise it would flicker.
		constants.Frame = m_AntiAliasing.Mode == AntiAliasing::Temporal ? m_AmbientFrame++ : 0u;
		constants.Projection = { projection(0, 0), projection(1, 1), projection(2, 2), projection(2, 3) };
		constants.Settings = { AmbientRadius, projection(3, 2) != 0.0f ? 1.0f : 0.0f, static_cast<float>(extent.width),
			static_cast<float>(extent.height) };
		m_Ambient.RecordTrace(context.Commands, context.Slot, recording.Bindless, constants, extent);
	}

	void VulkanFrameRenderer::RecordAmbientBlur(const VulkanRenderGraph::PassContext& context) const
	{
		if (!UsesDepthPrepass(m_Recording.View))
			return;
		const auto extent = m_Graph->GetExtent(m_AmbientBlurred);
		const VulkanAmbientOcclusion::BlurConstants constants{ m_Graph->GetBindlessElement(m_AmbientTraced, context.Slot),
			extent.width, extent.height, 0 };
		m_Ambient.RecordBlur(context.Commands, context.Slot, m_Recording.Bindless, constants, extent);
	}

	void VulkanFrameRenderer::RecordScene(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		const auto frameSet = recording.Slot->FrameSet;
		// The cascade and ambient occlusion views shade like the shaded view; the frame uniform asks for the difference.
		const auto view = recording.View == RenderView::ShadowCascades || recording.View == RenderView::AmbientOcclusion ?
			RenderView::Shaded : recording.View;
		// Every lit mesh lives in the two pools (R6) and is drawn by the culled indirect commands.
		const auto& lit = *m_LitPipelines;
		const auto& filled = view == RenderView::Unlit ? *lit.Unlit : view == RenderView::Normals ? *lit.Normals : *lit.Shaded;
		// Shaded ranges draw with their material's pipeline (B0 contract 7); debug views draw every range
		// with their own engine pipeline.
		const bool materials = view == RenderView::Shaded || view == RenderView::Wireframe;
		m_Scene.RecordDraw(commands, context.Slot, VulkanGpuScene::CameraView, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
		{
			if (key.Kind != DrawKindMesh)
				return nullptr;
			if (materials && key.Shader != 0 && key.Shader <= m_MaterialPipelines.size() && m_MaterialPipelines[key.Shader - 1])
				return m_MaterialPipelines[key.Shader - 1].get();
			// Material shaders draw cut-out materials opaque; the engine's shaded program discards.
			if (key.Blend == DrawBlendCutout && materials)
				return lit.ShadedCutout.get();
			return &filled;
		}, recording.Bindless, frameSet, meshes.GetVertices(), meshes.GetIndices());
		// The wireframe view draws the same commands again as lines over the shaded image (H3).
		if (view == RenderView::Wireframe && lit.Lines)
			m_Scene.RecordDraw(commands, context.Slot, VulkanGpuScene::CameraView, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				return key.Kind == DrawKindMesh ? lit.Lines.get() : nullptr;
			}, recording.Bindless, frameSet, meshes.GetVertices(), meshes.GetIndices());
		// Opaque and cut-out sprites after the meshes, then the blended ones back to front, in every view as
		// before (B0 contract 4).
		const auto& sprites = *m_SpritePipelines;
		m_Scene.RecordDraw(commands, context.Slot, VulkanGpuScene::CameraView, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
		{
			if (key.Kind != DrawKindSprite)
				return nullptr;
			return key.Blend == DrawBlendCutout ? sprites.Cutout.get() : sprites.Opaque.get();
		}, recording.Bindless, frameSet, meshes.GetVertices(), meshes.GetIndices());
		// The sky where nothing opaque is, before the blended sprites that may lie in front of it (V4).
		RecordSky(context);
		m_Scene.RecordBlended(commands, context.Slot, *sprites.Blend, recording.Bindless, frameSet,
			meshes.GetVertices(), meshes.GetIndices());
		// Developer lines last, tested against the depth of the scene (FD-32 collider view).
		const auto& queue = *recording.Queue;
		if (!queue.DebugLines.empty())
			m_DebugLines->Record(commands, frameSet, recording.Slot->Ring.Get(), recording.Offsets->DebugLines,
				static_cast<std::uint32_t>(queue.DebugLines.size()));
	}

	void VulkanFrameRenderer::RecordSky(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& queue = *m_Recording.Queue;
		if (!queue.Environment)
			return;
		const auto maps = m_Environment.GetMaps(context.Slot);
		if (maps.Sky == 0)
			return;
		const auto& inputs = *queue.Environment;
		// From clip space to a world direction: the camera's projection and rotation, without its position.
		Mat4 rotation = queue.Frame.View;
		rotation(0, 3) = 0.0f;
		rotation(1, 3) = 0.0f;
		rotation(2, 3) = 0.0f;
		const Mat4 projection = queue.Frame.ViewProjection * InverseMatrix(queue.Frame.View);
		SkyConstants constants{};
		constants.ClipToDirection = InverseMatrix(projection * rotation);
		constants.Source = { std::bit_cast<float>(maps.Sky), maps.SkyScale, 0.0f, queue.Frame.Exposure.X };
		// The computed sky shows the sun's disc, 0.27 degrees across in radius, as bright as the sun's
		// illuminance spread over it; a photograph shows its own.
		constexpr float sunRadius = 0.00465f;
		const float disc = inputs.Photo ? 0.0f : queue.SunIlluminance / (3.14159265f * sunRadius * sunRadius);
		constants.Rotation = { inputs.Photo ? inputs.RotationCos : 1.0f, inputs.Photo ? inputs.RotationSin : 0.0f,
			std::cos(sunRadius), disc };
		constants.Sun = { inputs.Sun.X, inputs.Sun.Y, inputs.Sun.Z, 1.0f / static_cast<float>(context.Extent.width) };
		constants.SunColor = { inputs.SunColor.X, inputs.SunColor.Y, inputs.SunColor.Z,
			1.0f / static_cast<float>(context.Extent.height) };
		m_Sky->Record(context.Commands, m_Recording.Bindless, std::as_bytes(std::span(&constants, 1)), m_Recording.Slot->FrameSet);
	}

	void VulkanFrameRenderer::RecordTemporal(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& queue = *m_Recording.Queue;
		TemporalConstants constants{};
		// From this frame's clip space without jitter back to world space, then into the previous frame's.
		constants.Reprojection = queue.Frame.PreviousViewProjection * InverseMatrix(queue.UnjitteredViewProjection);
		constants.Color = m_Graph->GetBindlessElement(m_SceneColor, context.Slot);
		constants.Motion = m_Graph->GetBindlessElement(m_SceneMotion, context.Slot);
		constants.Depth = m_Graph->GetBindlessElement(m_SceneDepth, context.Slot);
		constants.History = m_Graph->GetBindlessElement(m_Resolved, VulkanRenderGraph::PreviousSlot(context.Slot));
		// The previous slot's copy holds a frame only once this renderer has resolved one into it.
		constants.Reset = queue.ResetHistory || m_ResolvedFrames == 0 ? 1u : 0u;
		constants.Width = context.Extent.width;
		constants.Height = context.Extent.height;
		constants.Feedback = TemporalFeedback;
		constants.JitterX = queue.Frame.Jitter.X;
		constants.JitterY = queue.Frame.Jitter.Y;
		m_Temporal->Record(context.Commands, m_Recording.Bindless, std::as_bytes(std::span(&constants, 1)));
	}

	void VulkanFrameRenderer::RecordOutput(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		// The display image: SMAA's blend of the tone-mapped image, or the tone map of the resolved or plain scene.
		const auto mode = m_AntiAliasing.Mode;
		if (mode == AntiAliasing::Smaa)
		{
			const auto constants = GetSmaaConstants(context);
			m_Smaa->Blend->Record(commands, recording.Bindless, std::as_bytes(std::span(&constants, 1)));
		}
		else
			RecordToneMap(context, mode == AntiAliasing::Temporal ? m_Resolved : m_SceneColor, !StoresEncodedSrgb(m_OutputFormat));
		// Screen-space 2D over everything (docs/UIDesign.md, section 4): one instanced draw, in display space.
		const auto& queue = *recording.Queue;
		if (!queue.Overlay.empty())
			m_Overlay->Record(commands, recording.Bindless, recording.Slot->Ring.Get(), recording.Offsets->Overlay,
				static_cast<std::uint32_t>(queue.Overlay.size()), m_Extent);
	}

	void VulkanFrameRenderer::Record(Frame& frame, std::uint32_t imageIndex, bool timed)
	{
		const auto commands = frame.Commands;
		CheckVulkanResult(vkResetCommandBuffer(commands, 0), "vkResetCommandBuffer");
		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		CheckVulkanResult(vkBeginCommandBuffer(commands, &beginInfo), "vkBeginCommandBuffer");
		m_Graph->Execute(commands, m_FrameIndex, imageIndex, timed);
		CheckVulkanResult(vkEndCommandBuffer(commands), "vkEndCommandBuffer");
	}

	bool VulkanFrameRenderer::Draw(const VulkanSwapchain& swapchain, VkQueue graphics,
		VkQueue present, const VulkanDrawQueue& queue, const VulkanMeshPool& meshes,
		VkDescriptorSet bindlessTextures, FrameMetrics* metrics, RenderView view)
	{
		auto& frame = m_Frames[m_FrameIndex];
		constexpr auto timeout = std::numeric_limits<std::uint64_t>::max();
		{
			// Reuse the slot once its previous frame has completed on the timeline (R3).
			FrameSection wait(metrics ? &metrics->FenceWait : nullptr);
			m_Timeline.Wait(frame.Submitted);
		}
		FrameSection upload(metrics ? &metrics->RecordSubmit : nullptr);
		// The slot's previous frame is complete, so its depth range can be read; a frame that drew nothing
		// keeps the last range.
		if (const auto drawn = m_DepthRange.Read(m_FrameIndex))
			m_DrawnDepth = drawn;
		if (const auto measured = m_Exposure.ReadEv100(m_FrameIndex))
			m_MeasuredEv100 = measured;
		if (metrics)
		{
			// The slot's last timed frame reports every pass; Prepare is the upload and culling time.
			if (frame.TimestampFrame != 0 && m_Graph->ReadTimings(m_FrameIndex, m_PassTimes))
			{
				metrics->GpuFrame = frame.TimestampFrame;
				metrics->Gpu = 0;
				// BuildGraph checked that every pass has a column.
				for (std::size_t pass = 0; pass < m_PassTimes.size(); ++pass)
				{
					metrics->Gpu += m_PassTimes[pass];
					metrics->GpuPasses[pass] = m_PassTimes[pass];
				}
				metrics->GpuCull = m_PassTimes.empty() ? 0.0 : m_PassTimes.front();
			}
			frame.TimestampFrame = 0;
			// Culled on the GPU; the slot's last submitted frame reports its visible count.
			metrics->VisibleMeshes = m_Scene.ReadVisible(m_FrameIndex);
		}
		// Write the frame's uniform and instances before acquiring the image.
		const auto offsets = Upload(frame, queue, view);
		upload.End();

		std::uint32_t imageIndex = 0;
		FrameSection acquiring(metrics ? &metrics->AcquireWait : nullptr);
		const VkResult acquire = vkAcquireNextImageKHR(m_Device, swapchain.Get(), timeout,
			frame.ImageAvailable, VK_NULL_HANDLE, &imageIndex);
		acquiring.End();
		if (acquire == VK_ERROR_OUT_OF_DATE_KHR)
			return false;
		if (acquire != VK_SUBOPTIMAL_KHR)
			CheckVulkanResult(acquire, "vkAcquireNextImageKHR");
		if (imageIndex >= m_ImageCount)
			throw std::runtime_error("Acquired swapchain image index is out of range");

		FrameSection submitting(metrics ? &metrics->RecordSubmit : nullptr);
		const bool timed = metrics != nullptr;
		m_Recording = { &frame, &queue, &meshes, bindlessTextures, &offsets, view };
		Record(frame, imageIndex, timed);
		m_Recording = {};
		++m_ResolvedFrames;

		// The binary semaphores serve acquire and present; the timeline value marks this frame.
		VkSemaphoreSubmitInfoKHR acquired{};
		acquired.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
		acquired.semaphore = frame.ImageAvailable;
		acquired.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT_KHR;
		const std::uint64_t value = m_Timeline.GetNextValue();
		std::array<VkSemaphoreSubmitInfoKHR, 2> signals{};
		for (auto& signal : signals)
		{
			signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO_KHR;
			signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT_KHR;
		}
		signals[0].semaphore = m_RenderFinished[imageIndex];
		signals[1].semaphore = m_Timeline.Get();
		signals[1].value = value;
		VkCommandBufferSubmitInfoKHR commandInfo{};
		commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO_KHR;
		commandInfo.commandBuffer = frame.Commands;
		VkSubmitInfo2KHR submission{};
		submission.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2_KHR;
		submission.waitSemaphoreInfoCount = 1;
		submission.pWaitSemaphoreInfos = &acquired;
		submission.commandBufferInfoCount = 1;
		submission.pCommandBufferInfos = &commandInfo;
		submission.signalSemaphoreInfoCount = static_cast<std::uint32_t>(signals.size());
		submission.pSignalSemaphoreInfos = signals.data();
		CheckVulkanResult(m_DeviceOwner.GetCommands().QueueSubmit2(graphics, 1, &submission, VK_NULL_HANDLE),
			"vkQueueSubmit2KHR");
		m_Timeline.MarkSubmitted();
		frame.Submitted = value;
		m_Scene.Commit(m_FrameIndex);
		frame.TimestampFrame = timed ? metrics->Start : 0;

		const VkSwapchainKHR handle = swapchain.Get();
		VkPresentInfoKHR presentation{};
		presentation.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentation.waitSemaphoreCount = 1;
		presentation.pWaitSemaphores = &m_RenderFinished[imageIndex];
		presentation.swapchainCount = 1;
		presentation.pSwapchains = &handle;
		presentation.pImageIndices = &imageIndex;
		submitting.End();
		FrameSection presenting(metrics ? &metrics->PresentWait : nullptr);
		const VkResult result = vkQueuePresentKHR(present, &presentation);
		presenting.End();
		m_FrameIndex = (m_FrameIndex + 1) % m_Frames.size();
		if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
			return false;
		CheckVulkanResult(result, "vkQueuePresentKHR");
		return acquire != VK_SUBOPTIMAL_KHR;
	}
}
