#pragma once

#include "Animation/AnimationClip.hpp"
#include "Animation/AnimationGraph.hpp"
#include "Animation/ModelSkin.hpp"
#include "Assets/FbxMesh.hpp"
#include "Assets/SettledFileWatch.hpp"
#include "Audio/AudioClip.hpp"
#include "Audio/SoundEvent.hpp"
#include "Renderer/MaterialFile.hpp"
#include "Raven/Assets/AssetRecord.hpp"
#include "Raven/Assets/Image.hpp"
#include "Raven/Renderer/SkyImage.hpp"
#include "Raven/Renderer/MeshHandle.hpp"
#include "Raven/Renderer/TextureHandle.hpp"
#include "Raven/Renderer/TextureDesc.hpp"

#include <memory>
#include <stop_token>
#include <variant>

namespace Raven
{
	class VulkanContext;

	struct DecodedAsset
	{
		std::vector<std::byte> Bytes;
		// ReloadService::HashContent of Bytes, computed where the file was decoded (a worker, for background
		// loads and reloads), so starting the asset's watch never hashes a large file on the main thread.
		std::uint64_t BytesHash = 0;
		// The other files the asset was decoded from (a material shader's includes), which its watch follows, and
		// after a reload what that import read of each (SettledFileWatch).
		std::vector<std::filesystem::path> Inputs;
		std::vector<std::vector<std::byte>> InputContents;
		std::variant<ModelMesh, ImageData, PcmClip, SoundEvent, MaterialDefinition, MaterialShader, SkyImage, ModelSkeleton,
			AnimationClip, AnimationGraph> Data;
	};

	struct ManagedAsset
	{
		explicit ManagedAsset(VulkanContext& renderer) : Renderer(renderer) {}
		~ManagedAsset();
		bool IsCurrent() const;
		void Commit(ManagedAsset& candidate) noexcept;

		VulkanContext& Renderer;
		AssetRecord Record;
		TextureColorSpace ColorSpace = TextureColorSpace::SRGB;
		std::filesystem::path Source;
		// The loaded file's size and ReloadService::HashContent; its bytes go to the watch, which needs them,
		// not to every asset (measurement 6).
		std::size_t BytesSize = 0;
		std::uint64_t BytesHash = 0;
		MeshHandle Mesh;
		TextureHandle Texture;
		std::shared_ptr<const PcmClip> Clip;
		std::shared_ptr<const SoundEvent> Sound;
		std::shared_ptr<const MaterialDefinition> Material;
		std::shared_ptr<const MaterialShader> Shader;
		// A sky stays decoded on the CPU; the renderer builds its lighting from it (docs/VisualQualityDesign.md, V4).
		std::shared_ptr<const SkyImage> Sky;
		// A model's skeleton and clips stay on the CPU; the animation runtime samples them (docs/SkeletalAnimationDesign.md),
		// the clips compressed as they load (A2).
		std::shared_ptr<const ModelSkeleton> Skeleton;
		std::shared_ptr<const AnimationClip> Animation;
		std::shared_ptr<const AnimationGraph> Graph;
		// What a skinned mesh's vertices follow (A3); null for a static mesh. The renderer holds the vertices' weights.
		std::shared_ptr<const ModelSkin> Skin;
		// Bumped by every committed reload and by a background load's arrival, so holders of a lease can
		// tell new contents.
		std::uint64_t Revision = 0;
		AssetLoadState State = AssetLoadState::Ready;
		std::unique_ptr<SettledFileWatch<DecodedAsset>> Watch;
		// Asked to stop when the asset is gone: a background load of it then ends its LOD work early, which nothing waits
		// for any more and which would otherwise run as frame jobs (Prefetch). Commit leaves it with its asset.
		std::stop_source LoadStop;
	};
}
