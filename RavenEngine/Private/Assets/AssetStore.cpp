#include "Raven/Assets/AssetStore.hpp"

#include "Assets/AssetKinds.hpp"
#include "Assets/AssetPath.hpp"
#include "Assets/ManagedAsset.hpp"
#include "Assets/MeshLods.hpp"
#include "Assets/ModelLods.hpp"
#include "Assets/GltfModel.hpp"
#include "Assets/ImageSource.hpp"
#include "Audio/AudioClip.hpp"
#include "Core/ImporterVersions.hpp"
#include "Core/JobSystem.hpp"
#include "Raven/Assets/AssetId.hpp"
#include "Renderer/Shaders/ShaderLibrary.hpp"
#include "Renderer/Vulkan/EngineShaderInterfaces.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/Core/PathText.hpp"
#include "Raven/Assets/AssetCatalog.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Renderer/Vulkan/VulkanContext.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <exception>
#include <format>
#include <map>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <utility>

namespace Raven
{
	namespace
	{
		// Every asset file up to 64 MiB, except sky photographs, which reach 256 MiB at 8K (docs/LightingGuide.md).
		std::vector<std::byte> ReadAsset(const std::filesystem::path& path)
		{
			return Files::ReadBinary(path, LowercaseExtension(path) == ".hdr" ? Images::MaxSkyFileBytes : 64 * 1024 * 1024);
		}

		// A material shader (B0 contract 7): compiled from its HLSL in development, or loaded as the SPIR-V a
		// player build staged; either way checked against the lit fragment interface and reflected. includes receives
		// the files a compiled source includes, the engine's headers among them, without the generated wrappers, so
		// its watch compiles it again when one changes (CQ2-RRES-06).
		MaterialShader DecodeShader(std::span<const std::byte> bytes, const std::filesystem::path& path,
			std::vector<std::filesystem::path>& includes, std::stop_token stop)
		{
			MaterialShader shader;
			const auto toWords = [&](std::span<const std::byte> spirv)
			{
				if (spirv.size() % sizeof(std::uint32_t) != 0)
					throw std::runtime_error(PathToUtf8(path) + " is not SPIR-V");
				std::vector<std::uint32_t> words(spirv.size() / sizeof(std::uint32_t));
				std::memcpy(words.data(), spirv.data(), spirv.size());
				return words;
			};
			if (LowercaseExtension(path) == ".spv")
			{
				shader.Words = toWords(bytes);
				// A player build stages a vertex offset's program beside it (B0 contract 2).
				auto vertex = path;
				vertex.replace_extension(".vert.spv");
				if (std::filesystem::is_regular_file(vertex))
					shader.VertexWords = toWords(Files::ReadBinary(vertex, 4 * 1024 * 1024));
			}
			else
			{
				struct Scratch
				{
					std::filesystem::path Path;
					~Scratch() { std::error_code ignored; std::filesystem::remove_all(Path, ignored); }
				} scratch{ std::filesystem::absolute(std::filesystem::temp_directory_path() /
					("raven-shader-" + AssetId::Generate().ToString())).lexically_normal() };
				// An offset's vertex program compiles beside the fragment program, on a thread of its own because both
				// wait on a compiler process (docs/JobSystemDesign.md keeps such waits off the shared workers).
				CompiledHlsl vertex;
				std::exception_ptr vertexFailure;
				std::jthread vertexCompile;
				if (DeclaresVertexOffset(bytes))
					vertexCompile = std::jthread([&]
					{
						try
						{
							vertex = CompileOffsetVertex(path, scratch.Path / "vertex", stop);
						}
						catch (...)
						{
							vertexFailure = std::current_exception();
						}
					});
				auto compiled = CompileMaterialFragment(path, scratch.Path / "fragment", stop);
				if (vertexCompile.joinable())
					vertexCompile.join();
				if (vertexFailure)
					std::rethrow_exception(vertexFailure);
				for (const auto* list : { &compiled.Includes, &vertex.Includes })
					for (const auto& include : *list)
					{
						auto normal = std::filesystem::absolute(include).lexically_normal();
						const auto inside = std::mismatch(scratch.Path.begin(), scratch.Path.end(), normal.begin(), normal.end());
						if (inside.first != scratch.Path.end())
							includes.push_back(std::move(normal));
					}
				if (!compiled.Error.empty())
					throw std::runtime_error("Cannot compile material shader " + PathToUtf8(path) + ": " + compiled.Error);
				if (!vertex.Error.empty())
					throw std::runtime_error("Cannot compile the vertex offset of material shader " + PathToUtf8(path) + ": " +
						vertex.Error);
				shader.Words = std::move(compiled.Words);
				shader.VertexWords = std::move(vertex.Words);
			}
			CheckShaderInterface(shader.Words, LitFragmentInterface());
			shader.Parameters = ReadMaterialParameters(shader.Words);
			if (!shader.VertexWords.empty())
			{
				CheckShaderInterface(shader.VertexWords, LitVertexInterface());
				const auto bound = ReadOffsetBound(shader.VertexWords);
				// The bound grows culling bounds, so it has to be a real, modest distance.
				if (!bound || !std::isfinite(*bound) || *bound <= 0.0f || *bound > 100.0f)
					throw std::runtime_error("Material shader " + PathToUtf8(path) +
						" needs RAVEN_OFFSET_BOUND between 0 and 100 metres with its RavenOffset");
				shader.OffsetBound = *bound;
			}
			return shader;
		}

		// Which part of a LOD file stands for a part of its model: a node by its name path, a merged material part by its
		// material's name (the files number their materials apart), the whole model as itself. Nothing where the file has
		// none, and that LOD is left out for the part, as a node without a LOD version is.
		std::optional<std::string> LodFilePart(const std::string& part, std::span<const std::byte> model,
			const std::filesystem::path& modelPath, std::span<const std::byte> file, const std::filesystem::path& filePath)
		{
			if (part.empty())
				return part;
			if (!part.starts_with('#'))
			{
				const auto parts = ListModelParts(file, filePath);
				return std::find(parts.begin(), parts.end(), part) != parts.end() ? std::optional(part) : std::nullopt;
			}
			// Merged material parts are glTF's: "#material/none" for meshes without one, "#material/<n>" otherwise.
			const auto materials = PartMaterials(ReadModelNodes(file, filePath));
			if (part == MergedPartPath(-1))
				return std::find(materials.begin(), materials.end(), -1) != materials.end() ? std::optional(part) : std::nullopt;
			const auto& own = ReadGltfMaterials(model, modelPath).Materials;
			const auto& theirs = ReadGltfMaterials(file, filePath).Materials;
			const auto index = part.substr(part.rfind('/') + 1);
			const auto material = static_cast<std::size_t>(std::stoul(index));
			if (material >= own.size())
				return std::nullopt;
			const auto named = [&](const GltfMaterial& entry) { return entry.Name == own[material].Name; };
			const auto found = std::find_if(theirs.begin(), theirs.end(), named);
			if (found == theirs.end())
				return std::nullopt;
			if (std::count_if(own.begin(), own.end(), named) > 1 || std::count_if(theirs.begin(), theirs.end(), named) > 1)
				throw std::runtime_error(PathToUtf8(filePath.filename()) + " and its model must name their materials apart: \"" +
					own[material].Name + "\" repeats");
			const auto mapped = static_cast<std::int32_t>(found - theirs.begin());
			return std::find(materials.begin(), materials.end(), mapped) != materials.end() ? std::optional(MergedPartPath(mapped))
				: std::nullopt;
		}

		// A model's LOD files (docs/CrowdsDesign.md, section 23): the same part of each, in order, as its next simpler LODs.
		// The files and what was read of them become the asset's inputs, so saving one reloads it.
		void AddLodFiles(ModelMesh& mesh, std::span<const std::byte> model, const std::filesystem::path& path,
			const std::string& part, const LodSettings& lods, DecodedAsset& result)
		{
			if (lods.Off || std::ranges::all_of(lods.Files, [](const std::string& file) { return file.empty(); }))
				return;
			if (!mesh.Lods.empty())
				throw std::runtime_error(PathToUtf8(path.filename()) + " has LODs in the file and in separate files; keep one "
					"kind");
			for (const auto& file : lods.Files)
			{
				if (file.empty())
					continue;
				const auto lodPath = path.parent_path() / PathFromUtf8(file);
				auto bytes = ReadModelBytes(lodPath);
				if (const auto lodPart = LodFilePart(part, model, path, bytes, lodPath))
					AppendLodVersion(mesh, DecodeModelMesh(bytes, lodPath, *lodPart), lodPath);
				result.Inputs.push_back(lodPath);
				result.InputContents.push_back(std::move(bytes));
			}
		}

		// A model part decodes its node's mesh, a model's skeleton and clips theirs; every other asset its whole file
		// (FD-23). The file's bytes are kept with the result, moved rather than copied, so a large file is not held twice
		// while it decodes.
		DecodedAsset DecodeAsset(std::vector<std::byte> file, const std::filesystem::path& path, AssetKind kind,
			const std::string& part = {}, const LodSettings& lods = {}, std::stop_token stop = {}, JobSystem* workers = nullptr)
		{
			DecodedAsset result;
			result.Bytes = std::move(file);
			const std::span<const std::byte> bytes = result.Bytes;
			result.BytesHash = ReloadService::HashContent(bytes);
			const auto extension = LowercaseExtension(path);
			if (kind == AssetKind::Skeleton)
				result.Data = ReadModelSkeleton(bytes, path);
			else if (kind == AssetKind::Animation)
				// Compressed here, on the loader, from the samples and its own file's skeleton (T3).
				result.Data = MakeAnimationClip(ReadModelSkeleton(bytes, path), DecodeModelClip(bytes, path, part));
			else if (extension == ".fbx" || extension == ".gltf" || extension == ".glb")
			{
				auto mesh = DecodeModelMesh(bytes, path, part);
				AddLodFiles(mesh, bytes, path, part, lods, result);
				BuildMeshLods(mesh, lods, workers, stop);
				result.Data = std::move(mesh);
			}
			else if (extension == ".png" || extension == ".jpg" || extension == ".jpeg")
				result.Data = Images::DecodeTextureImage(bytes, path);
			else if (extension == ".hdr")
				result.Data = Images::DecodeSky(bytes, path);
			else if (IsAudioExtension(path))
				result.Data = DecodeAudio(bytes, path);
			else if (extension == ".ravensound")
				result.Data = ParseSoundEvent(bytes, path);
			else if (extension == ".ravenanim")
				result.Data = ParseAnimationGraph(bytes, path);
			else if (extension == ".ravenmaterial")
				result.Data = ParseMaterial(bytes, path);
			else if (extension == ".hlsl" || extension == ".spv")
				result.Data = DecodeShader(bytes, path, result.Inputs, stop);
			else
				throw std::invalid_argument("Unsupported managed asset extension: " + extension);
			return result;
		}
	}

	ManagedAsset::~ManagedAsset()
	{
		LoadStop.request_stop();
		Watch.reset();
		if (!Mesh.IsNull())
			Renderer.ReleaseMesh(Mesh);
		if (!Texture.IsNull())
			Renderer.ReleaseTexture(Texture);
	}

	bool ManagedAsset::IsCurrent() const
	{
		const auto bytes = ReadAsset(Source);
		return bytes.size() == BytesSize && ReloadService::HashContent(bytes) == BytesHash;
	}

	void ManagedAsset::Commit(ManagedAsset& candidate) noexcept
	{
		// A loaded asset's contents are rewritten in place; one that had none (a background load arriving)
		// takes the candidate's resources, a new mesh and a new bindless element (B0 contract 5).
		if (!Mesh.IsNull() && !candidate.Mesh.IsNull())
			Renderer.SwapMeshContents(Mesh, candidate.Mesh);
		else
			std::swap(Mesh, candidate.Mesh);
		if (!Texture.IsNull() && !candidate.Texture.IsNull())
			Renderer.SwapTextureContents(Texture, candidate.Texture);
		else
			std::swap(Texture, candidate.Texture);
		State = AssetLoadState::Ready;
		Clip.swap(candidate.Clip);
		Sound.swap(candidate.Sound);
		Material.swap(candidate.Material);
		Shader.swap(candidate.Shader);
		Sky.swap(candidate.Sky);
		Skeleton.swap(candidate.Skeleton);
		Animation.swap(candidate.Animation);
		Graph.swap(candidate.Graph);
		Skin.swap(candidate.Skin);
		++Revision;
		std::swap(Record, candidate.Record);
		std::swap(ColorSpace, candidate.ColorSpace);
		Source.swap(candidate.Source);
		std::swap(BytesSize, candidate.BytesSize);
		std::swap(BytesHash, candidate.BytesHash);
		Watch.swap(candidate.Watch);
	}

	namespace
	{
		// One background load (FD-22): the worker reads and decodes the file; the main thread publishes it.
		struct BackgroundLoad
		{
			std::filesystem::path Source;
			AssetKind Kind = AssetKind::Unknown;
			std::string Part;
			LodSettings Lods;
			// The workers a mesh's LODs are made on, for a scene that waits for it; a runtime load leaves frame work alone.
			// Stop is the asset's: once its last lease is gone, nothing waits, and the LOD work ends early.
			JobSystem* Workers = nullptr;
			std::stop_token Stop;
			std::optional<DecodedAsset> Decoded;
			std::string Error;
			double DecodeMs = 0.0;
			// Set by whichever takes the load: the worker, which decodes it or, for an asset no one holds, only marks it done;
			// or LoadNow, when Acquire needs the asset before a worker started it.
			std::atomic<bool> Claimed{ false };
			std::atomic<bool> Done{ false };

			// Decodes it here and marks it done.
			void Decode() noexcept
			{
				const auto start = std::chrono::steady_clock::now();
				try
				{
					Decoded = DecodeAsset(ReadAsset(Source), Source, Kind, Part, Lods, Stop, Workers);
				}
				catch (const std::exception& error)
				{
					try
					{
						Error = error.what();
					}
					catch (...)
					{
					}
				}
				catch (...)
				{
				}
				DecodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
				Done.store(true, std::memory_order_release);
				Done.notify_all();
			}
		};

		// Loads still running, so the store can wait for them before it goes away.
		struct LoadTracker
		{
			std::atomic<std::uint32_t> Running{ 0 };
		};

		struct LoadJob
		{
			std::shared_ptr<BackgroundLoad> Load;
			std::shared_ptr<LoadTracker> Tracker;
			// Only asked whether it is gone, never locked: the last lease must not end on a worker, since an asset frees its
			// GPU resources where it ends.
			std::weak_ptr<ManagedAsset> Asset;
		};

		void RunLoad(void* context, std::uint32_t) noexcept
		{
			const std::unique_ptr<LoadJob> job(static_cast<LoadJob*>(context));
			auto& load = *job->Load;
			// A load nobody holds any more, such as one started for a scene that was then rejected, is not decoded.
			if (!load.Claimed.exchange(true, std::memory_order_acq_rel))
			{
				if (job->Asset.expired())
				{
					load.Done.store(true, std::memory_order_release);
					load.Done.notify_all();
				}
				else
					load.Decode();
			}
			if (job->Tracker->Running.fetch_sub(1, std::memory_order_acq_rel) == 1)
				job->Tracker->Running.notify_all();
		}
	}

	struct AssetStore::Impl
	{
		Impl(VulkanContext& renderer, std::filesystem::path root, bool meshes, bool textures)
			: Renderer(renderer), Root(std::filesystem::absolute(std::move(root))),
			  WatchMeshes(meshes), WatchTextures(textures) {}

		~Impl()
		{
			// Workers hold only the load's own state, but the decoders must finish before the content they
			// read is torn down with the session.
			for (auto running = Tracker->Running.load(); running != 0; running = Tracker->Running.load())
				Tracker->Running.wait(running);
		}

		// The catalog record of an asset, as Load reads it.
		static AssetCatalog RecordOf(const ManagedAsset& asset)
		{
			AssetCatalog catalog;
			if (asset.Record.Kind == AssetKind::Texture)
				catalog.Register(TextureAssetDesc{ asset.Record.Id, asset.Record.SourcePath, asset.ColorSpace });
			else
				catalog.Register(asset.Record);
			return catalog;
		}

		// Publishes a finished background load into its asset; a failed one is reported once.
		bool Publish(ManagedAsset& asset, BackgroundLoad& load)
		{
			if (asset.State != AssetLoadState::Loading)
				return false;
			try
			{
				if (!load.Decoded)
					throw std::runtime_error(load.Error.empty() ? "the decoder failed" : load.Error);
				const auto start = std::chrono::steady_clock::now();
				auto candidate = Load(RecordOf(asset), asset.Record.Id, std::move(load.Decoded));
				asset.Commit(*candidate);
				const std::chrono::duration<double, std::milli> publish = std::chrono::steady_clock::now() - start;
				Log(LogLevel::Info, std::format("Loaded {} {} in the background: decode {:.3f} ms, publish {:.3f} ms",
					AssetKindName(asset.Record.Kind), PathToUtf8(asset.Source), load.DecodeMs, publish.count()));
				return true;
			}
			catch (const std::exception& error)
			{
				asset.State = AssetLoadState::Failed;
				Log(LogLevel::Warning, "Asset " + asset.Record.Id.ToString() + " could not be loaded and keeps its "
					"placeholder until its scene reloads: " + error.what());
				return false;
			}
		}

		// Finishes a loading asset on the calling thread, for a scene that needs it now: its load on the workers is waited
		// for, or done here if no worker has started it; without one it is decoded here.
		void LoadNow(ManagedAsset& asset)
		{
			const auto pending = std::ranges::find_if(Loads, [&](const Pending& entry) { return entry.Asset.lock().get() == &asset; });
			std::shared_ptr<BackgroundLoad> load;
			if (pending != Loads.end())
			{
				load = pending->Load;
				Loads.erase(pending);
			}
			// Its load is no longer pending, so a failure here is the asset's: it is marked failed, as ApplyReloads would.
			try
			{
				if (!load)
				{
					auto candidate = Load(RecordOf(asset), asset.Record.Id, std::nullopt, Workers);
					asset.Commit(*candidate);
					return;
				}
				if (!load->Claimed.exchange(true, std::memory_order_acq_rel))
				{
					load->Workers = Workers;
					load->Decode();
				}
				load->Done.wait(false, std::memory_order_acquire);
				if (!load->Decoded)
					throw std::runtime_error(load->Error.empty() ? "the decoder failed" : load->Error);
				auto candidate = Load(RecordOf(asset), asset.Record.Id, std::move(load->Decoded));
				asset.Commit(*candidate);
			}
			catch (...)
			{
				asset.State = AssetLoadState::Failed;
				throw;
			}
		}

		std::shared_ptr<ManagedAsset> Load(const AssetCatalog& catalog, AssetId id,
			std::optional<DecodedAsset> decoded = std::nullopt, JobSystem* workers = nullptr)
		{
			auto result = std::make_shared<ManagedAsset>(Renderer);
			result->Record = catalog.Get(id);
			const auto& record = result->Record;
			result->Source = ResolveAssetPath(Root, record.SourcePath);
			if (!decoded)
				decoded = DecodeAsset(ReadAsset(result->Source), result->Source, record.Kind, record.Part, record.Lods, {}, workers);
			if (record.Kind == AssetKind::Mesh)
			{
				const auto& mesh = std::get<ModelMesh>(decoded->Data);
				result->Mesh = Renderer.CreateManagedMesh(mesh.Vertices, mesh.Indices, mesh.Skin,
					{ mesh.Lods, mesh.LodIndices });
				if (!mesh.Skin.empty())
					result->Skin = std::make_shared<const ModelSkin>(MakeModelSkin(mesh));
			}
			else if (record.Kind == AssetKind::Texture)
			{
				result->ColorSpace = catalog.GetTexture({ id }).ColorSpace;
				const auto& image = std::get<ImageData>(decoded->Data);
				result->Texture = Renderer.CreateManagedTexture({ image.Width, image.Height, image.Pixels, result->ColorSpace });
			}
			else if (record.Kind == AssetKind::Audio)
				result->Clip = std::make_shared<const PcmClip>(std::move(std::get<PcmClip>(decoded->Data)));
			else if (record.Kind == AssetKind::Sound)
				result->Sound = std::make_shared<const SoundEvent>(std::move(std::get<SoundEvent>(decoded->Data)));
			else if (record.Kind == AssetKind::Material)
			{
				auto material = std::get<MaterialDefinition>(std::move(decoded->Data));
				// The file's header names the asset; a copied file keeps the original's ID until the
				// content scan gives it its own.
				if (material.Id != id)
					throw std::runtime_error("Material " + PathToUtf8(result->Source) + " names " + material.Id.ToString() +
						" in its header, not " + id.ToString());
				result->Material = std::make_shared<const MaterialDefinition>(std::move(material));
			}
			else if (record.Kind == AssetKind::Shader)
				result->Shader = std::make_shared<const MaterialShader>(std::get<MaterialShader>(std::move(decoded->Data)));
			else if (record.Kind == AssetKind::Sky)
				result->Sky = std::make_shared<const SkyImage>(std::get<SkyImage>(std::move(decoded->Data)));
			else if (record.Kind == AssetKind::Skeleton)
			{
				auto skeleton = std::get<ModelSkeleton>(std::move(decoded->Data));
				if (skeleton.Joints.empty())
					throw std::runtime_error(PathToUtf8(result->Source) + " has no skeleton");
				result->Skeleton = std::make_shared<const ModelSkeleton>(std::move(skeleton));
			}
			else if (record.Kind == AssetKind::Animation)
				result->Animation = std::make_shared<const AnimationClip>(std::get<AnimationClip>(std::move(decoded->Data)));
			else if (record.Kind == AssetKind::AnimationGraph)
				result->Graph = std::make_shared<const AnimationGraph>(std::get<AnimationGraph>(std::move(decoded->Data)));
			else
				throw std::invalid_argument("Asset kind cannot be acquired by a scene");
			result->BytesSize = decoded->Bytes.size();
			result->BytesHash = decoded->BytesHash;
			// Content watching covers textures, and with them audio clips, sound events (C8), materials and animation graphs; models'
			// skeletons and clips follow their meshes.
			const bool mesh = record.Kind == AssetKind::Mesh || record.Kind == AssetKind::Skeleton ||
				record.Kind == AssetKind::Animation;
			const bool sound = record.Kind == AssetKind::Audio || record.Kind == AssetKind::Sound;
			const bool material = record.Kind == AssetKind::Material;
			const bool shader = record.Kind == AssetKind::Shader;
			const bool sky = record.Kind == AssetKind::Sky;
			const bool graph = record.Kind == AssetKind::AnimationGraph;
			if ((mesh && WatchMeshes) || ((record.Kind == AssetKind::Texture || sound || material || shader || sky || graph) &&
				WatchTextures))
			{
				result->Watch = std::make_unique<SettledFileWatch<DecodedAsset>>(result->Source, AssetKindName(record.Kind),
					mesh ? ImporterVersion::Fbx : sound ? ImporterVersion::Audio : material ? ImporterVersion::Material
					: shader ? ImporterVersion::Hlsl : sky ? ImporterVersion::Sky
					: graph ? ImporterVersion::AnimationGraph : ImporterVersion::Png, ReadAsset,
					[kind = record.Kind, part = record.Part, lods = record.Lods](std::span<const std::byte> bytes, const std::filesystem::path& path,
						std::stop_token stop)
					{
						return DecodeAsset(std::vector<std::byte>(bytes.begin(), bytes.end()), path, kind, part, lods, stop);
					}, std::move(decoded->Bytes), false, result->BytesHash, std::move(decoded->Inputs),
					std::move(decoded->InputContents));
				Log(LogLevel::Info, "Watching asset " + id.ToString() + " " + PathToUtf8(result->Source));
			}
			return result;
		}

		VulkanContext& Renderer;
		const std::filesystem::path Root;
		const bool WatchMeshes;
		const bool WatchTextures;
		std::map<AssetId, std::weak_ptr<ManagedAsset>> Entries;
		// Starts an asset's load on the workers (Request, Prefetch); `parallel` lets it use frame workers too.
		std::shared_ptr<ManagedAsset> Start(const AssetCatalog& catalog, AssetId id, AssetKind kind, JobSystem* parallel);

		JobSystem* Workers = nullptr;
		struct Pending
		{
			std::weak_ptr<ManagedAsset> Asset;
			std::shared_ptr<BackgroundLoad> Load;
		};
		std::vector<Pending> Loads;
		std::shared_ptr<LoadTracker> Tracker = std::make_shared<LoadTracker>();
	};

	struct AssetCatalogUpdate::Impl
	{
		struct Change
		{
			std::shared_ptr<ManagedAsset> Current;
			std::shared_ptr<ManagedAsset> Candidate;
		};
		std::vector<Change> Changes;
	};

	AssetCatalogUpdate::AssetCatalogUpdate() : m_Impl(std::make_unique<Impl>()) {}
	AssetCatalogUpdate::~AssetCatalogUpdate() = default;
	AssetCatalogUpdate::AssetCatalogUpdate(AssetCatalogUpdate&&) noexcept = default;
	AssetCatalogUpdate& AssetCatalogUpdate::operator=(AssetCatalogUpdate&&) noexcept = default;

	bool AssetCatalogUpdate::IsCurrent() const
	{
		for (const auto& change : m_Impl->Changes)
			if (!change.Candidate->IsCurrent())
				return false;
		return true;
	}

	void AssetCatalogUpdate::Commit() noexcept
	{
		for (auto& change : m_Impl->Changes)
			change.Current->Commit(*change.Candidate);
		m_Impl->Changes.clear();
	}

	AssetStore::AssetStore(VulkanContext& renderer, std::filesystem::path root, bool meshes, bool textures)
		: m_Impl(std::make_unique<Impl>(renderer, std::move(root), meshes, textures)) {}
	AssetStore::~AssetStore() = default;

	AssetLease AssetStore::Acquire(const AssetCatalog& catalog, AssetId id, AssetKind kind)
	{
		if (catalog.Get(id).Kind != kind)
			throw std::invalid_argument("Incorrect scene asset type: " + id.ToString());
		if (!std::filesystem::is_regular_file(ResolveAssetPath(m_Impl->Root, catalog.Get(id).SourcePath)))
			throw std::runtime_error("Missing referenced scene asset: " + id.ToString());
		Collect();
		auto& entry = m_Impl->Entries[id];
		auto asset = entry.lock();
		if (!asset)
		{
			asset = m_Impl->Load(catalog, id, std::nullopt, m_Impl->Workers);
			entry = asset;
		}
		if (asset->Record.Kind != kind)
			throw std::invalid_argument("Cannot change a live asset's type: " + id.ToString());
		// A scene preloads what it references, so an asset still loading in the background is finished here.
		if (asset->State != AssetLoadState::Ready)
			m_Impl->LoadNow(*asset);
		return AssetLease(std::move(asset));
	}

	AssetLease AssetStore::Request(const AssetCatalog& catalog, AssetId id, AssetKind kind)
	{
		if (!m_Impl->Workers)
			return Acquire(catalog, id, kind);
		Collect();
		return AssetLease(m_Impl->Start(catalog, id, kind, nullptr));
	}

	AssetLease AssetStore::Prefetch(const AssetCatalog& catalog, AssetId id, AssetKind kind) noexcept
	{
		if (!m_Impl->Workers)
			return {};
		try
		{
			Collect();
			return AssetLease(m_Impl->Start(catalog, id, kind, m_Impl->Workers));
		}
		catch (...)
		{
			return {};
		}
	}

	std::shared_ptr<ManagedAsset> AssetStore::Impl::Start(const AssetCatalog& catalog, AssetId id, AssetKind kind, JobSystem* parallel)
	{
		if (catalog.Get(id).Kind != kind)
			throw std::invalid_argument("Incorrect scene asset type: " + id.ToString());
		const auto source = ResolveAssetPath(Root, catalog.Get(id).SourcePath);
		if (!std::filesystem::is_regular_file(source))
			throw std::runtime_error("Missing referenced scene asset: " + id.ToString());
		auto& entry = Entries[id];
		if (auto asset = entry.lock())
		{
			if (asset->Record.Kind != kind)
				throw std::invalid_argument("Cannot change a live asset's type: " + id.ToString());
			return asset;
		}
		// No contents until the worker's decode is published (FD-22).
		auto asset = std::make_shared<ManagedAsset>(Renderer);
		asset->Record = catalog.Get(id);
		asset->Source = source;
		if (kind == AssetKind::Texture)
			asset->ColorSpace = catalog.GetTexture({ id }).ColorSpace;
		asset->State = AssetLoadState::Loading;
		auto load = std::make_shared<BackgroundLoad>();
		load->Source = source;
		load->Kind = kind;
		load->Part = asset->Record.Part;
		load->Lods = asset->Record.Lods;
		load->Workers = parallel;
		load->Stop = asset->LoadStop.get_token();
		Loads.push_back({ asset, load });
		auto job = std::make_unique<LoadJob>(LoadJob{ load, Tracker, asset });
		Tracker->Running.fetch_add(1, std::memory_order_relaxed);
		try
		{
			Workers->Submit(&RunLoad, job.get(), 0, JobSystem::Priority::Background);
		}
		catch (...)
		{
			Tracker->Running.fetch_sub(1, std::memory_order_relaxed);
			Loads.pop_back();
			throw;
		}
		job.release();
		entry = asset;
		return asset;
	}

	void AssetStore::UseWorkers(JobSystem* workers) noexcept
	{
		m_Impl->Workers = workers;
	}

	const char* AssetStore::FindReferenceError(const AssetCatalog& catalog, AssetId id, AssetKind kind) const
	{
		const auto* record = catalog.Find(id);
		if (!record)
			return "unregistered asset ID";
		if (record->Kind != kind)
			return "incorrect asset type";
		std::error_code error;
		if (!std::filesystem::is_regular_file(ResolveAssetPath(m_Impl->Root, record->SourcePath), error))
			return "missing asset file";
		return nullptr;
	}

	AssetCatalogUpdate AssetStore::PrepareCatalog(const AssetCatalog& catalog)
	{
		Collect();
		AssetCatalogUpdate update;
		for (const auto& [id, weak] : m_Impl->Entries)
			if (auto current = weak.lock())
			{
				const auto& record = catalog.Get(id);
				if (record.Kind != current->Record.Kind)
					throw std::invalid_argument("Cannot change a live asset's type: " + id.ToString());
				const auto color = record.Kind == AssetKind::Texture ? catalog.GetTexture({ id }).ColorSpace : current->ColorSpace;
				if (record.SourcePath != current->Record.SourcePath || record.Part != current->Record.Part ||
					record.Lods != current->Record.Lods || color != current->ColorSpace)
					update.m_Impl->Changes.push_back({ current, m_Impl->Load(catalog, id) });
			}
		return update;
	}

	AssetReloadResult AssetStore::ApplyReloads()
	{
		Collect();
		AssetReloadResult result;
		// Finished background loads first; one whose asset was released is dropped.
		std::erase_if(m_Impl->Loads, [&](Impl::Pending& pending)
		{
			if (!pending.Load->Done.load(std::memory_order_acquire))
				return false;
			if (const auto asset = pending.Asset.lock())
				result.Loaded += m_Impl->Publish(*asset, *pending.Load) ? 1 : 0;
			return true;
		});
		for (const auto& [id, weak] : m_Impl->Entries)
		{
			auto current = weak.lock();
			if (!current || !current->Watch || current->State != AssetLoadState::Ready)
				continue;
			auto decoded = current->Watch->Take();
			if (!decoded)
				continue;
			try
			{
				const auto publishStart = std::chrono::steady_clock::now();
				auto candidate = m_Impl->Load(Impl::RecordOf(*current), id, std::move(decoded));
				if (!candidate->IsCurrent())
					continue;
				// Commit swaps in the candidate's fresh watch, so the summary comes from this one.
				const std::chrono::duration<double, std::milli> publish = std::chrono::steady_clock::now() - publishStart;
				const auto summary = current->Watch->Published(publish);
				current->Commit(*candidate);
				result.Mesh |= current->Record.Kind == AssetKind::Mesh;
				result.Texture |= current->Record.Kind == AssetKind::Texture;
				result.Material |= current->Record.Kind == AssetKind::Material;
				// The H7 summary: trigger, import and publish times.
				Log(LogLevel::Info, "Replaced " + std::string(AssetKindName(current->Record.Kind)) + " " +
					PathToUtf8(current->Source) + "; " + summary);
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, "Cannot publish asset " + id.ToString() + ": " + error.what());
			}
		}
		return result;
	}

	void AssetStore::Collect()
	{
		std::erase_if(m_Impl->Entries, [](const auto& entry) { return entry.second.expired(); });
		m_Impl->Renderer.CollectResources();
	}

	AssetStoreStats AssetStore::GetStats() const noexcept
	{
		AssetStoreStats result;
		result.CachedEntries = m_Impl->Entries.size();
		for (const auto& [id, weak] : m_Impl->Entries)
			if (const auto asset = weak.lock())
			{
				++result.ResidentAssets;
				result.Watchers += asset->Watch != nullptr;
			}
		result.Loading = m_Impl->Loads.size();
		return result;
	}

	AssetId AssetLease::GetId() const noexcept { return m_Asset ? m_Asset->Record.Id : AssetId{}; }
	const SoundEvent* AssetLease::GetSoundEvent() const noexcept
	{
		return m_Asset ? m_Asset->Sound.get() : nullptr;
	}

	std::shared_ptr<const SkyImage> AssetLease::GetSky() const noexcept
	{
		return m_Asset ? m_Asset->Sky : nullptr;
	}

	std::shared_ptr<const PcmClip> AssetLease::GetClip() const noexcept
	{
		return m_Asset ? m_Asset->Clip : nullptr;
	}

	const MaterialDefinition* AssetLease::GetMaterial() const noexcept
	{
		return m_Asset ? m_Asset->Material.get() : nullptr;
	}

	const MaterialShader* AssetLease::GetMaterialShader() const noexcept
	{
		return m_Asset ? m_Asset->Shader.get() : nullptr;
	}

	const std::shared_ptr<const ModelSkeleton>& AssetLease::GetSkeleton() const noexcept
	{
		static const std::shared_ptr<const ModelSkeleton> none;
		return m_Asset ? m_Asset->Skeleton : none;
	}

	const std::shared_ptr<const AnimationClip>& AssetLease::GetAnimation() const noexcept
	{
		static const std::shared_ptr<const AnimationClip> none;
		return m_Asset ? m_Asset->Animation : none;
	}

	const std::shared_ptr<const AnimationGraph>& AssetLease::GetAnimationGraph() const noexcept
	{
		static const std::shared_ptr<const AnimationGraph> none;
		return m_Asset ? m_Asset->Graph : none;
	}

	const std::shared_ptr<const ModelSkin>& AssetLease::GetSkin() const noexcept
	{
		static const std::shared_ptr<const ModelSkin> none;
		return m_Asset ? m_Asset->Skin : none;
	}

	std::uint64_t AssetLease::GetRevision() const noexcept
	{
		return m_Asset ? m_Asset->Revision : 0;
	}

	AssetKind AssetLease::GetKind() const noexcept { return m_Asset ? m_Asset->Record.Kind : AssetKind::Unknown; }

	AssetLoadState AssetLease::GetLoadState() const noexcept
	{
		return m_Asset ? m_Asset->State : AssetLoadState::Failed;
	}

	MeshHandle AssetLease::GetMesh() const
	{
		if (GetKind() != AssetKind::Mesh)
			throw std::invalid_argument("Lease does not own a mesh");
		return m_Asset->Mesh;
	}

	TextureHandle AssetLease::GetTextureHandle() const
	{
		if (GetKind() != AssetKind::Texture)
			throw std::invalid_argument("Lease does not own a texture");
		return m_Asset->Texture;
	}

	const VulkanTexture& AssetLease::GetTexture() const
	{
		const auto* texture = m_Asset ? m_Asset->Renderer.ResolveTexture(GetTextureHandle()) : nullptr;
		if (!texture)
			throw std::invalid_argument("Lease does not own a live texture");
		return *texture;
	}
}
