#pragma once

#include "Raven/Assets/AssetCatalog.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Renderer/RendererConfig.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	struct SceneDescription
	{
		AssetId Id;
		std::filesystem::path SourcePath;
	};

	// `physics-limits <bodies> <body pairs> <contact constraints>` (docs/GameServicesDesign.md, FD-32):
	// the physics world's fixed capacities, each from 16 to 4194304. Fixed for a session.
	struct PhysicsLimits
	{
		std::uint32_t Bodies = 65536;
		std::uint32_t BodyPairs = 65536;
		std::uint32_t ContactConstraints = 10240;

		bool operator==(const PhysicsLimits&) const = default;
	};

	// The project's settings records. All are fixed for a session: an edit applies at the next start.
	struct ProjectSettings
	{
		// `fixed-step <Hz>`: the simulation rate (docs/GameServicesDesign.md, FD-34), from 10 to 480.
		double FixedStepRate = 60.0;
		PhysicsLimits Physics;
		// `graphics-defaults <low|medium|high> <taa|smaa|none> <sharpening 0-1>`: the game's starting graphics
		// settings, in place of the engine's (high, taa, 0.5). A player's saved settings and the command line
		// replace them.
		std::optional<GraphicsSettings> GraphicsDefaults;
		// `source-language <tag>`: the BCP 47 tag of the language the game's text keys and its fallback string table
		// are written in (docs/UIDesign.md, string tables).
		std::string SourceLanguage = "en";

		bool operator==(const ProjectSettings&) const = default;
	};

	struct SceneProjectDefinition
	{
		AssetCatalog Catalog;
		std::vector<SceneDescription> Scenes;
		std::vector<std::byte> SourceBytes;
		ProjectSettings Settings;
	};

	class SceneProject
	{
	public:
		// Reads raven-project 3 (and 2). Version 3 without a packaged index scans the content root
		// beside `path` for sidecars and asset headers; createSidecars writes the sidecars of new
		// imported files (development). Throws for a malformed project.
		RAVEN_API static SceneProjectDefinition Decode(std::span<const std::byte> bytes,
			const std::filesystem::path& path);
		RAVEN_API static SceneProjectDefinition Decode(std::span<const std::byte> bytes,
			const std::filesystem::path& path, bool createSidecars);
		RAVEN_API SceneProject(VulkanContext& renderer, std::filesystem::path contentRoot,
			bool watchProject = false, bool watchMeshes = false, bool watchTextures = false, AssetServices services = {});
		RAVEN_API ~SceneProject();
		RAVEN_API const AssetCatalog& GetCatalog() const noexcept;
		RAVEN_API AssetStore& GetAssets() noexcept;
		RAVEN_API const std::filesystem::path& GetContentRoot() const noexcept;
		RAVEN_API std::span<const SceneDescription> GetScenes() const noexcept;
		// The settings the project had when the session started.
		RAVEN_API const ProjectSettings& GetSettings() const noexcept;
		RAVEN_API std::optional<SceneProjectDefinition> TakeUpdate();
		RAVEN_API bool IsCurrent(const SceneProjectDefinition& candidate) const;
		RAVEN_API void Commit(SceneProjectDefinition& candidate) noexcept;
		RAVEN_API bool IsWatching() const noexcept;
		// After committing a taken update: records the publish time and returns the reload summary
		// (trigger, import and publish times; docs/HotReloadDesign.md, H7).
		RAVEN_API std::string ReportPublished(std::chrono::duration<double, std::milli> publish);

		SceneProject(const SceneProject&) = delete;
		SceneProject& operator=(const SceneProject&) = delete;

	private:
		struct Impl;
		std::unique_ptr<Impl> m_Impl;
	};
}
