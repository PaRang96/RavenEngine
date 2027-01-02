#include "Renderer/Vulkan/VulkanFrameRenderer.hpp"
#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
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

		// The vertex inputs each engine vertex program reads, kept for the process: pipeline descriptions hold spans of
		// them until the pipeline is created.
		std::span<const ShaderStageVariable> LitVertexInputs()
		{
			static const auto inputs = LitVertexInterface().Inputs;
			return inputs;
		}

		std::span<const ShaderStageVariable> ShadowVertexInputs()
		{
			static const auto inputs = ShadowVertexInterface().Inputs;
			return inputs;
		}

		std::span<const ShaderStageVariable> SpriteVertexInputs()
		{
			static const auto inputs = SpriteVertexInterface().Inputs;
			return inputs;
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

	VulkanColorPipeline::Desc VulkanFrameRenderer::LitPipelineFactory::Describe(VulkanColorPipeline::Mode mode,
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment,
		std::span<const ShaderStageVariable> inputs) const
	{
		using Mode = VulkanColorPipeline::Mode;
		VulkanColorPipeline::Desc desc;
		desc.PipelineMode = mode;
		// Shadow and depth pipelines draw no color; the shadow atlases have the scene's depth format. Outline pipelines
		// draw the outline image, with no motion (V8).
		if (mode == Mode::Outline)
			desc.ColorFormat = OutlineFormat;
		else if (mode != Mode::Shadow && mode != Mode::Depth)
		{
			desc.ColorFormat = m_ColorFormat;
			desc.MotionFormat = SceneMotionFormat;
		}
		desc.DepthFormat = m_DepthFormat;
		desc.TextureLayout = m_TextureLayout;
		desc.FrameLayout = m_FrameLayout;
		desc.SceneLayout = m_SceneLayout;
		desc.VertexWords = vertex;
		desc.FragmentWords = fragment;
		desc.VertexInputs = inputs;
		desc.DepthClamp = m_DepthClamp;
		return desc;
	}

	VulkanFrameRenderer::ShadedPipelines VulkanFrameRenderer::LitPipelineFactory::CreateShaded(
		VulkanColorPipeline::Desc desc) const
	{
		ShadedPipelines pipelines;
		for (std::size_t index = 0; index < pipelines.size(); ++index)
		{
			const auto variant = static_cast<ShadedVariant>(index);
			desc.DebugViews = variant == ShadedVariant::DebugViews;
			desc.GlobalIllumination = variant != ShadedVariant::Sky;
			pipelines[index] = std::make_shared<const VulkanColorPipeline>(m_Device, desc);
		}
		return pipelines;
	}

	std::shared_ptr<const VulkanFrameRenderer::LitPipelines> VulkanFrameRenderer::LitPipelineFactory::Create(
		const LitShaders& shaders) const
	{
		using Mode = VulkanColorPipeline::Mode;
		const auto lit = [&](std::span<const std::uint32_t> fragment, Mode mode, bool cutout = false, bool overdraw = false)
		{
			auto desc = Describe(mode, shaders.Vertex, fragment, LitVertexInputs());
			desc.Cutout = cutout;
			desc.Overdraw = overdraw;
			return std::make_shared<const VulkanColorPipeline>(m_Device, desc);
		};
		const auto shadow = [&](std::span<const std::uint32_t> fragment)
		{
			return std::make_shared<const VulkanColorPipeline>(m_Device,
				Describe(Mode::Shadow, shaders.ShadowVertex, fragment, ShadowVertexInputs()));
		};
		auto pipelines = std::make_shared<LitPipelines>();
		pipelines->Shaded = CreateShaded(Describe(Mode::Prepassed, shaders.Vertex, shaders.Shaded, LitVertexInputs()));
		auto cutout = Describe(Mode::Fill, shaders.Vertex, shaders.Shaded, LitVertexInputs());
		cutout.Cutout = true;
		pipelines->ShadedCutout = CreateShaded(cutout);
		pipelines->Unlit = lit(shaders.Unlit, Mode::Fill);
		pipelines->Normals = lit(shaders.Normals, Mode::Fill);
		pipelines->Lods = lit(shaders.Lods, Mode::Fill);
		if (m_Lines)
			pipelines->Lines = lit(shaders.Wireframe, Mode::Lines);
		pipelines->Shadow = shadow({});
		pipelines->ShadowCutout = shadow(shaders.Shadow);
		// The depth prepass runs the lit vertex program itself, so the shaded pass meets exactly the depth it wrote.
		pipelines->Depth = lit({}, Mode::Depth);
		pipelines->Outline = lit(shaders.Outline, Mode::Outline);
		pipelines->Overdraw = lit(shaders.Shaded, Mode::Prepassed, false, true);
		pipelines->OverdrawCutout = lit(shaders.Shaded, Mode::Fill, true, true);
		return pipelines;
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterialDepth(
		std::span<const std::uint32_t> vertex) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device,
			Describe(VulkanColorPipeline::Mode::Depth, vertex, {}, LitVertexInputs()));
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterialOutline(
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> outline) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device,
			Describe(VulkanColorPipeline::Mode::Outline, vertex, outline, LitVertexInputs()));
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateMaterialShadow(
		std::span<const std::uint32_t> vertex) const
	{
		return std::make_shared<const VulkanColorPipeline>(m_Device,
			Describe(VulkanColorPipeline::Mode::Shadow, vertex, {}, LitVertexInputs()));
	}

	VulkanFrameRenderer::ShadedPipelines VulkanFrameRenderer::LitPipelineFactory::CreateMaterial(
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment) const
	{
		return CreateShaded(Describe(VulkanColorPipeline::Mode::Prepassed, vertex, fragment, LitVertexInputs()));
	}

	std::shared_ptr<const VulkanColorPipeline> VulkanFrameRenderer::LitPipelineFactory::CreateSprite(
		std::span<const std::uint32_t> vertex, std::span<const std::uint32_t> fragment, VulkanColorPipeline::Mode mode,
		bool cutout, bool overdraw) const
	{
		auto desc = Describe(mode, vertex, fragment, SpriteVertexInputs());
		desc.Cutout = cutout;
		desc.Overdraw = overdraw;
		return std::make_shared<const VulkanColorPipeline>(m_Device, desc);
	}

	VulkanFrameRenderer::LitPipelineFactory VulkanFrameRenderer::GetLitPipelineFactory() const
	{
		return { m_DeviceOwner, SceneColorFormat, m_DepthFormat, m_Bindless.GetBindlessLayout(), m_FrameLayout,
			m_Scene.GetLayout(), m_PhysicalDevice.Has(VulkanFeature::FillModeNonSolid),
			m_PhysicalDevice.Has(VulkanFeature::DepthClamp) };
	}

	VulkanFrameRenderer::Pipelines VulkanFrameRenderer::GetPipelines() const
	{
		return { m_Pipelines, m_AntiAliasing.Mode, m_OutputFormat, m_DepthFormat };
	}

	bool VulkanFrameRenderer::IsCurrent(const LitPipelineFactory& factory) const noexcept
	{
		// A pipeline built before a resize stays valid while the attachment formats match.
		return factory.m_ColorFormat == SceneColorFormat && factory.m_DepthFormat == m_DepthFormat;
	}

	void VulkanFrameRenderer::UseLitPipelines(std::shared_ptr<const LitPipelines> pipelines) noexcept
	{
		// Submitted frames may still use the previous pipelines (R3).
		m_Timeline.Retire(std::move(m_Pipelines.Lit));
		m_Pipelines.Lit = std::move(pipelines);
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
		candidate->OverdrawOpaque = factory.CreateSprite(vertex, fragment, Mode::Fill, false, true);
		candidate->OverdrawCutout = factory.CreateSprite(vertex, fragment, Mode::Fill, true, true);
		candidate->OverdrawBlend = factory.CreateSprite(vertex, fragment, Mode::Blend, false, true);
		// Submitted frames may still draw with the previous pipelines (R3).
		m_Timeline.Retire(std::move(m_Pipelines.Sprites));
		m_Pipelines.Sprites = std::move(candidate);
	}

	void VulkanFrameRenderer::ReplaceDebugLinePipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		auto tested = std::make_shared<const VulkanDebugLinePipeline>(m_DeviceOwner, SceneColorFormat, SceneMotionFormat,
			m_DepthFormat, m_FrameLayout, vertex, fragment, false);
		auto onTop = std::make_shared<const VulkanDebugLinePipeline>(m_DeviceOwner, SceneColorFormat, SceneMotionFormat,
			m_DepthFormat, m_FrameLayout, vertex, fragment, true);
		m_Timeline.Retire(std::move(m_Pipelines.DebugLines));
		m_Timeline.Retire(std::move(m_Pipelines.DebugLinesOnTop));
		m_Pipelines.DebugLines = std::move(tested);
		m_Pipelines.DebugLinesOnTop = std::move(onTop);
	}

	void VulkanFrameRenderer::ReplaceOverlayPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment)
	{
		// The overlay draws in display space on the swapchain image, after the output pass's tone map.
		auto candidate = std::make_shared<const VulkanOverlayPipeline>(m_DeviceOwner, m_OutputFormat, VK_FORMAT_UNDEFINED,
			m_Bindless.GetBindlessLayout(), vertex, fragment);
		m_Timeline.Retire(std::move(m_Pipelines.Overlay));
		m_Pipelines.Overlay = std::move(candidate);
	}

	void VulkanFrameRenderer::PrepareToneMapPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment, VulkanPipelineSwaps& swaps)
	{
		auto candidate = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, GetToneMapFormat(),
			m_Bindless.GetBindlessLayout(), vertex, fragment, static_cast<std::uint32_t>(sizeof(ToneMapConstants)), "tone map");
		swaps.Add([this, next = std::move(candidate)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipelines.ToneMap));
			m_Pipelines.ToneMap = std::move(next);
		});
	}

	void VulkanFrameRenderer::PrepareSkyPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment, VulkanPipelineSwaps& swaps)
	{
		// Inside the scene pass: the scene's color, motion and depth.
		auto candidate = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, SceneColorFormat,
			m_Bindless.GetBindlessLayout(), vertex, fragment, static_cast<std::uint32_t>(sizeof(SkyConstants)), "sky",
			VulkanFullscreenPipeline::SceneTargets{ SceneMotionFormat, m_DepthFormat, m_FrameLayout });
		swaps.Add([this, next = std::move(candidate)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipelines.Sky));
			m_Pipelines.Sky = std::move(next);
		});
	}

	void VulkanFrameRenderer::PrepareSmaaPipelines(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> edges, std::span<const std::uint32_t> weights, std::span<const std::uint32_t> blend,
		VulkanPipelineSwaps& swaps)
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
		swaps.Add([this, next = std::move(candidate)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipelines.Smaa));
			m_Pipelines.Smaa = std::move(next);
		});
	}

	void VulkanFrameRenderer::PrepareTemporalPipeline(std::span<const std::uint32_t> vertex,
		std::span<const std::uint32_t> fragment, VulkanPipelineSwaps& swaps)
	{
		// The resolved image keeps the scene's HDR format.
		auto candidate = std::make_shared<const VulkanFullscreenPipeline>(m_DeviceOwner, SceneColorFormat,
			m_Bindless.GetBindlessLayout(), vertex, fragment, static_cast<std::uint32_t>(sizeof(TemporalConstants)),
			"temporal anti-aliasing");
		swaps.Add([this, next = std::move(candidate)]() mutable
		{
			m_Timeline.Retire(std::move(m_Pipelines.Temporal));
			m_Pipelines.Temporal = std::move(next);
		});
	}

	void VulkanFrameRenderer::CreatePipelines(const Shaders& shaders, const Pipelines* reuse)
	{
		if (reuse && reuse->Set.IsComplete() && reuse->Smoothing == m_AntiAliasing.Mode &&
			reuse->OutputFormat == m_OutputFormat && reuse->DepthFormat == m_DepthFormat)
		{
			// Resizing keeps the attachment formats, so the existing pipelines remain valid.
			m_Pipelines = reuse->Set;
			return;
		}
		UseLitPipelines(GetLitPipelineFactory().Create(shaders.Lit));
		ReplaceSpritePipelines(shaders.SpriteVertex, shaders.SpriteFragment);
		ReplaceDebugLinePipeline(shaders.DebugLineVertex, shaders.DebugLineFragment);
		ReplaceOverlayPipeline(shaders.OverlayVertex, shaders.OverlayFragment);
		VulkanPipelineSwaps fullScreen;
		PrepareToneMapPipeline(shaders.ToneMapVertex, shaders.ToneMapFragment, fullScreen);
		PrepareTemporalPipeline(shaders.ToneMapVertex, shaders.TemporalFragment, fullScreen);
		PrepareSmaaPipelines(shaders.ToneMapVertex, shaders.SmaaEdgesFragment, shaders.SmaaWeightsFragment,
			shaders.SmaaBlendFragment, fullScreen);
		PrepareSkyPipeline(shaders.ToneMapVertex, shaders.SkyFragment, fullScreen);
		fullScreen.Commit();
	}

	VulkanFrameRenderer::VulkanFrameRenderer(const VulkanDevice& device, const VulkanPhysicalDevice& physicalDevice,
		const VulkanSwapchain& swapchain, VkRect2D sceneArea, VkExtent2D renderExtent, std::uint32_t graphicsFamily,
		VulkanTextureDescriptors& bindless, VkDescriptorSetLayout frameLayout, VulkanGpuScene& scene, VulkanSkinning& skinning, VulkanDepthRange& depthRange,
		VulkanEnvironment& environment, VulkanExposure& exposure, VulkanLights& lights, VulkanAmbientOcclusion& ambient,
		VulkanBloom& bloom, VulkanOutlines& outlines, VulkanVoxels& voxels, VulkanProbes& probes, const Shaders& shaders,
		VulkanFrameTimeline& timeline, const QualityTier& quality, const AntiAliasingSetup& antiAliasing,
		const Pipelines* reuse)
		: m_DeviceOwner(device), m_PhysicalDevice(physicalDevice), m_Timeline(timeline), m_Bindless(bindless),
		  m_Device(device.Get()), m_FrameLayout(frameLayout), m_Scene(scene), m_Skinning(skinning), m_DepthRange(depthRange),
		  m_Environment(environment), m_Exposure(exposure), m_Lights(lights), m_Ambient(ambient), m_Bloom(bloom), m_Outlines(outlines),
		  m_Voxels(voxels), m_Probes(probes),
		  m_AntiAliasing(antiAliasing), m_SceneArea(sceneArea), m_RenderExtent(renderExtent),
		  m_Quality(quality)
	{
		if (m_Device == VK_NULL_HANDLE || swapchain.Get() == VK_NULL_HANDLE ||
			swapchain.GetImageViews().empty())
			throw std::runtime_error("A drawable swapchain is required for the frame renderer");
		if (quality.Sun.Resolution == 0 || quality.AmbientDivisor == 0 || quality.BloomLevels == 0 ||
			quality.BloomLevels > VulkanBloom::MaxLevels || quality.ShadowedLights > MaxShadowedLights)
			throw std::invalid_argument("The quality tier's sizes and counts are out of range");
		// Each shadowed light may be a point light, six tiles.
		m_LocalShadowRows = std::max((quality.ShadowedLights * 6 + LocalShadowTilesPerRow - 1) / LocalShadowTilesPerRow, 1u);

		try
		{
			// The camera, each shadow cascade, each shadowed local light, the outlines, the voxel copy's level and, with
			// occlusion culling, the camera's late list cull into their own commands (T3, V6b, V8, G1; docs/CrowdsDesign.md,
			// section 21).
			m_Scene.ReserveViews(LateCameraView + 1);
			m_OutputFormat = swapchain.GetFormat();
			m_DepthFormat = SelectDepthFormat(physicalDevice);
			m_Voxels.UseSceneFormats(SceneColorFormat, SceneMotionFormat, m_DepthFormat);
			m_Probes.UseSceneFormats(SceneColorFormat, SceneMotionFormat, m_DepthFormat);
			CreatePipelines(shaders, reuse);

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

			// One frame set per slot: the frame uniform in its slot's upload ring (R4) and the local lights' four
			// buffers (V6).
			const std::array<VkDescriptorPoolSize, 2> frameSizes{ {
				{ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, static_cast<std::uint32_t>(m_Frames.size()) },
				{ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, static_cast<std::uint32_t>(VulkanLights::BufferCount * m_Frames.size()) } } };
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
				// The slot's local lights, clusters, shadow matrices and decals stay where they are; only the uniform
				// moves with the ring.
				const auto buffers = m_Lights.GetBuffers(index);
				std::array<VkWriteDescriptorSet, VulkanLights::BufferCount> writes{};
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

	void VulkanFrameRenderer::Resize(const VulkanSwapchain& swapchain, VkRect2D sceneArea, VkExtent2D renderExtent)
	{
		// The frames in flight use the graph's images and the descriptor sets that BuildGraph writes.
		for (const auto& frame : m_Frames)
			m_Timeline.Wait(frame.Submitted);
		m_SceneArea = sceneArea;
		m_RenderExtent = renderExtent;
		ForgetDrawnDepth();
		// Dropped first, so the old and the new images never take memory together.
		m_Graph.reset();
		m_GraphFrames = 0;
		BuildGraph(swapchain);
	}

	void VulkanFrameRenderer::BuildGraph(const VulkanSwapchain& swapchain)
	{
		m_Graph = std::make_unique<VulkanRenderGraph>(m_DeviceOwner, m_PhysicalDevice, m_Bindless, swapchain.GetExtent(),
			m_SceneArea, m_RenderExtent, m_OutputFormat,
			swapchain.GetImages(), swapchain.GetImageViews());
		DeclareImages();
		AddPreparePasses();
		AddShadowPasses();
		AddScenePasses();
		AddOutlinePasses();
		AddOutputPasses();
		auto& graph = *m_Graph;
		graph.Compile();
		// The frame trace has a column for each pass, up to MaxTimedPasses.
		if (graph.GetPassNames().size() > MaxTimedPasses)
			throw std::logic_error("The frame's render graph has " + std::to_string(graph.GetPassNames().size()) +
				" passes; the frame trace times at most " + std::to_string(MaxTimedPasses));
		for (std::size_t slot = 0; slot < VulkanRenderGraph::FrameSlots; ++slot)
		{
			m_Ambient.BindTargets(slot, graph.GetView(m_AmbientTraced, slot), graph.GetView(m_AmbientBlurred, slot));
			m_Probes.BindSurfaceTarget(VulkanProbes::SurfacePass::Light, slot, graph.GetView(m_ProbeLight, slot));
			m_Probes.BindSurfaceTarget(VulkanProbes::SurfacePass::Reflections, slot, graph.GetView(m_Reflections, slot));
			if (m_ScreenProbes != 0)
			{
				m_Probes.BindSurfaceTarget(VulkanProbes::SurfacePass::ScreenProbes, slot, graph.GetView(m_ScreenProbes, slot));
				m_Probes.BindSurfaceTarget(VulkanProbes::SurfacePass::ScreenProbeFilter, slot,
					graph.GetView(m_FilteredProbes, slot));
			}
			std::array<VkImageView, VulkanBloom::MaxLevels> levels{};
			for (std::size_t level = 0; level < m_BloomLevels.size(); ++level)
				levels[level] = graph.GetView(m_BloomLevels[level], slot);
			m_Bloom.BindTargets(slot, std::span(levels).first(m_BloomLevels.size()));
			m_Outlines.BindTargets(slot, graph.GetView(m_OutlineEdges, slot), graph.GetView(m_OutlineTiles, slot));
		}
	}

	void VulkanFrameRenderer::DeclareImages()
	{
		auto& graph = *m_Graph;
		// Images without a size of their own have the scene's render size. What is made for the display's pixels, from
		// the tone map on, has the scene area's.
		const auto area = m_SceneArea.extent;
		m_SceneColor = graph.AddImage({ "Scene color", SceneColorFormat });
		m_SceneMotion = graph.AddImage({ "Scene motion", SceneMotionFormat });
		const auto mode = m_AntiAliasing.Mode;
		// The anti-aliased scene; each slot's copy is the next frame's history (V-C).
		if (mode == AntiAliasing::Temporal)
			m_Resolved = graph.AddImage({ "Resolved color", SceneColorFormat });
		if (mode == AntiAliasing::Smaa)
		{
			m_Display = graph.AddImage({ "Display color", SmaaDisplayFormat, area });
			m_SmaaEdges = graph.AddImage({ "SMAA edges", VK_FORMAT_R8G8_UNORM, area });
			m_SmaaWeights = graph.AddImage({ "SMAA weights", VK_FORMAT_R8G8B8A8_UNORM, area });
		}
		m_SceneDepth = graph.AddImage({ "Scene depth", m_DepthFormat });
		// The shadow atlases are written and read within their frame, so every frame slot shares one of each
		// (CQ2-RRES-12): about 117 MB less at the default sun shadow, more at higher shadow quality.
		m_ShadowAtlas = graph.AddImage({ "Shadow atlas", m_DepthFormat, { m_Quality.Sun.Resolution * 2, m_Quality.Sun.Resolution * 2 }, 1,
			true });
		m_LocalShadowAtlas = graph.AddImage({ "Local shadow atlas", m_DepthFormat,
			{ LocalShadowTile * LocalShadowTilesPerRow, LocalShadowTile * m_LocalShadowRows }, 1, true });
		// Ambient occlusion at a fraction of the scene's render size, half at high quality, traced then blurred
		// (docs/VisualQualityDesign.md, V7, V10).
		m_AmbientTraced = graph.AddImage({ "Ambient occlusion", AmbientFormat, {}, m_Quality.AmbientDivisor });
		m_AmbientBlurred = graph.AddImage({ "Ambient occlusion, blurred", AmbientFormat, {}, m_Quality.AmbientDivisor });
		// The probes' light on the same texels, so the scene pass upsamples both by the same depths (G3).
		m_ProbeLight = graph.AddImage({ "Probe light", AmbientFormat, {}, m_Quality.AmbientDivisor });
		// And the glossy reflections (G5).
		m_Reflections = graph.AddImage({ "Reflections", AmbientFormat, {}, m_Quality.AmbientDivisor * m_Quality.ReflectionScale });
		// And the screen probes where the tier gathers (GI-G step 6): a row of four texels for each tile of the render
		// size, as traced and as filtered.
		m_ScreenProbes = 0;
		m_FilteredProbes = 0;
		if (const auto tile = m_Quality.ScreenProbeTile; tile != 0)
		{
			const VkExtent2D probes{ (m_RenderExtent.width + tile - 1) / tile * VulkanProbes::ScreenProbeTexels,
				(m_RenderExtent.height + tile - 1) / tile };
			m_ScreenProbes = graph.AddImage({ "Screen probes", AmbientFormat, probes });
			m_FilteredProbes = graph.AddImage({ "Filtered screen probes", AmbientFormat, probes });
		}
		// Bloom's chain, each level half the size of the one before (V8), as many levels as the tier has (V10).
		m_BloomLevels.resize(m_Quality.BloomLevels);
		for (std::size_t level = 0; level < m_BloomLevels.size(); ++level)
		{
			const std::uint32_t divisor = 2u << level;
			m_BloomLevels[level] = graph.AddImage({ "Bloom 1/" + std::to_string(divisor), BloomFormat, {}, divisor });
		}
		// Outlines (V8, V10): the outlined meshes with their own depth, then each display pixel's line and, one texel per
		// tile, whether the tile has any.
		m_Outline = graph.AddImage({ "Outline", OutlineFormat });
		m_OutlineDepth = graph.AddImage({ "Outline depth", m_DepthFormat });
		m_OutlineEdges = graph.AddImage({ "Outline edges", OutlineFormat, area });
		constexpr std::uint32_t tile = VulkanOutlines::TileTexels;
		m_OutlineTiles = graph.AddImage({ "Outline tiles", OutlineFormat,
			{ (area.width + tile - 1) / tile, (area.height + tile - 1) / tile } });
	}

	// Characters' vertices, uploads, culling, the local lights' clusters and the sky's maps: compute work before any
	// drawing.
	void VulkanFrameRenderer::AddPreparePasses()
	{
		auto& graph = *m_Graph;
		// Characters are skinned once, for every pass that draws them (docs/SkeletalAnimationDesign.md, A3).
		graph.AddPass({ "Skinning", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { m_Skinning.Record(context.Commands, context.Slot); } });
		m_PreparePass = graph.GetPassNames().size();
		graph.AddPass({ "Prepare", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordPrepare(context); } });

		// Each cluster's list of the local lights and decals that reach it (V6, V8).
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

		// The voxel copy's level that changed or that the camera left, if any (docs/GlobalIlluminationDesign.md, G1):
		// its own images, outside the graph, drawn without attachments.
		graph.AddPass({ "Voxels", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordVoxelize(context); } });
		// Then the probes whose turn it is trace through it (G2): their own atlases, outside the graph, in compute.
		graph.AddPass({ "Probes", {}, std::nullopt, false, {},
			[this](const VulkanRenderGraph::PassContext& context) { RecordProbes(context); } });
	}

	// The camera's depth, ambient occlusion and the probes' light from it, the lit scene, and the measurements later
	// frames use.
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
			[this](const VulkanRenderGraph::PassContext& context) { RecordDepth(context, VulkanGpuScene::CameraView); } });
		// Occlusion culling (docs/CrowdsDesign.md, section 21): the depth pyramid from that depth and the late list's
		// culling against it, then the late list's depth. A renderer without it has neither pass.
		m_OcclusionPass.reset();
		if (m_Quality.Occlusion)
		{
			m_OcclusionPass = graph.GetPassNames().size();
			graph.AddPass({ "Occlusion", {}, std::nullopt, false, { { m_SceneDepth, RenderImageRead::Compute } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOcclusion(context); } });
			VulkanRenderGraph::Attachment late{ m_SceneDepth, VK_ATTACHMENT_LOAD_OP_LOAD, {} };
			graph.AddPass({ "Late depth", {}, late, false, {},
				[this](const VulkanRenderGraph::PassContext& context) { RecordDepth(context, LateCameraView); } });
		}
		// Ambient occlusion from the camera's depth, traced at half resolution and then blurred by depth (V7).
		graph.AddPass({ "Ambient occlusion", {}, std::nullopt, false, { { m_SceneDepth, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordAmbientTrace(context); }, { m_AmbientTraced } });
		graph.AddPass({ "Ambient occlusion blur", {}, std::nullopt, false, { { m_AmbientTraced, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordAmbientBlur(context); }, { m_AmbientBlurred } });
		AddSurfacePasses();
		VulkanRenderGraph::Attachment depth{ m_SceneDepth, VK_ATTACHMENT_LOAD_OP_LOAD, {} };
		// Surfaces that write no motion leave it to the camera (RavenCameraMotion).
		VulkanRenderGraph::Attachment motion{ m_SceneMotion, VK_ATTACHMENT_LOAD_OP_CLEAR, {} };
		motion.Clear.color = { { 65504.0f, 65504.0f, 0.0f, 0.0f } };
		graph.AddPass({ "Scene", { color, motion }, depth, false,
			{ { m_ShadowAtlas, RenderImageRead::Fragment }, { m_LocalShadowAtlas, RenderImageRead::Fragment },
				{ m_AmbientBlurred, RenderImageRead::Fragment }, { m_ProbeLight, RenderImageRead::Fragment },
				{ m_Reflections, RenderImageRead::Fragment } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordScene(context); } });

		// The scene's luminance, which automatic exposure adapts to (V5); it records nothing for a manual camera.
		graph.AddPass({ "Exposure", {}, std::nullopt, false, { { m_SceneColor, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context)
			{
				const auto& queue = *m_Recording.Queue;
				if (!queue.Look.AutoExposure || !MeasuresExposure(m_Recording.View))
					return;
				m_Exposure.Record(context.Commands, context.Slot, m_Recording.Bindless,
					{ m_Graph->GetBindlessElement(m_SceneColor, context.Slot), m_RenderExtent.width, m_RenderExtent.height,
						1.0f / std::max(queue.Frame.Exposure.X, 1.0e-30f) });
			} });

		// The depth the camera drew, which later frames fit their shadow cascades to (T8).
		graph.AddPass({ "Depth range", {}, std::nullopt, false, { { m_SceneDepth, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context)
			{
				m_DepthRange.Record(context.Commands, context.Slot, m_Recording.Bindless,
					{ m_Graph->GetBindlessElement(m_SceneDepth, context.Slot), m_RenderExtent.width, m_RenderExtent.height, 0 });
			} });
	}

	// The probes' light on the surfaces in the depth, at ambient occlusion's size (G3): with the gather, the screen
	// probes' rays and their filter first, then their light with the previous frame's as history (GI-G step 6). Then
	// the glossy reflections of the same surfaces, traced through the voxel copy (G5).
	void VulkanFrameRenderer::AddSurfacePasses()
	{
		using Pass = VulkanProbes::SurfacePass;
		auto& graph = *m_Graph;
		const auto add = [&](const char* name, Pass pass, std::vector<std::pair<VulkanRenderGraph::ImageId,
			RenderImageRead>> reads, VulkanRenderGraph::ImageId target)
		{
			graph.AddPass({ name, {}, std::nullopt, false, std::move(reads),
				[this, pass](const VulkanRenderGraph::PassContext& context) { RecordSurfacePass(context, pass); }, { target } });
		};
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> depth{ m_SceneDepth, RenderImageRead::Compute };
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> previousColor{ m_SceneColor,
			RenderImageRead::ComputePrevious };
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> shadows{ m_ShadowAtlas, RenderImageRead::Compute };
		std::vector<std::pair<VulkanRenderGraph::ImageId, RenderImageRead>> lightReads{ depth };
		if (m_ScreenProbes != 0)
		{
			add("Screen probes", Pass::ScreenProbes, { depth, previousColor, shadows }, m_ScreenProbes);
			add("Screen probe filter", Pass::ScreenProbeFilter, { depth, { m_ScreenProbes, RenderImageRead::Compute } },
				m_FilteredProbes);
			lightReads.insert(lightReads.end(), { { m_FilteredProbes, RenderImageRead::Compute },
				{ m_ProbeLight, RenderImageRead::ComputePrevious }, { m_SceneDepth, RenderImageRead::ComputePrevious } });
		}
		add("Probe light", Pass::Light, std::move(lightReads), m_ProbeLight);
		add("Reflections", Pass::Reflections, { depth, previousColor, shadows }, m_Reflections);
	}

	// Outlines (V8, V10): the outlined meshes drawn alone into the outline image, nearest first, then the edge pass
	// turns it into lines, tile by tile; the output pass draws them over the display colors where a tile has any. The
	// images are not cleared unless a frame has outlines, so a world without any pays only for the empty passes.
	void VulkanFrameRenderer::AddOutlinePasses()
	{
		auto& graph = *m_Graph;
		const VulkanRenderGraph::Attachment outline{ m_Outline, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} };
		const VulkanRenderGraph::Attachment depth{ m_OutlineDepth, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} };
		graph.AddPass({ "Outlines", { outline }, depth, false, { { m_SceneDepth, RenderImageRead::Fragment } },
			[this](const VulkanRenderGraph::PassContext& context) { RecordOutlines(context); } });
		graph.AddPass({ "Outline edges", {}, std::nullopt, false, { { m_Outline, RenderImageRead::Compute } },
			[this](const VulkanRenderGraph::PassContext& context)
			{
				if (!UsesOutlines())
					return;
				// Lines keep their width in display pixels whatever the scene's render size.
				const auto lines = m_Graph->GetExtent(m_OutlineEdges);
				const auto outlined = m_Graph->GetExtent(m_Outline);
				m_Outlines.Record(context.Commands, context.Slot, m_Recording.Bindless,
					{ m_Graph->GetBindlessElement(m_Outline, context.Slot), lines.width, lines.height, 0,
						outlined.width, outlined.height });
			}, { m_OutlineEdges, m_OutlineTiles } });
	}

	// The scene reaches the display through the anti-aliasing chosen (V-C).
	void VulkanFrameRenderer::AddOutputPasses()
	{
		auto& graph = *m_Graph;
		const auto mode = m_AntiAliasing.Mode;
		// Full-screen passes write every pixel, so their targets' previous contents are not loaded. The output is
		// cleared to black when the scene covers only part of it (the view rectangle, docs/EditorDesign.md, section 3.5).
		const auto outputExtent = graph.GetExtent(VulkanRenderGraph::Output);
		const bool wholeOutput = m_SceneArea.offset.x == 0 && m_SceneArea.offset.y == 0 &&
			m_SceneArea.extent.width == outputExtent.width && m_SceneArea.extent.height == outputExtent.height;
		VkClearValue black{};
		black.color = { { 0.0f, 0.0f, 0.0f, 1.0f } };
		const VulkanRenderGraph::Attachment output{ VulkanRenderGraph::Output,
			wholeOutput ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR, black };
		// Bloom glows from the image the output pass tone-maps: under TAA the resolved one, which does not shimmer.
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> bloom{ m_BloomLevels[0], RenderImageRead::Fragment };
		// The output pass draws the outlines' lines (V8, V10), after the anti-aliasing resolve.
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> edges{ m_OutlineEdges, RenderImageRead::Fragment };
		const std::pair<VulkanRenderGraph::ImageId, RenderImageRead> tiles{ m_OutlineTiles, RenderImageRead::Fragment };
		if (mode == AntiAliasing::Temporal)
		{
			// Temporal anti-aliasing resolves the scene with the previous frame's resolved image (V-C).
			graph.AddPass({ "Temporal", { { m_Resolved, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} } }, std::nullopt, false,
				{ { m_SceneColor, RenderImageRead::Fragment }, { m_SceneMotion, RenderImageRead::Fragment },
					{ m_SceneDepth, RenderImageRead::Fragment }, { m_Resolved, RenderImageRead::FragmentPrevious } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordTemporal(context); } });
			AddBloomPass(m_Resolved);
			graph.AddPass({ "Output", { output }, std::nullopt, false, { { m_Resolved, RenderImageRead::Fragment }, bloom, edges, tiles },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
		}
		else if (mode == AntiAliasing::Smaa)
		{
			// SMAA works on the tone-mapped, gamma-encoded image; its last pass writes the display (T18). Pixels
			// without edges discard in the first pass, so its target starts cleared.
			AddBloomPass(m_SceneColor);
			graph.AddPass({ "Tone map", { { m_Display, VK_ATTACHMENT_LOAD_OP_DONT_CARE, {} } }, std::nullopt, false,
				{ { m_SceneColor, RenderImageRead::Fragment }, bloom, edges, tiles },
				[this](const VulkanRenderGraph::PassContext& context) { RecordToneMap(context, m_SceneColor, true); } });
			graph.AddPass({ "SMAA edges", { { m_SmaaEdges, VK_ATTACHMENT_LOAD_OP_CLEAR, {} } }, std::nullopt, false,
				{ { m_Display, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context)
				{
					const auto constants = GetSmaaConstants(context);
					m_Pipelines.Smaa->Edges->Record(context.Commands, m_Recording.Bindless, constants);
				} });
			graph.AddPass({ "SMAA weights", { { m_SmaaWeights, VK_ATTACHMENT_LOAD_OP_CLEAR, {} } }, std::nullopt, false,
				{ { m_SmaaEdges, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context)
				{
					const auto constants = GetSmaaConstants(context);
					m_Pipelines.Smaa->Weights->Record(context.Commands, m_Recording.Bindless, constants);
				} });
			graph.AddPass({ "Output", { output }, std::nullopt, false,
				{ { m_Display, RenderImageRead::Fragment }, { m_SmaaWeights, RenderImageRead::Fragment } },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
		}
		else
		{
			AddBloomPass(m_SceneColor);
			graph.AddPass({ "Output", { output }, std::nullopt, false, { { m_SceneColor, RenderImageRead::Fragment }, bloom, edges, tiles },
				[this](const VulkanRenderGraph::PassContext& context) { RecordOutput(context); } });
		}
	}

	void VulkanFrameRenderer::AddBloomPass(VulkanRenderGraph::ImageId input)
	{
		std::vector<VulkanRenderGraph::ImageId> levels(m_BloomLevels.begin(), m_BloomLevels.end());
		m_Graph->AddPass({ "Bloom", {}, std::nullopt, false, { { input, RenderImageRead::Compute } },
			[this, input](const VulkanRenderGraph::PassContext& context)
			{
				if (!UsesBloom())
					return;
				std::array<VulkanBloom::Level, VulkanBloom::MaxLevels> levels{};
				for (std::size_t level = 0; level < m_BloomLevels.size(); ++level)
					levels[level] = { m_Graph->GetGeneralBindlessElement(m_BloomLevels[level], context.Slot),
						m_Graph->GetExtent(m_BloomLevels[level]) };
				m_Bloom.Record(context.Commands, context.Slot, m_Recording.Bindless,
					m_Graph->GetBindlessElement(input, context.Slot), m_Graph->GetExtent(input),
					std::span(levels).first(m_BloomLevels.size()));
			}, std::move(levels) });
	}

	// Bloom shows the scene's light, so the views that do not show it go without, as they do without exposure.
	bool VulkanFrameRenderer::UsesBloom() const noexcept
	{
		return m_Recording.Queue->Look.BloomStrength > 0.0f && MeasuresExposure(m_Recording.View);
	}

	bool VulkanFrameRenderer::UsesOutlines() const noexcept
	{
		return m_Scene.HasOutlines() && m_Scene.GetDrawCount() != 0;
	}

	void VulkanFrameRenderer::RecordToneMap(const VulkanRenderGraph::PassContext& context, VulkanRenderGraph::ImageId input,
		bool encodeSrgb) const
	{
		// The camera's look (V5): white balance as gains that make the chosen temperature white at unchanged
		// luminance, contrast, saturation, the tone curve and the grading table.
		const auto& look = m_Recording.Queue->Look;
		const Vec3 white = ColorFromTemperature(6500.0f);
		const Vec3 chosen = ColorFromTemperature(look.WhiteBalance);
		ToneMapConstants constants;
		constants.Input = m_Graph->GetBindlessElement(input, context.Slot);
		constants.EncodeSrgb = encodeSrgb ? 1u : 0u;
		constants.Origin[0] = context.Origin.x;
		constants.Origin[1] = context.Origin.y;
		constants.SceneScale[0] = static_cast<float>(m_RenderExtent.width) / static_cast<float>(context.Extent.width);
		constants.SceneScale[1] = static_cast<float>(m_RenderExtent.height) / static_cast<float>(context.Extent.height);
		static_assert(static_cast<std::uint32_t>(ECS::CameraToneMapper::AgX) == RAVEN_TONE_MAPPER_AGX &&
			static_cast<std::uint32_t>(ECS::CameraToneMapper::Neutral) == RAVEN_TONE_MAPPER_NEUTRAL &&
			static_cast<std::uint32_t>(ECS::CameraToneMapper::Aces) == RAVEN_TONE_MAPPER_ACES);
		constants.Curve = static_cast<std::uint32_t>(look.ToneMapper);
		constants.Table = look.GradingTable;
		constants.Balance = { white.X / chosen.X, white.Y / chosen.Y, white.Z / chosen.Z, look.Contrast };
		constants.Saturation = look.Saturation;
		if (UsesBloom())
		{
			constants.Bloom = m_Graph->GetBindlessElement(m_BloomLevels[0], context.Slot);
			constants.BloomStrength = look.BloomStrength;
			constants.BloomLevels = static_cast<std::uint32_t>(m_BloomLevels.size());
		}
		const auto view = m_Recording.View;
		constants.Show = view == RenderView::Overdraw ? RAVEN_SHOW_OVERDRAW : ShowsValues(view) ? RAVEN_SHOW_VALUES : RAVEN_SHOW_LOOK;
		// Outlines and sharpening are a look over the picture; the views of values and counts show the values alone
		// (T14). The queue's sharpening is 0 without temporal anti-aliasing.
		if (constants.Show == RAVEN_SHOW_LOOK)
			constants.Sharpening = m_Recording.Queue->Sharpening;
		if (UsesOutlines() && constants.Show == RAVEN_SHOW_LOOK)
		{
			constants.Outline = m_Graph->GetBindlessElement(m_OutlineEdges, context.Slot);
			constants.OutlineTiles = m_Graph->GetBindlessElement(m_OutlineTiles, context.Slot);
		}
		m_Pipelines.ToneMap->Record(context.Commands, m_Recording.Bindless, constants);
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
		constants.Origin[0] = context.Origin.x;
		constants.Origin[1] = context.Origin.y;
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
		for (auto& table : m_MaterialPipelines)
			table.clear();
		m_MaterialShadows.clear();
		m_MaterialDepths.clear();
		m_MaterialOutlines.clear();
		m_Pipelines = {};
	}

	void VulkanFrameRenderer::PlanIndirectLight(const VulkanDrawQueue& queue, RenderView view, FrameUniformData& frameData,
		std::optional<VulkanVoxels::Selection>& voxelized, VulkanProbes::Plan& probed)
	{
		// GI (docs/GlobalIlluminationDesign.md): the voxel copy's fill this frame, if any (G1), and the probe grids and
		// the probes this frame updates (G2), placed around the view (G5b); the view's centre ray gives its forward
		// direction for any projection.
		if (!KeepsVoxels(view))
			return;
		const Vec3 viewer{ queue.Frame.CameraPosition.X, queue.Frame.CameraPosition.Y, queue.Frame.CameraPosition.Z };
		const Mat4 clipToWorld = InverseMatrix(queue.UnjitteredViewProjection);
		const auto unproject = [&](float depth)
		{
			const Vec4 point = clipToWorld * Vec4{ 0.0f, 0.0f, depth, 1.0f };
			return Vec3{ point.X / point.W, point.Y / point.W, point.Z / point.W };
		};
		// Reverse-Z (T5): 1 is the near plane.
		const Vec3 front = unproject(1.0f);
		const Vec3 beyond = unproject(0.5f);
		const Vec3 forward = TryNormalize(Vec3{ beyond.X - front.X, beyond.Y - front.Y, beyond.Z - front.Z })
			.value_or(Vec3{ 0.0f, 0.0f, -1.0f });
		const auto giView = PlaceGlobalIllumination(viewer, forward, unproject);
		voxelized = m_Voxels.Select(giView, m_Quality.VoxelFillParts);
		const auto levels = m_Voxels.GetLevels(voxelized);
		std::copy(levels.begin(), levels.end(), std::begin(frameData.VoxelLevels));
		const auto [cascades, updates] = GetProbeBudget(view);
		probed = m_Probes.PlanFrame(giView, cascades, updates);
		if (cascades != 0)
		{
			std::copy(probed.Placements.begin(), probed.Placements.end(), std::begin(frameData.ProbeCascades));
			frameData.Probes = { std::bit_cast<float>(m_Probes.GetIrradianceElement()),
				std::bit_cast<float>(m_Probes.GetDistanceElement()), 0.0f, 0.0f };
			frameData.ProbePlacements = { std::bit_cast<float>(m_Probes.GetPlacementElement()), 0.0f, 0.0f, 0.0f };
		}
	}

	void VulkanFrameRenderer::ListLocalLights(const VulkanDrawQueue& queue, const Vec3& viewer, const VulkanProbes::Plan& probed,
		FrameUniformData& frameData)
	{
		// The local lights and decals that reach the view (V6, V8), then the lights that reach only the probes (G4).
		const auto reach = VulkanProbes::GetReach(probed);
		const auto listed = m_Lights.Upload(m_FrameIndex, queue.LocalLights, queue.Decals, queue.Frame.View,
			queue.UnjitteredViewProjection, viewer, m_Quality.ShadowedLights, LocalShadowTilesPerRow * m_LocalShadowRows,
			reach ? &*reach : nullptr);
		frameData.Probes.Z = std::bit_cast<float>(listed.Reaching);
		if (reach)
			ForgetChangedLight(frameData, queue.LocalLights);
		m_LightCounts[m_FrameIndex] = listed.Count + listed.DecalCount;
		frameData.LocalLights.X = std::bit_cast<float>(listed.Count);
		frameData.LocalLights.Z = std::bit_cast<float>(listed.DecalCount);
		frameData.LocalLights.W = std::bit_cast<float>(m_Quality.SoftLocalShadows ? 1u : 0u);
		if (listed.Count + listed.DecalCount != 0)
		{
			// The depth slices cover only the depths the lights and decals reach: nearer and farther pixels, which none
			// reaches, fall into the first and last slices.
			const float nearDepth = std::max(std::max(listed.NearDepth, frameData.ClusterProjection.Z), 0.01f);
			const float farDepth = std::max(std::min(listed.FarDepth, frameData.ClusterProjection.W), nearDepth * 1.5f);
			const float scale = static_cast<float>(ClusterSlices) / std::log2(farDepth / nearDepth);
			frameData.Clusters.X = scale;
			frameData.Clusters.Y = -std::log2(nearDepth) * scale;
		}
	}

	void VulkanFrameRenderer::PushCullInputs(Frame& frame, const VulkanDrawQueue& queue, RenderView view, RingOffsets& offsets)
	{
		const auto localShadows = m_Lights.GetShadows(m_FrameIndex);
		// The views' culling planes: the camera's frustum, then each cascade's caster volume. Each list fits the
		// space Upload reserved for it.
		static_assert(ViewFrustum::PlaneCount <= MaxShadowCullPlanes, "the camera's planes fit a cascade's reservation");
		static_assert(std::tuple_size_v<decltype(VulkanLights::ShadowLight::Planes)> <= MaxShadowCullPlanes);
		std::array<Vec4, ViewFrustum::PlaneCount> camera{};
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
		// Then the box of the voxel copy's level this frame fills, if any (G1).
		if (offsets.Voxelized)
		{
			const auto box = m_Voxels.GetCullPlanes(*offsets.Voxelized);
			offsets.VoxelPlanes = frame.Ring.Push(std::as_bytes(std::span(box)));
		}
		// Then, where the frame culls by occlusion, the rows of the matrix the camera's depth is drawn with, jitter
		// included, which the late list projects boxes through (docs/CrowdsDesign.md, section 21).
		if (Occludes(view))
		{
			std::array<Vec4, 4> rows{};
			const auto& matrix = queue.Frame.ViewProjection;
			for (std::size_t row = 0; row < rows.size(); ++row)
				rows[row] = { matrix(row, 0), matrix(row, 1), matrix(row, 2), matrix(row, 3) };
			offsets.Occlusion = frame.Ring.Push(std::as_bytes(std::span(rows)));
		}
	}

	VulkanFrameRenderer::RingOffsets VulkanFrameRenderer::Upload(Frame& frame, const VulkanDrawQueue& queue, RenderView view)
	{
		// Upload completes the frame uniform's per-slot fields: this slot's images, the debug view, the sky's maps,
		// the listed local lights and their fitted cluster slices.
		auto frameData = queue.Frame;
		frameData.Shadow.X = std::bit_cast<float>(m_Graph->GetBindlessElement(m_ShadowAtlas, m_FrameIndex));
		frameData.Debug.X = std::bit_cast<float>(static_cast<std::uint32_t>(GetDebugView(view)));
		// The sky's maps for this slot, which this frame's Environment pass builds before the scene draws when they
		// are missing or stale; while a photograph loads (no inputs), the sky lights evenly.
		const auto maps = queue.Environment ? m_Environment.GetShadingMaps(m_FrameIndex) : VulkanEnvironment::Maps{};
		frameData.Environment = { std::bit_cast<float>(maps.Specular), std::bit_cast<float>(maps.Diffuse),
			std::bit_cast<float>(maps.Table), std::bit_cast<float>(VulkanEnvironment::SpecularLevels) };
		const Vec3 viewer{ queue.Frame.CameraPosition.X, queue.Frame.CameraPosition.Y, queue.Frame.CameraPosition.Z };
		std::optional<VulkanVoxels::Selection> voxelized;
		VulkanProbes::Plan probed;
		PlanIndirectLight(queue, view, frameData, voxelized, probed);
		ListLocalLights(queue, viewer, probed, frameData);
		// Ambient occlusion where the view has the depth prepass it is traced from (V7).
		const auto ambientExtent = m_Graph->GetExtent(m_AmbientBlurred);
		frameData.AmbientOcclusion = { std::bit_cast<float>(UsesDepthPrepass(view) ?
			m_Graph->GetBindlessElement(m_AmbientBlurred, m_FrameIndex) : 0u), static_cast<float>(m_Quality.AmbientDivisor),
			static_cast<float>(ambientExtent.width), static_cast<float>(ambientExtent.height) };
		// The probes' light where the light pass draws it (G3).
		frameData.Probes.W = std::bit_cast<float>(LightsFromProbes(view) ? m_Graph->GetBindlessElement(m_ProbeLight, m_FrameIndex) :
			0u);
		// And the reflections where that pass traces them (G5).
		frameData.Reflections.X = std::bit_cast<float>(Reflects(view) ?
			m_Graph->GetBindlessElement(m_Reflections, m_FrameIndex) : 0u);
		frameData.Reflections.Y = static_cast<float>(m_Quality.ReflectionScale);
		frameData.LocalShadows = { std::bit_cast<float>(m_Graph->GetBindlessElement(m_LocalShadowAtlas, m_FrameIndex)),
			std::bit_cast<float>(LocalShadowTilesPerRow), 1.0f / static_cast<float>(LocalShadowTile * LocalShadowTilesPerRow),
			1.0f / static_cast<float>(LocalShadowTile * m_LocalShadowRows) };
		// The scene's depth, which Visible outlines are tested against (V8).
		frameData.Outline.X = std::bit_cast<float>(m_Graph->GetBindlessElement(m_SceneDepth, m_FrameIndex));
		const auto uniform = std::as_bytes(std::span(&frameData, 1));
		const auto lines = std::as_bytes(queue.DebugLines);
		const auto linesOnTop = std::as_bytes(queue.DebugLinesOnTop);
		const auto overlay = std::as_bytes(queue.Overlay);
		VkDeviceSize required = VulkanUploadRing::Align(VulkanUploadRing::Align(VulkanUploadRing::Align(
			VulkanUploadRing::Align(uniform.size()) + lines.size()) + linesOnTop.size()) + overlay.size()) +
			m_Scene.GetPlannedBytes() + m_Skinning.GetPlannedBytes();
		for (const auto& upload : queue.Uploads)
			required += VulkanUploadRing::Align(upload.Pixels.size());
		required += (1 + MaxShadowCascades) * VulkanUploadRing::Align(MaxShadowCullPlanes * sizeof(Vec4));
		required += MaxShadowedLights * VulkanUploadRing::Align(sizeof(VulkanLights::ShadowLight::Planes));
		required += VulkanUploadRing::Align(sizeof(std::array<Vec4, 6>));
		// The occlusion matrix's rows (PushCullInputs).
		required += VulkanUploadRing::Align(sizeof(std::array<Vec4, 4>));
		if (frame.Ring.Begin(m_DeviceOwner, m_Timeline, required))
		{
			// The GPU scene's sets for this slot name the ring too.
			m_Scene.RingReplaced(m_FrameIndex);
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
		offsets.Voxelized = voxelized;
		offsets.Probed = probed;
		offsets.DebugLines = frame.Ring.Push(lines);
		offsets.DebugLinesOnTop = frame.Ring.Push(linesOnTop);
		offsets.Overlay = frame.Ring.Push(overlay);
		offsets.Uploads.clear();
		for (const auto& upload : queue.Uploads)
			offsets.Uploads.push_back(frame.Ring.Push(upload.Pixels));
		PushCullInputs(frame, queue, view, offsets);
		m_Skinning.Upload(m_FrameIndex, frame.Ring);
		m_Scene.Upload(m_FrameIndex, frame.Ring, m_Skinning, m_Quality.Occlusion ? m_RenderExtent : VkExtent2D{});
		return offsets;
	}

	VulkanGpuScene::LodTolerance VulkanFrameRenderer::CameraTolerance(const VulkanDrawQueue& queue) const noexcept
	{
		// Metres one pixel covers, at a distance of one metre in perspective and everywhere without it.
		const float pixel = 2.0f / (std::abs(queue.Projection(1, 1)) * static_cast<float>(m_RenderExtent.height));
		const float error = m_Quality.LodError * pixel;
		const bool perspective = queue.Projection(3, 3) == 0.0f;
		const auto& eye = queue.Frame.CameraPosition;
		return { { eye.X, eye.Y, eye.Z }, perspective ? 0.0f : error, perspective ? error : 0.0f };
	}

	VulkanGpuScene::CullView VulkanFrameRenderer::CameraCull(std::uint32_t view, VulkanGpuScene::OcclusionPhase phase) const
	{
		const auto& offsets = *m_Recording.Offsets;
		return { view, offsets.CullPlanes[0], static_cast<std::uint32_t>(ViewFrustum::PlaneCount),
			VulkanGpuScene::CullKind::Camera, CameraTolerance(*m_Recording.Queue), phase, offsets.Occlusion.value_or(0) };
	}

	std::uint32_t VulkanFrameRenderer::GatherCullViews(std::size_t slot, CullViews& views) const
	{
		const auto& recording = m_Recording;
		const auto& shadows = recording.Queue->Shadows;
		const auto& planes = recording.Offsets->CullPlanes;
		using Kind = VulkanGpuScene::CullKind;
		std::uint32_t viewCount = 0;
		const auto& queue = *recording.Queue;
		const auto cameraTolerance = CameraTolerance(queue);
		// A simpler LOD may stray this far in the other views, unless every mesh draws in full (CR2).
		const float shadowTexels = m_Quality.LodError > 0.0f ? ShadowLodError : 0.0f;
		const float voxelShare = m_Quality.LodError > 0.0f ? VoxelLodError : 0.0f;
		// With occlusion culling, the camera's early list, then its late list after the early list's depth (section 21).
		using Phase = VulkanGpuScene::OcclusionPhase;
		const bool occludes = recording.Offsets->Occlusion.has_value();
		views[viewCount++] = CameraCull(VulkanGpuScene::CameraView, occludes ? Phase::Early : Phase::Off);
		if (occludes)
			views[viewCount++] = CameraCull(LateCameraView, Phase::Late);
		for (std::uint32_t cascade = 0; cascade < shadows.Count; ++cascade)
			views[viewCount++] = { 1 + cascade, planes[1 + cascade], shadows.CullPlaneCounts[cascade], Kind::Shadow,
				{ .Base = shadowTexels * shadows.TexelSizes[cascade], .SmallestSize = SmallestCasterTexels / ShadowLodError } };
		const auto localShadows = m_Lights.GetShadows(slot);
		for (std::uint32_t light = 0; light < localShadows.size(); ++light)
			views[viewCount++] = { FirstLocalShadowView + light, planes[FirstLocalShadowView + light],
				localShadows[light].PlaneCount, Kind::Shadow,
				{ .Eye = localShadows[light].Position, .Slope = shadowTexels * localShadows[light].TexelPerMetre,
					.SmallestSize = SmallestCasterTexels / ShadowLodError } };
		// The outlined meshes, within the camera's frustum (V8), at the LODs the camera draws.
		if (UsesOutlines())
			views[viewCount++] = { OutlineCullView, planes[0], 6, Kind::Outline, cameraTolerance };
		// The meshes in the voxel copy's level being filled, without the crowd (G1; docs/CrowdsDesign.md, CR4).
		if (recording.Offsets->Voxelized)
			views[viewCount++] = { VoxelCullView, recording.Offsets->VoxelPlanes, 6, Kind::Voxels,
				{ .Base = voxelShare * VulkanVoxels::VoxelSize(recording.Offsets->Voxelized->Level) } };
		return viewCount;
	}

	void VulkanFrameRenderer::RecordPrepare(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		const auto& queue = *recording.Queue;
		// GPU-driven lit meshes: apply this frame's uploads and cull into indirect commands for every view, then,
		// without occlusion culling, copy the camera's commands for the visible-count readback (with it,
		// RecordOcclusion copies both of the camera's lists after the late one).
		CullViews views{};
		const auto viewCount = GatherCullViews(context.Slot, views);
		m_Scene.RecordPrepare(commands, context.Slot, std::span(views.data(), viewCount));
		if (recording.Timed && !recording.Offsets->Occlusion)
			m_Scene.RecordReadback(commands, context.Slot, std::nullopt);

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

	bool VulkanFrameRenderer::UsesMaterialShader(const DrawPipelineKey& key) const noexcept
	{
		// Every variant of a material's pipelines is built, or none.
		const auto& table = m_MaterialPipelines.front();
		return key.Shader != 0 && key.Shader <= table.size() && table[key.Shader - 1];
	}

	const VulkanColorPipeline* VulkanFrameRenderer::MaterialEntry(const MaterialTable& table, const DrawPipelineKey& key,
		const VulkanColorPipeline* fallback) noexcept
	{
		return key.Shader != 0 && key.Shader <= table.size() && table[key.Shader - 1] ? table[key.Shader - 1].get() : fallback;
	}

	// Meshes cast; sprites do not. Material shaders with a vertex offset cast with their own vertex program; cut-out
	// materials of the engine's program discard by their alpha. The sun's cascades and the local lights' tiles share it.
	const VulkanColorPipeline* VulkanFrameRenderer::CasterFor(const DrawPipelineKey& key) const
	{
		if (key.Kind != DrawKindMesh)
			return nullptr;
		const auto& lit = *m_Pipelines.Lit;
		if (UsesMaterialShader(key))
			return MaterialEntry(m_MaterialShadows, key, lit.Shadow.get());
		return key.Blend == DrawBlendCutout ? lit.ShadowCutout.get() : lit.Shadow.get();
	}

	void VulkanFrameRenderer::RecordShadows(const VulkanRenderGraph::PassContext& context) const
	{
		const auto commands = context.Commands;
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		const auto& shadows = recording.Queue->Shadows;
		const auto casterFor = [this](const DrawPipelineKey& key) { return CasterFor(key); };
		for (std::uint32_t cascade = 0; cascade < shadows.Count; ++cascade)
		{
			// Each cascade draws into its quarter of the atlas.
			const auto resolution = m_Quality.Sun.Resolution;
			const VkViewport viewport{ static_cast<float>((cascade & 1u) * resolution),
				static_cast<float>((cascade >> 1u) * resolution), static_cast<float>(resolution),
				static_cast<float>(resolution), 0.0f, 1.0f };
			const VkRect2D scissor{ { static_cast<std::int32_t>(viewport.x), static_cast<std::int32_t>(viewport.y) },
				{ resolution, resolution } };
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
		const auto casterFor = [this](const DrawPipelineKey& key) { return CasterFor(key); };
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

	void VulkanFrameRenderer::RecordDepth(const VulkanRenderGraph::PassContext& context, std::uint32_t list) const
	{
		const auto& recording = m_Recording;
		if (!UsesDepthPrepass(recording.View) || (list != VulkanGpuScene::CameraView && !recording.Offsets->Occlusion))
			return;
		const auto& meshes = *recording.Meshes;
		const auto& lit = *m_Pipelines.Lit;
		// Every opaque mesh range, with its material's own vertex program where it moves vertices. Material shaders
		// draw cut-out materials opaque, as in the scene pass; the engine's cut-out ranges skip the prepass.
		m_Scene.RecordDraw(context.Commands, context.Slot, list,
			[&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				if (key.Kind != DrawKindMesh)
					return nullptr;
				// The overdraw view counts on the engine's vertex program, as the other debug views draw (T14).
				if (UsesMaterialShader(key))
					return recording.View == RenderView::Overdraw ? lit.Depth.get() :
						MaterialEntry(m_MaterialDepths, key, lit.Depth.get());
				return key.Blend == DrawBlendCutout ? nullptr : lit.Depth.get();
			}, recording.Bindless, recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), VulkanGpuScene::CameraView);
	}

	void VulkanFrameRenderer::RecordOcclusion(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& recording = m_Recording;
		if (!recording.Offsets->Occlusion)
			return;
		// A 16-bit depth is rounded to its nearest step, which may bring a surface nearer than it is.
		const float slack = m_DepthFormat == VK_FORMAT_D16_UNORM ? 1.0f / 65535.0f : 0.0f;
		m_Scene.RecordOcclusion(context.Commands, context.Slot, recording.Bindless,
			{ m_Graph->GetBindlessElement(m_SceneDepth, context.Slot), m_RenderExtent, slack,
				CameraCull(LateCameraView, VulkanGpuScene::OcclusionPhase::Late) });
		if (recording.Timed)
			m_Scene.RecordReadback(context.Commands, context.Slot, LateCameraView);
	}

	void VulkanFrameRenderer::RecordCameraLists(const VulkanRenderGraph::PassContext& context,
		const VulkanGpuScene::PipelineFor& pipelineFor, std::uint32_t pushedView) const
	{
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		m_Scene.RecordDraw(context.Commands, context.Slot, VulkanGpuScene::CameraView, pipelineFor, recording.Bindless,
			recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), pushedView);
		if (recording.Offsets->Occlusion)
			m_Scene.RecordDraw(context.Commands, context.Slot, LateCameraView, pipelineFor, recording.Bindless,
				recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), pushedView);
	}

	// Every outlined mesh range, with its material's own vertex program where it moves vertices (V8). The pass's images
	// are cleared here, only in frames that draw outlines: no outline, and the far plane (reverse-Z).
	void VulkanFrameRenderer::RecordOutlines(const VulkanRenderGraph::PassContext& context) const
	{
		if (!UsesOutlines())
			return;
		const auto commands = context.Commands;
		VkClearAttachment color{};
		color.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		color.clearValue.color = { { 0.0f, 0.0f, 0.0f, 0.0f } };
		VkClearAttachment depth{};
		depth.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		depth.clearValue.depthStencil = { 0.0f, 0 };
		const std::array<VkClearAttachment, 2> clears{ color, depth };
		const VkClearRect rect{ { { 0, 0 }, context.Extent }, 0, 1 };
		vkCmdClearAttachments(commands, static_cast<std::uint32_t>(clears.size()), clears.data(), 1, &rect);
		const auto& recording = m_Recording;
		const auto& meshes = *recording.Meshes;
		const auto& lit = *m_Pipelines.Lit;
		m_Scene.RecordDraw(commands, context.Slot, OutlineCullView, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				if (key.Kind != DrawKindMesh)
					return nullptr;
				return UsesMaterialShader(key) ? MaterialEntry(m_MaterialOutlines, key, lit.Outline.get()) : lit.Outline.get();
			}, recording.Bindless, recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), RAVEN_OUTLINE_VIEW);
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
		constants.Width = m_RenderExtent.width;
		constants.Height = m_RenderExtent.height;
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
		// The cascade, ambient occlusion, roughness and metallic views shade like the shaded view; the frame uniform asks
		// for the difference.
		const auto view = GetDebugView(recording.View) != VulkanFrameDebugView::None || ShadesLikeShaded(recording.View) ?
			RenderView::Shaded : recording.View;
		// The voxel view replaces the scene's surfaces, sprites and sky with the voxel copy (G1).
		if (recording.View == RenderView::Voxels)
			RecordVoxelView(context);
		else
		{
			// Every lit mesh lives in the two pools (R6) and is drawn by the culled indirect commands.
			const auto& lit = *m_Pipelines.Lit;
			const bool overdraw = view == RenderView::Overdraw;
			// The shaded pipelines that read what this frame's uniform gives them (G8).
			const auto variant = static_cast<std::size_t>(GetShadedVariant(recording.View));
			const auto& filled = view == RenderView::Unlit ? *lit.Unlit : view == RenderView::Normals ? *lit.Normals :
				view == RenderView::Lods ? *lit.Lods : overdraw ? *lit.Overdraw : *lit.Shaded[variant];
			// Shaded ranges draw with their material's pipeline (B0 contract 7); debug views draw every range
			// with their own engine pipeline.
			const bool materials = view == RenderView::Shaded || view == RenderView::Wireframe;
			// Both of the camera's lists, where the frame culls by occlusion (docs/CrowdsDesign.md, section 21).
			RecordCameraLists(context, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				if (key.Kind != DrawKindMesh)
					return nullptr;
				if (materials && UsesMaterialShader(key))
					return MaterialEntry(m_MaterialPipelines[variant], key, nullptr);
				// Material shaders draw cut-out materials opaque; the engine's shaded program discards. The overdraw view
				// counts each range as the shaded view draws it: prepassed, or cut-out against the prepass's depth (T14).
				if (key.Blend == DrawBlendCutout && materials)
					return lit.ShadedCutout[variant].get();
				if (key.Blend == DrawBlendCutout && overdraw && !UsesMaterialShader(key))
					return lit.OverdrawCutout.get();
				return &filled;
			}, view == RenderView::Lods ? RAVEN_LOD_VIEW : VulkanGpuScene::CameraView);
			// The wireframe view draws the same commands again as lines over the shaded image (H3).
			if (view == RenderView::Wireframe && lit.Lines)
				RecordCameraLists(context, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
				{
					return key.Kind == DrawKindMesh ? lit.Lines.get() : nullptr;
				}, VulkanGpuScene::CameraView);
			// Opaque and cut-out sprites after the meshes, then the blended ones back to front, in every view as
			// before (B0 contract 4).
			const auto& sprites = *m_Pipelines.Sprites;
			RecordCameraLists(context, [&](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				if (key.Kind != DrawKindSprite)
					return nullptr;
				if (overdraw)
					return key.Blend == DrawBlendCutout ? sprites.OverdrawCutout.get() : sprites.OverdrawOpaque.get();
				return key.Blend == DrawBlendCutout ? sprites.Cutout.get() : sprites.Opaque.get();
			}, VulkanGpuScene::CameraView);
			// The sky where nothing opaque is, before the blended sprites that may lie in front of it (V4). The overdraw
			// view counts surfaces only, with no developer lines, and the views of values show surfaces' values: no sky.
			if (!overdraw && !ShowsValues(recording.View))
				RecordSky(context);
			m_Scene.RecordBlended(commands, context.Slot, overdraw ? *sprites.OverdrawBlend : *sprites.Blend, recording.Bindless,
				frameSet, meshes.GetVertices(), meshes.GetIndices());
			// The probe views' spheres over the shaded scene (G2, G6, GI-G step 1).
			if (ShowsProbeSpheres(recording.View))
			{
				VulkanProbes::ViewConstants constants;
				constants.ClipToWorld = InverseMatrix(recording.Queue->Frame.ViewProjection);
				constants.Shows = recording.View == RenderView::ProbeAge ? VulkanProbes::ViewShows::Age :
					recording.View == RenderView::ProbeStates ? VulkanProbes::ViewShows::States : VulkanProbes::ViewShows::Light;
				m_Probes.RecordView(commands, recording.Bindless, frameSet, constants);
			}
		}
		// Developer lines last, tested against the depth of the scene (FD-32 collider view), then those drawn over it
		// (the joint view).
		const auto& queue = *recording.Queue;
		if (!queue.DebugLines.empty() && view != RenderView::Overdraw)
			m_Pipelines.DebugLines->Record(commands, frameSet, recording.Slot->Ring.Get(), recording.Offsets->DebugLines,
				static_cast<std::uint32_t>(queue.DebugLines.size()));
		if (!queue.DebugLinesOnTop.empty() && view != RenderView::Overdraw)
			m_Pipelines.DebugLinesOnTop->Record(commands, frameSet, recording.Slot->Ring.Get(),
				recording.Offsets->DebugLinesOnTop, static_cast<std::uint32_t>(queue.DebugLinesOnTop.size()));
	}

	void VulkanFrameRenderer::ForgetChangedLight(const FrameUniformData& frameData, std::span<const LocalLight> lights)
	{
		// The sun and the sky: a jump (an edit, a new scene's light) starts the probes again; a small change, such as
		// the time of day moving, makes them follow faster.
		const std::array<Vec4, 3> sun{ frameData.SunDirection, frameData.SunIlluminance, frameData.SkyLuminance };
		// The first frame since the renderer was built has nothing to compare with.
		const bool compared = m_GiSun.has_value();
		const auto same = [](const Vec4& a, const Vec4& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z && a.W == b.W; };
		if (compared && !(same((*m_GiSun)[0], sun[0]) && same((*m_GiSun)[1], sun[1]) && same((*m_GiSun)[2], sun[2])))
		{
			const auto& before = *m_GiSun;
			const float turn = before[0].X * sun[0].X + before[0].Y * sun[0].Y + before[0].Z * sun[0].Z;
			const auto jumped = [](const Vec4& a, const Vec4& b)
			{
				const float larger = std::max({ a.X, a.Y, a.Z, b.X, b.Y, b.Z });
				return std::max({ std::abs(a.X - b.X), std::abs(a.Y - b.Y), std::abs(a.Z - b.Z) }) > 0.25f * larger;
			};
			// More than 5 degrees, or a quarter of the light, in one frame.
			const bool jump = turn < 0.9962f || jumped(before[1], sun[1]) || jumped(before[2], sun[2]);
			m_Probes.Forget(jump ? VulkanProbes::Restart : VulkanProbes::Follow);
		}
		m_GiSun = sun;
		// The local lights, by a key of everything that shapes their light: a key that was not there last frame is a light
		// that appeared, moved or changed, one that is gone a light that went or changed; both light the box they reach.
		m_GiLightsNext.clear();
		for (const auto& light : lights)
		{
			std::uint64_t key = 0xcbf29ce484222325ull;
			const auto mix = [&key](float value)
			{
				key = (key ^ std::bit_cast<std::uint32_t>(value)) * 0x100000001b3ull;
			};
			for (const auto& vector : { light.Position, light.Forward, light.Right, light.Color })
			{
				mix(vector.X);
				mix(vector.Y);
				mix(vector.Z);
			}
			for (const float value : { light.Lumens, light.Range, light.Radius, light.InnerAngle, light.OuterAngle,
				light.Width, light.Height, static_cast<float>(light.Shape), light.CastShadows ? 1.0f : 0.0f })
				mix(value);
			const float range = light.Range;
			m_GiLightsNext.push_back({ key, { light.Position.X - range, light.Position.Y - range, light.Position.Z - range },
				{ light.Position.X + range, light.Position.Y + range, light.Position.Z + range } });
		}
		std::ranges::sort(m_GiLightsNext, {}, &GiLight::Key);
		const auto forgetMissing = [this](const std::vector<GiLight>& from, const std::vector<GiLight>& in)
		{
			for (const auto& light : from)
				if (!std::ranges::binary_search(in, light.Key, {}, &GiLight::Key))
					m_Probes.Forget(light.Low, light.High);
		};
		if (compared)
		{
			forgetMissing(m_GiLightsNext, m_GiLights);
			forgetMissing(m_GiLights, m_GiLightsNext);
		}
		m_GiLights.swap(m_GiLightsNext);
	}

	GlobalIlluminationView VulkanFrameRenderer::PlaceGlobalIllumination(const Vec3& camera, const Vec3& forward,
		const std::function<Vec3(float)>& unproject)
	{
		// The depths a recent frame drew, as metres along the view's centre ray. They change in steps as objects pass the
		// centre, so each frame moves a tenth of the way toward them: the boxes they place then move a step at a time.
		constexpr float Follow = 0.1f;
		const auto along = [&](float depth)
		{
			const Vec3 point = unproject(depth);
			return (point.X - camera.X) * forward.X + (point.Y - camera.Y) * forward.Y + (point.Z - camera.Z) * forward.Z;
		};
		if (m_DrawnDepth)
		{
			const float nearest = along(m_DrawnDepth->Nearest);
			m_GiNearest = m_GiNearest <= 0.0f ? nearest : m_GiNearest + (nearest - m_GiNearest) * Follow;
			if (m_DrawnDepth->Centre > 0.0f)
			{
				const float centre = along(m_DrawnDepth->Centre);
				m_GiCentre = m_GiCentreWeight <= 0.0f ? centre : m_GiCentre + (centre - m_GiCentre) * Follow;
				m_GiCentreWeight = std::min(m_GiCentreWeight + Follow, 1.0f);
			}
			else
				m_GiCentreWeight = std::max(m_GiCentreWeight - Follow, 0.0f);
		}
		GlobalIlluminationView view;
		view.Camera = camera;
		view.Forward = forward;
		view.CentreDistance = m_GiCentre;
		view.CentreWeight = m_GiCentreWeight;
		view.NearestDepth = m_GiNearest;
		return view;
	}

	void VulkanFrameRenderer::RecordVoxelize(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& recording = m_Recording;
		const auto& selection = recording.Offsets->Voxelized;
		if (!selection)
			return;
		const auto commands = context.Commands;
		const auto& meshes = *recording.Meshes;
		// Every mesh range the level's box culled, along each axis in turn; cut-out materials discard as they do in the
		// scene. Material shaders' vertex offsets are not applied: the copy holds the meshes at rest.
		m_Voxels.RecordVoxelize(commands, *selection, [&](std::uint32_t axis)
		{
			m_Scene.RecordDraw(commands, context.Slot, VoxelCullView, [this](const DrawPipelineKey& key) -> const VulkanColorPipeline*
			{
				return key.Kind == DrawKindMesh ? m_Voxels.GetVoxelizePipeline(key.Blend == DrawBlendCutout) : nullptr;
			}, recording.Bindless, recording.Slot->FrameSet, meshes.GetVertices(), meshes.GetIndices(), axis);
		});
	}

	void VulkanFrameRenderer::RecordVoxelView(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& recording = m_Recording;
		VulkanVoxels::ViewConstants constants;
		constants.ClipToWorld = InverseMatrix(recording.Queue->Frame.ViewProjection);
		m_Voxels.RecordView(context.Commands, recording.Bindless, recording.Slot->FrameSet, constants);
	}

	void VulkanFrameRenderer::RecordProbes(const VulkanRenderGraph::PassContext& context) const
	{
		const auto& recording = m_Recording;
		m_Probes.RecordUpdate(context.Commands, recording.Bindless, recording.Slot->FrameSet, m_Voxels.GetSet(),
			recording.Offsets->Probed);
	}

	void VulkanFrameRenderer::RecordSurfacePass(const VulkanRenderGraph::PassContext& context,
		VulkanProbes::SurfacePass pass) const
	{
		const auto& recording = m_Recording;
		using Pass = VulkanProbes::SurfacePass;
		const bool gathers = Gathers(recording.View);
		VulkanRenderGraph::ImageId target = 0;
		bool runs = false;
		switch (pass)
		{
		case Pass::Light:
			target = m_ProbeLight;
			runs = LightsFromProbes(recording.View);
			break;
		case Pass::Reflections:
			target = m_Reflections;
			runs = Reflects(recording.View);
			break;
		case Pass::ScreenProbes:
			target = m_ScreenProbes;
			runs = gathers;
			break;
		case Pass::ScreenProbeFilter:
			target = m_FilteredProbes;
			runs = gathers;
			break;
		default:
			throw std::logic_error("Unknown surface pass " + std::to_string(static_cast<int>(pass)));
		}
		if (!runs)
			return;
		VulkanProbes::SurfaceConstants constants;
		constants.ClipToWorld = InverseMatrix(recording.Queue->Frame.ViewProjection);
		constants.Depth = m_Graph->GetBindlessElement(m_SceneDepth, context.Slot);
		constants.Width = m_RenderExtent.width;
		constants.Height = m_RenderExtent.height;
		constants.Frame = m_FrameCount;
		// The previous slot holds the previous frame once this graph has drawn one, unless the camera cut; the traced
		// passes take its scene image for their hits' light only where that frame showed the scene's light.
		const auto previous = VulkanRenderGraph::PreviousSlot(context.Slot);
		const bool history = m_GraphFrames != 0 && !recording.Queue->ResetHistory;
		if (VulkanProbes::ShapeOf(pass).Traces && history && m_ShowedLightLast)
			constants.Previous = m_Graph->GetBindlessElement(m_SceneColor, previous);
		if (gathers)
			constants.Tile = m_Quality.ScreenProbeTile;
		// The filter reads the traced probes; the light pass reads the filtered ones and keeps the previous frame's light
		// where that frame lit its surfaces.
		if (pass == Pass::ScreenProbeFilter)
			constants.Probes = m_Graph->GetBindlessElement(m_ScreenProbes, context.Slot);
		if (pass == Pass::Light && gathers)
		{
			constants.Probes = m_Graph->GetBindlessElement(m_FilteredProbes, context.Slot);
			if (history && m_LitLast)
			{
				constants.History = m_Graph->GetBindlessElement(m_ProbeLight, previous);
				constants.PreviousDepth = m_Graph->GetBindlessElement(m_SceneDepth, previous);
			}
		}
		m_Probes.RecordSurfacePass(pass, context.Commands, context.Slot, recording.Bindless, recording.Slot->FrameSet,
			m_Voxels.GetSet(), constants, m_Graph->GetExtent(target));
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
		m_Pipelines.Sky->Record(context.Commands, m_Recording.Bindless, constants, m_Recording.Slot->FrameSet);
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
		// The previous slot's copy holds a frame only once this graph has resolved one into it.
		constants.Reset = queue.ResetHistory || m_GraphFrames == 0 ? 1u : 0u;
		constants.Width = context.Extent.width;
		constants.Height = context.Extent.height;
		constants.Feedback = TemporalFeedback;
		constants.JitterX = queue.Frame.Jitter.X;
		constants.JitterY = queue.Frame.Jitter.Y;
		m_Pipelines.Temporal->Record(context.Commands, m_Recording.Bindless, constants);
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
			m_Pipelines.Smaa->Blend->Record(commands, recording.Bindless, constants);
		}
		else
			RecordToneMap(context, mode == AntiAliasing::Temporal ? m_Resolved : m_SceneColor, !StoresEncodedSrgb(m_OutputFormat));
		// Screen-space 2D over everything (docs/UIDesign.md, section 4): one instanced draw, in display space, which is the
		// whole output rather than the scene area.
		const auto& queue = *recording.Queue;
		if (!queue.Overlay.empty())
		{
			const auto output = m_Graph->GetExtent(VulkanRenderGraph::Output);
			const VkViewport viewport{ 0.0f, 0.0f, static_cast<float>(output.width), static_cast<float>(output.height), 0.0f, 1.0f };
			const VkRect2D scissor{ {}, output };
			vkCmdSetViewport(commands, 0, 1, &viewport);
			vkCmdSetScissor(commands, 0, 1, &scissor);
			m_Pipelines.Overlay->Record(commands, recording.Bindless, recording.Slot->Ring.Get(), recording.Offsets->Overlay,
				static_cast<std::uint32_t>(queue.Overlay.size()), output);
		}
	}

	void VulkanFrameRenderer::Record(Frame& frame, std::uint32_t imageIndex, std::int64_t timedFrame)
	{
		const auto commands = frame.Commands;
		CheckVulkanResult(vkResetCommandBuffer(commands, 0), "vkResetCommandBuffer");
		VkCommandBufferBeginInfo beginInfo{};
		beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
		beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		CheckVulkanResult(vkBeginCommandBuffer(commands, &beginInfo), "vkBeginCommandBuffer");
		m_Graph->Execute(commands, m_FrameIndex, imageIndex, timedFrame);
		CheckVulkanResult(vkEndCommandBuffer(commands), "vkEndCommandBuffer");
	}

	namespace
	{
		// Makes a driver call that can block. Its time is always added to blocked, and to metric when the frame is timed.
		template <typename Call>
		auto TimeBlocked(std::int64_t& blocked, std::int64_t* metric, const Call& call)
		{
			const FrameSection total(&blocked);
			const FrameSection section(metric);
			return call();
		}
	}

	bool VulkanFrameRenderer::Draw(const VulkanSwapchain& swapchain, VkQueue graphics,
		VkQueue present, const VulkanDrawQueue& queue, const VulkanMeshPool& meshes,
		VkDescriptorSet bindlessTextures, FrameMetrics* metrics, RenderView view)
	{
		auto& frame = m_Frames[m_FrameIndex];
		constexpr auto timeout = std::numeric_limits<std::uint64_t>::max();
		m_BlockedNanoseconds = 0;
		// Reuse the slot once its previous frame has completed on the timeline (R3).
		TimeBlocked(m_BlockedNanoseconds, metrics ? &metrics->FenceWait : nullptr, [&] { m_Timeline.Wait(frame.Submitted); });
		FrameSection upload(metrics ? &metrics->RecordSubmit : nullptr);
		// The slot's previous frame is complete, so its depth range can be read, unless ForgetDrawnDepth came after it; a
		// frame that drew nothing keeps the last range.
		if (frame.RangeCurrent)
			if (const auto drawn = m_DepthRange.Read(m_FrameIndex))
				m_DrawnDepth = drawn;
		frame.RangeCurrent = true;
		if (const auto measured = m_Exposure.ReadEv100(m_FrameIndex))
			m_MeasuredEv100 = measured;
		if (metrics)
		{
			// An earlier timed frame reports every pass (BuildGraph checked that each has a column); Prepare's and
			// Occlusion's are the upload and culling time.
			if (const auto time = m_Graph->ReadTimings(metrics->GpuPasses))
			{
				metrics->GpuFrame = time->Frame;
				metrics->Gpu = time->Nanoseconds;
				metrics->GpuCull = metrics->GpuPasses[m_PreparePass];
				if (m_OcclusionPass && !std::isnan(metrics->GpuPasses[*m_OcclusionPass]))
					metrics->GpuCull += metrics->GpuPasses[*m_OcclusionPass];
			}
			// Culled on the GPU; the slot's last submitted frame reports its visible count.
			metrics->VisibleMeshes = m_Scene.ReadVisible(m_FrameIndex);
		}
		// Write the frame's uniform and instances before acquiring the image.
		FrameSection copying(metrics ? &metrics->RecordUpload : nullptr);
		const auto offsets = Upload(frame, queue, view);
		copying.End();
		upload.End();

		std::uint32_t imageIndex = 0;
		const VkResult acquire = TimeBlocked(m_BlockedNanoseconds, metrics ? &metrics->AcquireWait : nullptr, [&]
		{
			return vkAcquireNextImageKHR(m_Device, swapchain.Get(), timeout, frame.ImageAvailable, VK_NULL_HANDLE, &imageIndex);
		});
		if (acquire == VK_ERROR_OUT_OF_DATE_KHR)
			return false;
		if (acquire != VK_SUBOPTIMAL_KHR)
			CheckVulkanResult(acquire, "vkAcquireNextImageKHR");
		if (imageIndex >= m_ImageCount)
			throw std::runtime_error("Acquired swapchain image index is out of range");

		FrameSection submitting(metrics ? &metrics->RecordSubmit : nullptr);
		const bool timed = metrics != nullptr;
		m_Recording = { &frame, &queue, &meshes, bindlessTextures, &offsets, view, timed };
		Record(frame, imageIndex, timed ? metrics->Start : 0);
		m_Recording = {};
		++m_GraphFrames;
		m_LitLast = LightsFromProbes(view);
		m_ShowedLightLast = ShowsLight(view);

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
		CheckVulkanResult(TimeBlocked(m_BlockedNanoseconds, nullptr, [&]
		{
			return m_DeviceOwner.GetCommands().QueueSubmit2(graphics, 1, &submission, VK_NULL_HANDLE);
		}), "vkQueueSubmit2KHR");
		m_Timeline.MarkSubmitted();
		frame.Submitted = value;
		m_Skinning.Commit();
		m_Scene.Commit(m_FrameIndex, timed, offsets.Occlusion.has_value());
		if (offsets.Voxelized)
			m_Voxels.Submitted(*offsets.Voxelized);
		if (offsets.Probed.Updates != 0)
			m_Probes.Submitted(offsets.Probed);

		const VkSwapchainKHR handle = swapchain.Get();
		VkPresentInfoKHR presentation{};
		presentation.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		presentation.waitSemaphoreCount = 1;
		presentation.pWaitSemaphores = &m_RenderFinished[imageIndex];
		presentation.swapchainCount = 1;
		presentation.pSwapchains = &handle;
		presentation.pImageIndices = &imageIndex;
		submitting.End();
		const VkResult result = TimeBlocked(m_BlockedNanoseconds, metrics ? &metrics->PresentWait : nullptr,
			[&] { return vkQueuePresentKHR(present, &presentation); });
		m_FrameIndex = (m_FrameIndex + 1) % m_Frames.size();
		++m_FrameCount;
		if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
			return false;
		CheckVulkanResult(result, "vkQueuePresentKHR");
		return acquire != VK_SUBOPTIMAL_KHR;
	}
}
