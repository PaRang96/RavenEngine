#pragma once

#include "Raven/Assets/AssetRecord.hpp"
#include "Raven/Core/Api.hpp"
#include "Raven/Math/Transform.hpp"
#include "Renderer/Shaders/ShaderLibrary.hpp"
#include "Renderer/Vulkan/ShaderInterface.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace Raven
{
	// A material asset (docs/RenderingContentDesign.md, FD-18): what designers set about a surface,
	// shared by every object that references it and reloaded live. Text, one setting per line:
	//
	//   raven-material 1
	//   id 2f6b0c1e-...                 the material's own asset ID
	//   base-color 0.9 0.55 0.18 1      a linear multiplier: red, green, blue, alpha, each 0 to 64
	//   texture base-color 7a590cee-... the base-color texture, also kept by a material with a shader
	//   texture normal 3b1f... repeat   a tangent-space normal map (OpenGL convention, +Y up)
	//   texture orm 9c2a...             occlusion (red), roughness (green), metallic (blue), as glTF packs them
	//   texture emissive 0d4e...        the emissive color; repeat or clamp after any texture's ID
	//   metallic 0                      0 for dielectrics, 1 for metals (times the orm texture's blue)
	//   roughness 0.5                   perceptual roughness, 0 mirror to 1 rough (times the orm texture's green)
	//   normal-scale 1                  how strongly the normal map tilts the surface
	//   occlusion-strength 1            how much the orm texture's red darkens ambient light
	//   emissive 1 0.6 0.2              linear emissive color (times the emissive texture)
	//   emissive-luminance 250          emitted luminance in cd/m² (docs/VisualQualityDesign.md, V-D)
	//   uv-scale 4 4                    texture repeats across the surface, and uv-offset <u> <v>
	//   alpha-cutoff 0.5                cut out where the base color's alpha is below it (leaves, fences)
	//   lit                             shaded by the scene's light; without it the surface is unlit
	//   shader 4c2e...                  a material shader asset (FD-19)
	//   texture Noise 1d0e...           a texture the shader declares, by its name
	//   value EdgeColor 1 0.4 0.1 1     a float4 value the shader declares, by its name
	//
	// Unknown, repeated or non-finite settings are errors, so a typo never silently draws a default
	// (docs/DataModelDesign.md, version policy); the shader's names are checked when it draws.
	struct MaterialDefinition
	{
		static constexpr std::size_t TextureSlots = 4;

		// The material's maps (docs/VisualQualityDesign.md, T6), which a material shader keeps beside its named textures.
		enum Slot : std::size_t { BaseColorSlot = 0, NormalSlot = 1, OrmSlot = 2, EmissiveSlot = 3 };

		AssetId Id;
		Vec4 BaseColor{ 1.0f, 1.0f, 1.0f, 1.0f };
		std::array<AssetId, TextureSlots> Textures{};
		// Per slot: repeat at the edges rather than clamp.
		std::array<bool, TextureSlots> Repeat{};
		bool Lit = false;
		// Physically based surface (T6), the glTF metallic-roughness model.
		float Metallic = 0.0f;
		float Roughness = 0.5f;
		float NormalScale = 1.0f;
		float OcclusionStrength = 1.0f;
		Vec3 Emissive{ 1.0f, 1.0f, 1.0f };
		// cd/m²; 0 emits nothing.
		float EmissiveLuminance = 0.0f;
		// Texture coordinates become uv * scale + offset: XY scale, ZW offset.
		Vec4 UvTransform{ 1.0f, 1.0f, 0.0f, 0.0f };
		// Above 0, texels whose alpha is below it are cut out; 0 draws the surface opaque.
		float AlphaCutoff = 0.0f;
		// A material shader (FD-19), and its parameters by the names the shader declares; the renderer
		// checks the names against the compiled shader.
		AssetId Shader;
		std::vector<std::pair<std::string, AssetId>> NamedTextures;
		std::vector<std::pair<std::string, Vec4>> Values;
	};

	// A compiled material shader: its SPIR-V, checked against the lit fragment interface, and the
	// parameters it declares (B0 contract 7).
	struct MaterialShader
	{
		std::vector<std::uint32_t> Words;
		std::vector<MaterialParameter> Parameters;
		// With a vertex offset (B0 contract 2): its vertex program and the bound it declares, in metres.
		std::vector<std::uint32_t> VertexWords;
		float OffsetBound = 0.0f;
	};

	// Whether a material shader's source declares a vertex offset, so it also builds a vertex program.
	RAVEN_API bool DeclaresVertexOffset(std::span<const std::byte> source);
	// Both compile on development hosts only; scratch receives the generated source, and a stop request ends the
	// compile early with an error.
	// A material shader's fragment program: its PSMain, which returns the color, wrapped in the engine's,
	// which also writes the motion (docs/VisualQualityDesign.md, V-C).
	RAVEN_API CompiledHlsl CompileMaterialFragment(const std::filesystem::path& source, const std::filesystem::path& scratch,
		std::stop_token stop = {});
	// The vertex program of a material shader with an offset: the engine's lit vertex program after the
	// shader's own source.
	RAVEN_API CompiledHlsl CompileOffsetVertex(const std::filesystem::path& source, const std::filesystem::path& scratch,
		std::stop_token stop = {});

	// Exported for the content tools, which stage a material's textures with it.
	RAVEN_API MaterialDefinition ParseMaterial(std::span<const std::byte> bytes, const std::filesystem::path& path);
}
