#include "Renderer/Vulkan/LitShaderInterfaces.hpp"

#include "Renderer/Vulkan/VulkanFrameData.hpp"
#include "Renderer/Vulkan/VulkanGpuScene.hpp"

#include <cstddef>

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
			offsetof(FrameUniformData, Fog), offsetof(FrameUniformData, FogColor) };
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
		// vertex offset may read its values (B0 contract 2).
		for (auto& buffer : VulkanGpuScene::GetBufferLayouts(2))
			if (buffer.Binding <= 2 || buffer.Binding == RavenSceneMaterialValuesBinding ||
				buffer.Binding == RavenScenePreviousObjectsBinding)
				result.Buffers.push_back(std::move(buffer));
		using Kind = ShaderImageBinding::Kind;
		result.Images = { { 0, 0, Kind::TextureArray }, { 0, 1, Kind::SamplerArray, 2 } };
		// The view being drawn (Color.vert.hlsl's RavenView): 0 is the camera, then the shadow cascades.
		result.PushConstantOffsets = { 0 };
		return result;
	}

	// The local lights, their clusters and their shadow matrices at the frame set's bindings 1 to 4
	// (docs/VisualQualityDesign.md, V6).
	std::vector<ShaderBufferLayout> LocalLightBuffers(std::uint32_t set)
	{
		return { { set, 1, sizeof(GpuLocalLight), { offsetof(GpuLocalLight, PositionRange), offsetof(GpuLocalLight, Color),
				offsetof(GpuLocalLight, Forward), offsetof(GpuLocalLight, Right), offsetof(GpuLocalLight, Cone) } },
			{ set, 2, 2 * sizeof(std::uint32_t), {} },
			{ set, 3, sizeof(std::uint32_t), {} },
			// The shadow tiles' matrices (V6b): four float4 columns each.
			{ set, 4, sizeof(Mat4), { 0 } } };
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
}
