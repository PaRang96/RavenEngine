#pragma once

#include "Renderer/Shaders/ShaderLibrary.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace Raven
{
	// The fixed interfaces of the engine's shader programs (docs/HotReloadDesign.md, H2; RenderingContentDesign.md,
	// B0 contract 1): the renderer checks reloaded engine shaders against them, and the asset store checks material
	// shaders against the lit ones when they load.
	std::vector<std::uint32_t> FrameOffsets();
	std::vector<ShaderBufferLayout> LocalLightBuffers(std::uint32_t set);
	std::vector<ShaderStageVariable> LitStageVariables();
	ShaderInterface LitVertexInterface();
	ShaderInterface LitFragmentInterface();
	ShaderInterface ShadowVertexInterface();
	ShaderInterface ShadowFragmentInterface();
	ShaderInterface OutlineFragmentInterface();
	// Sprites (B0 contract 4) share the lit vertex stage's resources and vertex layout but read only
	// the quad's position, color and UV; their pipelines declare exactly these inputs.
	std::vector<ShaderStageVariable> SpriteStageVariables();
	ShaderInterface SpriteVertexInterface();

	// Checks a compiled engine program against the C++ layouts it is drawn with (docs/HotReloadDesign.md, H2);
	// throws for a mismatch, and for a program with no check, which every new program must add here.
	void CheckEngineProgram(ShaderProgram program, std::span<const std::uint32_t> words);
}
