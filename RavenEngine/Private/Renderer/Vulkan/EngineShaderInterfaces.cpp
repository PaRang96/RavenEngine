#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"

#include "Renderer/Vulkan/VulkanAmbientOcclusion.hpp"
#include "Renderer/Vulkan/VulkanBloom.hpp"
#include "Renderer/Vulkan/VulkanDepthRange.hpp"
#include "Renderer/Vulkan/VulkanExposure.hpp"
#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanFrameRenderer.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"
#include "Renderer/Vulkan/VulkanLights.hpp"
#include "Renderer/Vulkan/VulkanOutlines.hpp"
#include "Renderer/Vulkan/VulkanProbes.hpp"
#include "Renderer/Vulkan/VulkanSkinning.hpp"
#include "Renderer/Vulkan/VulkanVoxels.hpp"
#include "Raven/Renderer/DebugLines.hpp"
#include "Raven/Renderer/Overlay.hpp"

#include <cstddef>
#include <stdexcept>

namespace Raven
{
	// The frame uniform's members (Raven/Frame.hlsli).
	std::vector<std::uint32_t> FrameOffsets()
	{
		return { offsetof(FrameUniformData, ViewProjection), offsetof(FrameUniformData, View),
			offsetof(FrameUniformData, CameraPosition), offsetof(FrameUniformData, SunDirection),
			offsetof(FrameUniformData, SunIlluminance), offsetof(FrameUniformData, SkyLuminance),
			offsetof(FrameUniformData, Exposure), offsetof(FrameUniformData, Time),
			offsetof(FrameUniformData, ShadowViewProjection), offsetof(FrameUniformData, ShadowEnds),
			offsetof(FrameUniformData, ShadowBlendStarts), offsetof(FrameUniformData, ShadowTexels),
			offsetof(FrameUniformData, Shadow), offsetof(FrameUniformData, Debug),
			offsetof(FrameUniformData, PreviousViewProjection), offsetof(FrameUniformData, Jitter),
			offsetof(FrameUniformData, Environment), offsetof(FrameUniformData, Clusters),
			offsetof(FrameUniformData, ClusterProjection), offsetof(FrameUniformData, LocalLights),
			offsetof(FrameUniformData, LocalShadows), offsetof(FrameUniformData, AmbientOcclusion),
			offsetof(FrameUniformData, Fog), offsetof(FrameUniformData, FogColor), offsetof(FrameUniformData, Outline),
			offsetof(FrameUniformData, Mask), offsetof(FrameUniformData, MaskArea),
			offsetof(FrameUniformData, VoxelLevels), offsetof(FrameUniformData, ProbeCascades), offsetof(FrameUniformData, Probes),
			offsetof(FrameUniformData, Reflections), offsetof(FrameUniformData, ProbePlacements) };
	}

	// RavenFragmentInput in Raven/Material.hlsli, version 3 (B0 contract 1; docs/VisualQualityDesign.md, V2):
	// location 3 is the tangent, and locations 4 and 5 are retired.
	std::vector<ShaderStageVariable> LitStageVariables()
	{
		return { { 0, 3 }, { 1, 2 }, { 2, 3 }, { 3, 4 }, { 6, 1, true }, { 7, 1, true }, { 8, 3 }, { 9, 4 } };
	}

	// What Shadow.vert.hlsl writes: the lit stage's UV and material locations.
	std::vector<ShaderStageVariable> ShadowStageVariables()
	{
		return { { 1, 2 }, { 7, 1, true } };
	}

	// The fixed interfaces reloaded shaders are checked against (docs/HotReloadDesign.md, H2).
	ShaderInterface LitVertexInterface()
	{
		ShaderInterface result;
		result.Inputs = { { 0, 3 }, { 1, 3 }, { 2, 3 }, { 3, 2 }, { 4, 4 } };
		result.Outputs = LitStageVariables();
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		// Raven/Material.hlsli declares the local lights in every lit program; the frame set binds them to all stages.
		for (auto& buffer : LocalLightBuffers(1))
			result.Buffers.push_back(std::move(buffer));
		// The vertex stage sees the objects, visible slots and materials of the scene set, and a material's
		// vertex offset may read its values (B0 contract 2). A skinned object reads its mesh entry, its skinned vertices
		// and where they were (docs/SkeletalAnimationDesign.md, T6); the LOD view, its commands (docs/CrowdsDesign.md, CR2).
		for (auto& buffer : VulkanGpuScene::GetBufferLayouts(2))
			if (buffer.Binding <= RavenSceneCommandsBinding || buffer.Binding == RavenSceneMaterialValuesBinding ||
				buffer.Binding == RavenScenePreviousObjectsBinding || buffer.Binding == RavenScenePreviousPositionsBinding ||
				buffer.Binding == RavenSceneSkinnedVerticesBinding)
				result.Buffers.push_back(std::move(buffer));
		using Kind = ShaderImageBinding::Kind;
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
		// The view being drawn (Color.vert.hlsl's RavenView): 0 is the camera, then the shadow cascades.
		result.PushConstantOffsets = { 0 };
		return result;
	}

	// The local lights, their clusters and their shadow matrices at the frame set's bindings 1 to 4
	// (docs/VisualQualityDesign.md, V6), and the decals the clusters also list at binding 5 (V8).
	std::vector<ShaderBufferLayout> LocalLightBuffers(std::uint32_t set)
	{
		return { { set, 1, sizeof(GpuLocalLight), { offsetof(GpuLocalLight, PositionRange), offsetof(GpuLocalLight, Color),
				offsetof(GpuLocalLight, Forward), offsetof(GpuLocalLight, Right), offsetof(GpuLocalLight, Cone) } },
			// Per cluster: its first light index and count, then its first decal index and count.
			{ set, 2, 4 * sizeof(std::uint32_t), {} },
			{ set, 3, sizeof(std::uint32_t), {} },
			// The shadow tiles' matrices (V6b): four float4 columns each.
			{ set, 4, sizeof(Mat4), { 0 } },
			{ set, 5, sizeof(GpuDecal), { offsetof(GpuDecal, WorldToDecal), offsetof(GpuDecal, Color),
				offsetof(GpuDecal, Bounds), offsetof(GpuDecal, Picture) } } };
	}

	// Lit fragment shaders (Raven/Material.hlsli): any subset of the inputs, the bindless textures,
	// the sampler set, the frame uniform with the local lights, and the materials with their values.
	ShaderInterface LitFragmentInterface()
	{
		ShaderInterface result;
		result.Kind = ShaderInterface::Stage::Fragment;
		result.Inputs = LitStageVariables();
		// The color and the motion (docs/VisualQualityDesign.md, V-C).
		result.Outputs = { { 0, 4 }, { 1, 2 } };
		result.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
		for (auto& buffer : LocalLightBuffers(1))
			result.Buffers.push_back(std::move(buffer));
		for (auto& buffer : VulkanGpuScene::GetBufferLayouts(2))
			if (buffer.Binding == RavenSceneMaterialsBinding || buffer.Binding == RavenSceneMaterialValuesBinding)
				result.Buffers.push_back(std::move(buffer));
		using Kind = ShaderImageBinding::Kind;
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
		return result;
	}

	// The shadow pass's vertex program (Shadow.vert.hlsl): position and UV in; UV and material out.
	ShaderInterface ShadowVertexInterface()
	{
		auto result = LitVertexInterface();
		result.Inputs = { { 0, 3 }, { 3, 2 } };
		result.Outputs = ShadowStageVariables();
		return result;
	}

	// The shadow pass's cut-out fragment shader (Shadow.frag.hlsl): what Shadow.vert.hlsl writes, the
	// materials, no output.
	ShaderInterface ShadowFragmentInterface()
	{
		auto result = LitFragmentInterface();
		result.Inputs = ShadowStageVariables();
		result.Outputs.clear();
		return result;
	}

	// The outline pass's fragment shader (Outline.frag.hlsl, V8): what the lit vertex program writes, the materials and
	// the frame uniform, and the outline image's color.
	ShaderInterface OutlineFragmentInterface()
	{
		auto result = LitFragmentInterface();
		result.Outputs = { { 0, 4 } };
		return result;
	}

	// What Sprite.vert.hlsl writes and Sprite.frag.hlsl reads: UV, tint and the texture's element.
	std::vector<ShaderStageVariable> SpriteStageVariables()
	{
		return { { 0, 2 }, { 1, 4 }, { 2, 1, true } };
	}

	ShaderInterface SpriteVertexInterface()
	{
		auto result = LitVertexInterface();
		result.Inputs = { { 0, 3 }, { 1, 3 }, { 3, 2 } };
		result.Outputs = SpriteStageVariables();
		return result;
	}

	namespace
	{
		// Developer debug lines (FD-32 collider view): DebugLineVertex in, the frame uniform at set 0.
		ShaderInterface DebugLineVertexInterface()
		{
			ShaderInterface result;
			result.Inputs = { { 0, 3 }, { 1, 4 } };
			result.Outputs = { { 0, 4 } };
			result.Buffers.push_back({ 0, 0, 0, FrameOffsets() });
			return result;
		}

		// The output pass's full-screen triangle: no vertex input (docs/VisualQualityDesign.md, T4).
		ShaderInterface ToneMapVertexInterface()
		{
			return {};
		}

		// The output pass: the HDR image through the bindless array, and the look in push constants
		// (VulkanFrameRenderer::ToneMapConstants, V5).
		ShaderInterface ToneMapFragmentInterface()
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, 4 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			using Constants = VulkanFrameRenderer::ToneMapConstants;
			result.PushConstantOffsets = { offsetof(Constants, Input), offsetof(Constants, EncodeSrgb), offsetof(Constants, Curve),
				offsetof(Constants, Table), offsetof(Constants, Balance), offsetof(Constants, Saturation),
				offsetof(Constants, Bloom), offsetof(Constants, BloomStrength), offsetof(Constants, BloomLevels),
				offsetof(Constants, Outline), offsetof(Constants, OutlineTiles), offsetof(Constants, Show),
				offsetof(Constants, Sharpening), offsetof(Constants, Origin), offsetof(Constants, SceneScale) };
			return result;
		}

		// Temporal anti-aliasing's resolve (V-C): render-graph images through the bindless array and samplers.
		ShaderInterface TemporalFragmentInterface()
		{
			using Constants = VulkanFrameRenderer::TemporalConstants;
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, 4 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = { offsetof(Constants, Reprojection), offsetof(Constants, Color),
				offsetof(Constants, Motion), offsetof(Constants, Depth), offsetof(Constants, History),
				offsetof(Constants, Reset), offsetof(Constants, Width), offsetof(Constants, Height),
				offsetof(Constants, Feedback), offsetof(Constants, JitterX), offsetof(Constants, Padding) };
			return result;
		}

		// The sky's passes (V4): images through the bindless array and samplers, one output of the given width.
		ShaderInterface EnvironmentFragmentInterface(std::vector<std::uint32_t> constants, std::uint32_t components)
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, components } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = std::move(constants);
			return result;
		}

		// SMAA's passes (T18): render-graph images and SMAA's textures through the bindless array, one output of
		// the given width.
		ShaderInterface SmaaFragmentInterface(std::uint32_t components)
		{
			using Constants = VulkanFrameRenderer::SmaaConstants;
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Outputs = { { 0, components } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			result.PushConstantOffsets = { offsetof(Constants, Metrics), offsetof(Constants, Color), offsetof(Constants, Edges),
				offsetof(Constants, Weights), offsetof(Constants, Area), offsetof(Constants, Search),
				offsetof(Constants, DecodeSrgb), offsetof(Constants, Origin) };
			return result;
		}

		// The shared 2D path: OverlayQuad instances in, no descriptor buffers (docs/UIDesign.md, section 4).
		ShaderInterface OverlayVertexInterface()
		{
			ShaderInterface result;
			result.Inputs = { { 0, 4 }, { 1, 4 }, { 2, 4 }, { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 2, true } };
			result.Outputs = { { 0, 2 }, { 1, 2 }, { 2, 2 }, { 3, 4 }, { 4, 4 }, { 5, 4 }, { 6, 4 }, { 7, 2, true } };
			// The push constant is the framebuffer size.
			result.PushConstantOffsets = { 0 };
			return result;
		}

		ShaderInterface SpriteFragmentInterface()
		{
			ShaderInterface result;
			result.Kind = ShaderInterface::Stage::Fragment;
			result.Inputs = SpriteStageVariables();
			result.Outputs = { { 0, 4 }, { 1, 2 } };
			using Kind = ShaderImageBinding::Kind;
			result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
			return result;
		}
	}

	void CheckEngineProgram(ShaderProgram program, std::span<const std::uint32_t> words)
	{
		switch (program)
		{
		case ShaderProgram::LitVertex:
			CheckShaderInterface(words, LitVertexInterface());
			break;
		case ShaderProgram::SpriteVertex:
			CheckShaderInterface(words, SpriteVertexInterface());
			break;
		case ShaderProgram::SpriteFragment:
			CheckShaderInterface(words, SpriteFragmentInterface());
			break;
		case ShaderProgram::Scatter:
			CheckShaderInterface(words, VulkanGpuScene::GetScatterInterface());
			break;
		case ShaderProgram::Place:
			CheckShaderInterface(words, VulkanGpuScene::GetPlaceInterface());
			break;
		case ShaderProgram::Cull:
		case ShaderProgram::CullLate:
			CheckShaderInterface(words, VulkanGpuScene::GetCullInterface());
			break;
		case ShaderProgram::DepthPyramid:
			CheckShaderInterface(words, VulkanGpuScene::GetPyramidInterface());
			break;
		case ShaderProgram::Skinning:
			CheckShaderInterface(words, VulkanSkinning::GetInterface());
			break;
		case ShaderProgram::DebugLineVertex:
			CheckShaderInterface(words, DebugLineVertexInterface());
			break;
		case ShaderProgram::DebugLineFragment:
			// Its only input is the color the vertex stage writes. Not checked: pipeline creation does
			// not validate stage interfaces, and validation layers only log a mismatch.
			break;
		case ShaderProgram::OverlayVertex:
			CheckShaderInterface(words, OverlayVertexInterface());
			break;
		case ShaderProgram::OverlayFragment:
			// It reads what the vertex stage writes and the bindless array. Not checked: pipeline
			// creation does not validate stage interfaces, and validation layers only log a mismatch.
			break;
		case ShaderProgram::ToneMapVertex:
			CheckShaderInterface(words, ToneMapVertexInterface());
			break;
		case ShaderProgram::ToneMapFragment:
			CheckShaderInterface(words, ToneMapFragmentInterface());
			break;
		case ShaderProgram::LitFragment:
		case ShaderProgram::UnlitFragment:
		case ShaderProgram::NormalsFragment:
		case ShaderProgram::WireframeFragment:
		case ShaderProgram::LodsFragment:
			// Every lit view's fragment shader uses the material interface.
			CheckShaderInterface(words, LitFragmentInterface());
			break;
		case ShaderProgram::ShadowVertex:
			CheckShaderInterface(words, ShadowVertexInterface());
			break;
		case ShaderProgram::ShadowFragment:
			CheckShaderInterface(words, ShadowFragmentInterface());
			break;
		case ShaderProgram::TemporalFragment:
			CheckShaderInterface(words, TemporalFragmentInterface());
			break;
		case ShaderProgram::EnvironmentSkyFragment:
		case ShaderProgram::EnvironmentSpecularFragment:
		case ShaderProgram::EnvironmentDiffuseFragment:
			CheckShaderInterface(words, EnvironmentFragmentInterface({ 0, 16, 32, 48, 64 }, 4));
			break;
		case ShaderProgram::EnvironmentTableFragment:
			CheckShaderInterface(words, EnvironmentFragmentInterface({ 0, 8, 12 }, 2));
			break;
		case ShaderProgram::SkyFragment:
		{
			using Constants = VulkanFrameRenderer::SkyConstants;
			auto sky = EnvironmentFragmentInterface({ offsetof(Constants, ClipToDirection), offsetof(Constants, Source),
				offsetof(Constants, Rotation), offsetof(Constants, Sun), offsetof(Constants, SunColor) }, 4);
			sky.Outputs.push_back({ 1, 2 });
			// The frame uniform, for the fog toward the sky (V7).
			sky.Buffers.push_back({ 1, 0, 0, FrameOffsets() });
			CheckShaderInterface(words, sky);
			break;
		}
		case ShaderProgram::SmaaEdgesFragment:
			CheckShaderInterface(words, SmaaFragmentInterface(2));
			break;
		case ShaderProgram::SmaaWeightsFragment:
		case ShaderProgram::SmaaBlendFragment:
			CheckShaderInterface(words, SmaaFragmentInterface(4));
			break;
		case ShaderProgram::DepthRange:
			CheckShaderInterface(words, VulkanDepthRange::GetInterface());
			break;
		case ShaderProgram::ExposureHistogram:
			CheckShaderInterface(words, VulkanExposure::GetInterface());
			break;
		case ShaderProgram::LightClusters:
			CheckShaderInterface(words, VulkanLights::GetInterface());
			break;
		case ShaderProgram::AmbientTrace:
			CheckShaderInterface(words, VulkanAmbientOcclusion::GetTraceInterface());
			break;
		case ShaderProgram::AmbientBlur:
			CheckShaderInterface(words, VulkanAmbientOcclusion::GetBlurInterface());
			break;
		case ShaderProgram::BloomDown:
		case ShaderProgram::BloomUp:
			CheckShaderInterface(words, VulkanBloom::GetInterface());
			break;
		case ShaderProgram::OutlineFragment:
			CheckShaderInterface(words, OutlineFragmentInterface());
			break;
		case ShaderProgram::OutlineEdges:
			CheckShaderInterface(words, VulkanOutlines::GetInterface());
			break;
		case ShaderProgram::VoxelizeVertex:
			CheckShaderInterface(words, VulkanVoxels::GetVoxelizeVertexInterface());
			break;
		case ShaderProgram::VoxelizeFragment:
			CheckShaderInterface(words, VulkanVoxels::GetVoxelizeFragmentInterface());
			break;
		case ShaderProgram::VoxelViewFragment:
			CheckShaderInterface(words, VulkanVoxels::GetViewFragmentInterface());
			break;
		case ShaderProgram::ProbeTrace:
			CheckShaderInterface(words, VulkanProbes::GetTraceInterface());
			break;
		case ShaderProgram::ProbeBlend:
			CheckShaderInterface(words, VulkanProbes::GetBlendInterface());
			break;
		case ShaderProgram::ProbeViewFragment:
			CheckShaderInterface(words, VulkanProbes::GetViewFragmentInterface());
			break;
		case ShaderProgram::ProbeLight:
			CheckShaderInterface(words, VulkanProbes::GetSurfaceInterface(VulkanProbes::SurfacePass::Light));
			break;
		case ShaderProgram::Reflections:
			CheckShaderInterface(words, VulkanProbes::GetSurfaceInterface(VulkanProbes::SurfacePass::Reflections));
			break;
		case ShaderProgram::ScreenProbes:
			CheckShaderInterface(words, VulkanProbes::GetSurfaceInterface(VulkanProbes::SurfacePass::ScreenProbes));
			break;
		case ShaderProgram::ScreenProbeFilter:
			CheckShaderInterface(words, VulkanProbes::GetSurfaceInterface(VulkanProbes::SurfacePass::ScreenProbeFilter));
			break;
		default:
			// A new program needs its own check and group here and in ApplyShaderReloads. This runs on
			// the reload worker, which reports the failed import; nothing is published.
			throw std::logic_error("unclassified shader program");
		}
	}
}
