#pragma once

#include "Renderer/Vulkan/ShaderInterface.hpp"

#include <cstdint>
#include <vector>

namespace Raven
{
	// The fixed interfaces of the lit pipeline (docs/HotReloadDesign.md, H2; RenderingContentDesign.md,
	// B0 contract 1): the renderer checks reloaded engine shaders against them, and the asset store
	// checks material shaders when they load.
	std::vector<std::uint32_t> FrameOffsets();
	std::vector<ShaderBufferLayout> LocalLightBuffers(std::uint32_t set);
	std::vector<ShaderStageVariable> LitStageVariables();
	ShaderInterface LitVertexInterface();
	ShaderInterface LitFragmentInterface();
	ShaderInterface ShadowVertexInterface();
	ShaderInterface ShadowFragmentInterface();
	// Sprites (B0 contract 4) share the lit vertex stage's resources and vertex layout but read only
	// the quad's position, color and UV; their pipelines declare exactly these inputs.
	std::vector<ShaderStageVariable> SpriteStageVariables();
	ShaderInterface SpriteVertexInterface();
}
