#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/Math/Transform.hpp"
#include "Raven/Renderer/ColorVertex.hpp"
#include "Raven/Renderer/MeshLod.hpp"
#include "Raven/Renderer/SkinVertex.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	// One joint a skinned mesh's vertices name: the skeleton's joint, and the matrix from the space the mesh's
	// vertices are stored in to that joint's space when the mesh was bound. A joint's model transform times its
	// inverse bind matrix moves a bound vertex with the joint.
	struct SkinJoint
	{
		std::uint32_t Joint = 0;
		Mat4 InverseBind = Mat4::Identity();
		// The joint's name path, by which the mesh binds to a skeleton at run time, as clips do.
		std::string Path;
	};

	// What the model formats Raven imports (FBX through ufbx, glTF 2.0 through cgltf) decode to.
	struct ModelMesh
	{
		std::vector<ColorVertex> Vertices;
		// The full mesh.
		std::vector<std::uint32_t> Indices;
		// Its simpler LODs, each simpler than the one before, and their indices one after another. Decoders read the
		// ones the artist made (ModelLods.hpp); BuildMeshLods makes them where there are none, and finishes both.
		std::vector<MeshLod> Lods;
		std::vector<std::uint32_t> LodIndices;
		// A skinned mesh's influences, one per vertex, and the joints they name (at most MaxSkinPalette); both
		// empty for a static mesh.
		std::vector<SkinVertex> Skin;
		std::vector<SkinJoint> Palette;
	};

	// A joint's transform relative to its parent, in the engine's axes and metres: scale, then rotate, then
	// translate.
	struct JointPose
	{
		Vec3 Position{};
		Quat Rotation{};
		Vec3 Scale{ 1.0f, 1.0f, 1.0f };
	};

	// One joint of a model file's skeleton (docs/SkeletalAnimationDesign.md, A1).
	struct ModelJoint
	{
		std::string Name;
		// The node's name path in the file, as parts name theirs (FD-23); clips name their joints by it.
		std::string Path;
		// An earlier joint of the list; -1 for a joint at the model's root.
		std::int32_t Parent = -1;
		// The file's rest pose, which its meshes are bound in.
		JointPose Rest;
	};

	// Whether a graph's mask or an attachment that says `name` means `joint`: its own name, with as many of its parents'
	// names before it as it takes to tell it from another, "arm.r/hand".
	inline bool IsNamed(const ModelJoint& joint, std::string_view name) noexcept
	{
		const std::string_view path = joint.Path;
		return !name.empty() && path.ends_with(name) &&
			(path.size() == name.size() || path[path.size() - name.size() - 1] == '/');
	}

	// Every node a skin of the file binds or the file marks as a bone, with their ancestors, parents first. The
	// joint indices of palettes and the joint order of clips are this list's. Empty for a file without bones.
	struct ModelSkeleton
	{
		std::vector<ModelJoint> Joints;
	};

	// One animation of a model file, sampled at ClipSampleRate (T2): frame f is at f / ClipSampleRate seconds,
	// except the last, which is at Duration. Poses holds every joint of frame 0, then of frame 1, and so on.
	struct ModelClip
	{
		std::string Name;
		// The name paths of the joints the poses are for: the file's skeleton, in its order.
		std::vector<std::string> Joints;
		float Duration = 0.0f;
		std::uint32_t FrameCount = 0;
		std::vector<JointPose> Poses;
	};

	// The skeletal limits every model format shares (docs/SkeletalAnimationDesign.md, T2); docs/AssetSystem.md lists
	// them for designers.
	// Joints per skeleton: the common real-time limit, and every palette index fits a byte.
	inline constexpr std::size_t MaxSkeletonJoints = 256;
	// Joints per skinned vertex: the largest are kept and renormalized.
	inline constexpr std::size_t MaxSkinInfluences = 4;
	// Palette entries per skinned mesh: a SkinVertex names them in a byte.
	inline constexpr std::size_t MaxSkinPalette = 256;
	// One sampling rate for every clip, so the runtime samples them alike; ACL compresses the samples (AN-C).
	inline constexpr float ClipSampleRate = 30.0f;
	// The longest clip: 5 minutes at 30 Hz of a 256-joint skeleton is 92 MB of samples before compression.
	inline constexpr double MaxAnimationSeconds = 300.0;

	// Clip names as sidecars record them, from the names in the file in file order (file format; never change): '#'
	// and '\\' are escaped with a backslash, an empty name is "(unnamed)", and a repeated name gets "#2", "#3".
	RAVEN_API std::vector<std::string> NameClips(std::span<const std::string> names);

	// The frames of a clip `duration` seconds long (at least 1), and the time of one of them: f / ClipSampleRate,
	// except the last frame, which is at the end.
	RAVEN_API std::uint32_t ClipFrameCount(double duration) noexcept;
	RAVEN_API double ClipFrameTime(std::uint32_t frame, std::uint32_t frameCount, double duration) noexcept;

	// A joint pose as a matrix (translation * rotation * scale).
	RAVEN_API Mat4 JointPoseMatrix(const JointPose& pose) noexcept;

	// One influence on a vertex before packing: a palette entry and its weight, in any scale.
	struct SkinInfluence
	{
		std::uint32_t Entry = 0;
		float Weight = 0.0f;
	};

	// Packs a vertex's influences: the MaxSkinInfluences largest positive weights, renormalized and rounded to
	// 255ths that sum to 255. Nothing when no weight is positive and finite.
	RAVEN_API std::optional<SkinVertex> PackSkinWeights(std::span<const SkinInfluence> influences);

	// Whether two inverse bind matrices of one joint bind it alike, give or take rounding, so they share a palette entry.
	bool SameBind(const Mat4& left, const Mat4& right) noexcept;

	// A decoded mesh's palette while its importer reads skins: one entry per skeleton joint and inverse bind
	// matrix, so the meshes of a merged decode that were bound alike share entries.
	class SkinPaletteBuilder
	{
	public:
		// The entry for a joint bound with this matrix, and the joint's name path; throws past MaxSkinPalette.
		std::uint32_t Add(std::uint32_t joint, std::string_view jointPath, const Mat4& inverseBind,
			const std::filesystem::path& path);
		// The palette for the finished vertices, whose entries are renumbered to it: only joints that move one of them.
		// A file's skin names its whole skeleton for every part, and each entry costs a matrix a frame per character.
		std::vector<SkinJoint> Take(std::span<SkinVertex> skin);

	private:
		std::vector<SkinJoint> m_Palette;
	};

	// One node of a model file (docs/RenderingContentDesign.md, FD-23): its name path, its parent in
	// the list (parents come first, -1 for a top-level node), its transform relative to the parent in
	// the engine's axes and metres, and whether it holds a mesh, which makes it a part.
	struct ModelFileNode
	{
		std::string Path;
		std::string Name;
		std::int32_t Parent = -1;
		Vec3 Position{};
		Quat Rotation{};
		Vec3 Scale{ 1.0f, 1.0f, 1.0f };
		bool Mesh = false;
		// The part's material in the file (glTF), or -1: FBX parts take the entity's material.
		std::int32_t Material = -1;
	};

	// The part that merges everything in one material of a model file with several (docs/CrowdsDesign.md, CR2), beside the
	// nodes' own in the sidecar's part table; -1 for what has none. No node's path starts with '#'. File format; never
	// change.
	RAVEN_API std::string MergedPartPath(std::int32_t material);
	// The materials of a file's parts in the file's order, each once.
	std::vector<std::int32_t> PartMaterials(std::span<const ModelFileNode> nodes);


	// The limits every model format shares (owner decision Q1, 2026-12-02; docs/AssetSystem.md lists them for
	// designers). Packaged games read their meshes made (docs/CrowdsDesign.md, section 24) but still decode skeletons
	// and clips at load, so these bound making a mesh and a player's memory.
	// Triangles per model file: the same 300k-triangle building loads as glTF and as FBX. A model at the limit
	// takes about 2.9 GB of corners (16M x 3 x 60 bytes) while it is welded.
	inline constexpr std::size_t MaxModelTriangles = 16 * 1024 * 1024;
	// The model file itself (.fbx, .gltf, .glb with its embedded buffers); a .gltf's external .bin buffers have
	// their own, larger limit (MaxModelBufferBytes, below).
	inline constexpr std::size_t MaxModelFileBytes = 64 * 1024 * 1024;
	// Each external buffer of a glTF model (ListModelBuffers).
	inline constexpr std::size_t MaxModelBufferBytes = 1024ull * 1024 * 1024;

	// Every model format by extension (.fbx, .gltf, .glb): the same calls FbxMesh.hpp and GltfModel.hpp make
	// for one format. IsModelFile says whether a file's extension is one of them.
	RAVEN_API bool IsModelFile(const std::filesystem::path& path);
	RAVEN_API std::vector<std::byte> ReadModelBytes(const std::filesystem::path& path);
	RAVEN_API ModelMesh DecodeModelMesh(std::span<const std::byte> bytes, const std::filesystem::path& path,
		std::string_view part = {});
	RAVEN_API std::vector<ModelFileNode> ReadModelNodes(std::span<const std::byte> bytes, const std::filesystem::path& path);
	RAVEN_API std::vector<std::string> ListModelParts(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// The other files a model reads its data from: a glTF's external buffers; none for FBX.
	RAVEN_API std::vector<std::filesystem::path> ListModelBuffers(std::span<const std::byte> bytes,
		const std::filesystem::path& path);
	// The file's skeleton; no joints for a file without bones.
	RAVEN_API ModelSkeleton ReadModelSkeleton(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// The names of the file's animations, in file order; a repeated name gets "#2", as nodes do.
	RAVEN_API std::vector<std::string> ListModelClips(std::span<const std::byte> bytes, const std::filesystem::path& path);
	// One animation of the file, sampled over the file's skeleton. Throws when the file has no animation `name`.
	RAVEN_API ModelClip DecodeModelClip(std::span<const std::byte> bytes, const std::filesystem::path& path,
		std::string_view name);
}
