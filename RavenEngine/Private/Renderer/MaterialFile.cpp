#include "Renderer/MaterialFile.hpp"

#include "Raven/Core/PathText.hpp"
#include "Raven/Core/Files.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Raven
{
	namespace
	{
		float ReadComponent(std::istringstream& input)
		{
			float value = 0.0f;
			if (!(input >> value) || !std::isfinite(value) || value < 0.0f || value > 64.0f)
				throw std::runtime_error("expected base-color <red> <green> <blue> <alpha>, each 0 to 64");
			return value;
		}

		float ReadNumber(std::istringstream& input, const char* key, float low, float high)
		{
			float value = 0.0f;
			if (!(input >> value) || !std::isfinite(value) || value < low || value > high)
				throw std::runtime_error(std::string("expected ") + key + " between " + std::to_string(low) + " and " +
					std::to_string(high));
			return value;
		}

		AssetId ReadId(std::istringstream& input, const char* what)
		{
			std::string text;
			if (!(input >> text))
				throw std::runtime_error(std::string("expected ") + what);
			const auto id = AssetId::Parse(text);
			if (!id.IsValid())
				throw std::runtime_error(std::string("expected ") + what);
			return id;
		}
	}

	MaterialDefinition ParseMaterial(std::span<const std::byte> bytes, const std::filesystem::path& path)
	{
		MaterialDefinition material;
		std::istringstream file(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
		std::string line;
		std::size_t number = 0;
		bool header = false;
		std::set<std::string> seen;
		while (std::getline(file, line))
		{
			++number;
			if (const auto comment = line.find('#'); comment != std::string::npos)
				line.erase(comment);
			std::istringstream input(line);
			input.imbue(std::locale::classic());
			std::string key;
			if (!(input >> key))
				continue;
			try
			{
				if (!header)
				{
					int version = 0;
					if (key != "raven-material" || !(input >> version) || version != 1)
						throw std::runtime_error("expected raven-material 1");
					header = true;
				}
				else
				{
					std::string slot;
					if (key == "texture" && !(input >> slot))
						throw std::runtime_error("expected texture <slot> <texture asset UUID>");
					// A setting given twice is a mistake in one of the two places; values check their names below.
					if (key != "value" && !seen.insert(slot.empty() ? key : key + " " + slot).second)
						throw std::runtime_error("'" + (slot.empty() ? key : key + " " + slot) + "' is set twice");
					if (key == "id")
						material.Id = ReadId(input, "the material's asset UUID");
					else if (key == "base-color")
					{
						material.BaseColor.X = ReadComponent(input);
						material.BaseColor.Y = ReadComponent(input);
						material.BaseColor.Z = ReadComponent(input);
						material.BaseColor.W = ReadComponent(input);
					}
					else if (key == "texture")
					{
						// base-color, normal, orm and emissive are the material's maps, with or without a shader;
						// other names are the shader's.
						constexpr std::array<std::string_view, MaterialDefinition::TextureSlots> slots{
							"base-color", "normal", "orm", "emissive" };
						const auto found = std::find(slots.begin(), slots.end(), slot);
						const auto id = ReadId(input, "a texture asset UUID");
						bool repeat = false;
						std::string mode;
						if (input >> mode)
						{
							if (mode != "repeat" && mode != "clamp")
								throw std::runtime_error("expected repeat or clamp after the texture's UUID, not '" + mode + "'");
							if (found == slots.end())
								throw std::runtime_error("a shader's texture takes its repeat or clamp from the shader");
							repeat = mode == "repeat";
						}
						if (found != slots.end())
						{
							const auto index = static_cast<std::size_t>(found - slots.begin());
							material.Textures[index] = id;
							material.Repeat[index] = repeat;
						}
						else
							material.NamedTextures.emplace_back(slot, id);
					}
					else if (key == "metallic")
						material.Metallic = ReadNumber(input, "metallic", 0.0f, 1.0f);
					else if (key == "roughness")
						material.Roughness = ReadNumber(input, "roughness", 0.0f, 1.0f);
					else if (key == "normal-scale")
						material.NormalScale = ReadNumber(input, "normal-scale", 0.0f, 16.0f);
					else if (key == "occlusion-strength")
						material.OcclusionStrength = ReadNumber(input, "occlusion-strength", 0.0f, 1.0f);
					else if (key == "emissive")
					{
						material.Emissive.X = ReadNumber(input, "emissive red", 0.0f, 64.0f);
						material.Emissive.Y = ReadNumber(input, "emissive green", 0.0f, 64.0f);
						material.Emissive.Z = ReadNumber(input, "emissive blue", 0.0f, 64.0f);
					}
					else if (key == "emissive-luminance")
						material.EmissiveLuminance = ReadNumber(input, "emissive-luminance (cd/m²)", 0.0f, 1.0e9f);
					else if (key == "alpha-cutoff")
						material.AlphaCutoff = ReadNumber(input, "alpha-cutoff", 0.0f, 1.0f);
					else if (key == "uv-scale")
					{
						material.UvTransform.X = ReadNumber(input, "uv-scale u", -1.0e4f, 1.0e4f);
						material.UvTransform.Y = ReadNumber(input, "uv-scale v", -1.0e4f, 1.0e4f);
					}
					else if (key == "uv-offset")
					{
						material.UvTransform.Z = ReadNumber(input, "uv-offset u", -1.0e4f, 1.0e4f);
						material.UvTransform.W = ReadNumber(input, "uv-offset v", -1.0e4f, 1.0e4f);
					}
					else if (key == "shader")
						material.Shader = ReadId(input, "a shader asset UUID");
					else if (key == "value")
					{
						std::string name;
						if (!(input >> name))
							throw std::runtime_error("expected value <name> <x> <y> <z> <w>");
						if (!seen.insert("value " + name).second)
							throw std::runtime_error("'value " + name + "' is set twice");
						Vec4 value;
						float* parts[]{ &value.X, &value.Y, &value.Z, &value.W };
						for (auto* part : parts)
							if (!(input >> *part) || !std::isfinite(*part))
								throw std::runtime_error("expected value " + name + " <x> <y> <z> <w>, four finite numbers");
						material.Values.emplace_back(name, value);
					}
					else if (key == "lit")
						material.Lit = true;
					else
						throw std::runtime_error("unknown setting '" + key + "'");
				}
				std::string extra;
				if (input >> extra)
					throw std::runtime_error("unexpected '" + extra + "'");
			}
			catch (const std::exception& error)
			{
				throw std::runtime_error(PathToUtf8(path) + " line " + std::to_string(number) + ": " + error.what());
			}
		}
		if (!header)
			throw std::runtime_error(PathToUtf8(path) + ": expected raven-material 1");
		if (!material.Id.IsValid())
			throw std::runtime_error(PathToUtf8(path) + ": a material needs its id line");
		if (!material.Shader.IsValid() && (!material.NamedTextures.empty() || !material.Values.empty()))
			throw std::runtime_error(PathToUtf8(path) + ": named textures and values need a shader line");
		// Material shaders draw opaque in the depth prepass and the scene pass (docs/VisualQualityDesign.md, V2), so a
		// cutoff would be silently ignored.
		if (material.Shader.IsValid() && material.AlphaCutoff > 0.0f)
			throw std::runtime_error(PathToUtf8(path) + ": alpha-cutoff applies only to materials without a shader line");
		return material;
	}

	bool DeclaresVertexOffset(std::span<const std::byte> source)
	{
		const std::string_view text(reinterpret_cast<const char*>(source.data()), source.size());
		return text.find("RAVEN_OFFSET_BOUND") != std::string_view::npos;
	}

	CompiledHlsl CompileMaterialFragment(const std::filesystem::path& source, const std::filesystem::path& scratch,
		std::stop_token stop)
	{
		std::filesystem::create_directories(scratch);
		const auto wrapper = scratch / "material-fragment.hlsl";
		const auto path = std::filesystem::absolute(source).generic_u8string();
		// The shader's PSMain returns the color; the engine's adds the surface's motion for temporal
		// anti-aliasing (docs/VisualQualityDesign.md, V-C).
		const std::string text = "#define PSMain RavenMaterialColor\n#include \"" +
			std::string(reinterpret_cast<const char*>(path.data()), path.size()) + "\"\n#undef PSMain\n"
			"RavenSceneOutput PSMain(RavenFragmentInput input)\n{\n\treturn RavenOutput(input, RavenMaterialColor(input));\n}\n";
		Files::WriteAtomic(wrapper, std::as_bytes(std::span(text.data(), text.size())));
		return CompileHlsl(wrapper, "ps_6_0", "PSMain", scratch / "compile", stop);
	}

	CompiledHlsl CompileOffsetVertex(const std::filesystem::path& source, const std::filesystem::path& scratch,
		std::stop_token stop)
	{
		std::filesystem::create_directories(scratch);
		const auto wrapper = scratch / "offset-vertex.hlsl";
		const auto path = std::filesystem::absolute(source).generic_u8string();
		const std::string text = "#include \"" + std::string(reinterpret_cast<const char*>(path.data()), path.size()) +
			"\"\n#include \"Color.vert.hlsl\"\n";
		Files::WriteAtomic(wrapper, std::as_bytes(std::span(text.data(), text.size())));
		return CompileHlsl(wrapper, "vs_6_0", "VSMain", scratch / "compile", stop);
	}
}
