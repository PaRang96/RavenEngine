// Generates the tool-made Samples scenes: Puzzle, Collection, Physics, Characters, the M8 showcase scenes, the benchmark grids and
// the Battle scene.
// Run it without arguments for the commands; Usage() builds that list from the command and benchmark tables below.

#include "Raven/Core/PathText.hpp"
#include "CartModel.hpp"
#include "CastModel.hpp"
#include "WalkerModel.hpp"
#include "SampleSceneBuilder.hpp"

#include "Raven/Assets/Model.hpp"
#include "Raven/Core/Files.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace
{
	using namespace Raven;
	using Samples::SampleSceneBuilder;

	const AssetId Cube = AssetId::Parse("6938c6b9-72ca-4bc1-b0bf-9dc31e158087");
	// The sky photographs in Content/Skies (docs/VisualQualityDesign.md, V4).
	const AssetId MiddaySky = AssetId::Parse("20c967e0-e0f9-47a6-96e4-f8deee4fea93");
	const AssetId NightSky = AssetId::Parse("f1f6657d-26cc-4d57-b052-2e52705d173e");
	// The sample color grade (Content/Grading, docs/VisualQualityDesign.md, V5).
	const AssetId WarmEveningGrade = AssetId::Parse("f4ccc541-bee3-4576-9b3b-2d0bee5ee699");
	// The sample selection circle (Content/Textures/Decals, scripts/MakeDecalTexture.py, V8).
	const AssetId SelectionRing = AssetId::Parse("6c3d60fe-a1e4-4c88-8045-c393a6a10656");
	// The Knight's animation graph (Content/Animation, docs/CharactersDesign.md).
	const AssetId KnightGraph = AssetId::Parse("3f0c7f52-6f0e-4a8b-9d53-0c1f3a7be9d4");
	// Its sounds (Content/Sounds, scripts/MakeCharacterSounds.py).
	const AssetId StepSound = AssetId::Parse("e2b7a9d6-3c41-4e58-a0f7-91c5d8b6f249");
	const AssetId HitSound = AssetId::Parse("069198e1-778d-48d3-a290-06badfc4e67d");
	const AssetId SwingSound = AssetId::Parse("74d3f1b8-a65e-4c92-8b1d-0f7e2c9a635a");
	const AssetId Sphere = AssetId::Parse("79607ed4-7591-4672-b47b-7107b21ac4ac");
	const AssetRef<AudioAsset> Win{ AssetId::Parse("ef451c5a-02db-4d81-89a1-ec2ea98ed719") };

	// Radians: a half turn about Z.
	constexpr float HalfTurn = std::numbers::pi_v<float>;

	ECS::TransformComponent Pose(Vec3 position, Vec3 scale = { 1, 1, 1 }, Vec3 rotation = {})
	{
		ECS::TransformComponent transform;
		transform.Position = position;
		transform.Rotation = rotation;
		transform.Scale = scale;
		return transform;
	}

	// The shared material files in Content/Materials (docs/RenderingContentDesign.md, FD-18). The inline
	// values match each file, so an object still draws the same if its file cannot be used.
	const AssetId UvGrid = Samples::GridTexture;
	const AssetId PaintMaterial = AssetId::Parse("b4946988-0380-4c4c-a812-0534e5287ca2");
	const AssetId GridMaterial = AssetId::Parse("5ca26efa-0438-4103-8bcd-93ac6f13d59f");
	const AssetId SignalMaterial = AssetId::Parse("5035a9fe-7513-48b9-8b15-42664830e0cf");
	// Content/Materials/Stripes, which draws with the sample material shader Content/Shaders/Stripes.hlsl.
	const AssetId StripesMaterial = AssetId::Parse("8f9c513a-9588-4a1b-b3db-f316fa659d54");
	// Content/Materials/Wave, whose shader moves vertices (B0 contract 2).
	const AssetId WaveMaterial = AssetId::Parse("16184a05-0ae8-4951-8b23-90ee998fc660");

	// The showcase materials in Content/Materials/Showcase (docs/VisualQualityDesign.md, V2): Poly Haven
	// texture sets (CC0) with their tiling for each surface.
	const AssetId HallFloorMaterial = AssetId::Parse("09340f95-98f9-4df1-8dac-b6a78d66c9e0");
	const AssetId HallWallMaterial = AssetId::Parse("305006ec-ec55-4954-8307-c4c4c6dad5f9");
	const AssetId PillarMaterial = AssetId::Parse("62f6b9c5-e6d2-477c-8887-0eb8cac8338d");
	const AssetId WoodPlankMaterial = AssetId::Parse("af5ec720-1253-4a4d-a484-33efcdda2fa1");
	const AssetId CrateMaterial = AssetId::Parse("d32e0203-b537-4fb4-9f15-d8c68d3e958c");
	const AssetId BarrelMaterial = AssetId::Parse("87d80a6b-2d78-4328-83a0-89ccfcd94fe2");
	const AssetId RugMaterial = AssetId::Parse("e1bb2756-9029-471b-8ffc-577ecb2e1dae");
	const AssetId RoofMaterial = AssetId::Parse("73676185-3fd3-451a-97d5-537c43de2cc2");
	const AssetId CourtyardMaterial = AssetId::Parse("e47fce16-2c02-4ce3-b7a6-8c2eea266101");
	const AssetId GlowMaterial = AssetId::Parse("cc4fddb6-0c74-44ee-92e1-5b43c3b07d4e");
	const AssetId RoadLongMaterial = AssetId::Parse("08f46502-494d-4857-9605-572637c70e5e");
	const AssetId RoadCrossMaterial = AssetId::Parse("e811e9cf-7e62-465c-97a4-a571659645aa");
	const AssetId BuildingBrickMaterial = AssetId::Parse("48b698a7-5d1f-43c2-a59d-196f44de0f53");
	const AssetId TowerStoneMaterial = AssetId::Parse("ba2b64fc-0598-4695-937b-79eb9f6abce3");
	const AssetId ArmorMaterial = AssetId::Parse("20d77f74-a877-4ab9-8dd9-a9116bfa67a1");
	const AssetId RoofMetalMaterial = AssetId::Parse("52be37cb-8926-4cb7-b7aa-d6fa3c1f14be");

	ECS::MaterialComponent FileMaterial(AssetId file)
	{
		ECS::MaterialComponent material;
		material.Lit = true;
		material.Material.Id = file;
		return material;
	}

	ECS::MaterialComponent Material(bool lit, AssetId texture = {})
	{
		ECS::MaterialComponent material;
		material.Lit = lit;
		material.BaseColorTexture.Id = texture;
		material.Material.Id = !lit ? SignalMaterial : texture == UvGrid ? GridMaterial : PaintMaterial;
		return material;
	}

	// A lit material drawn from the first material file a part of the glTF model names.
	ECS::MaterialComponent ModelMaterial(const std::filesystem::path& file)
	{
		auto material = Material(true);
		for (const auto& node : ReadModel(file).Nodes)
			if (node.Material.IsValid())
			{
				material.Material.Id = node.Material;
				break;
			}
		return material;
	}

	// The benchmark grids (docs/RenderingContentDesign.md, measurement 3; B0 contract 9): every mesh count, its columns
	// and the ID its scene carries, the one list of them. Counts above 4,000 are the stress scenes (docs/GpuDrivenDesign.md,
	// G6), generated into benchmark snapshots and never tracked in Content; scripts/Benchmark3D.py repeats the
	// IDs. The IDs are file format: never change one.
	struct BenchmarkSize
	{
		std::uint32_t Meshes;
		std::uint32_t Columns;
		const char* Id;
	};
	constexpr BenchmarkSize BenchmarkSizes[]
	{
		{ 100, 10, "5f708ee7-8927-4b46-9434-20a5392eb2c4" },
		{ 500, 25, "675da478-1d28-4440-8d75-4bccd9942c31" },
		{ 2000, 50, "84d2e14b-30ba-4158-b3e4-dcfad32b35e0" },
		{ 4000, 80, "b61438cc-321d-41da-b9ec-1d17b34d7357" },
		{ 10000, 125, "3c5e1f0a-7d2b-4e61-9a84-1b0c6f2d9e31" },
		{ 50000, 250, "8a41d7c2-5b9e-4f03-b6d1-2e7f90c4a358" },
		{ 100000, 400, "d29f6b14-0c83-4a7e-8f52-6b1e3a9d07c4" },
	};

	std::string BenchmarkCounts()
	{
		std::string counts;
		for (const auto& size : BenchmarkSizes)
			counts += (counts.empty() ? "" : ", ") + std::to_string(size.Meshes);
		return counts;
	}

	const BenchmarkSize& FindBenchmarkSize(std::uint32_t meshes)
	{
		for (const auto& size : BenchmarkSizes)
			if (size.Meshes == meshes)
				return size;
		throw std::invalid_argument("Benchmark mesh count must be one of " + BenchmarkCounts());
	}

	// Which objects rotate, and where they sit in the scene file (docs/RenderingContentDesign.md,
	// measurement 3): every fifth at random file positions (the default), the same fifth first in the
	// file, or every object.
	enum class Animation
	{
		Scattered,
		Contiguous,
		All,
	};

	// Wall: the grid stands upright, wholly in view of a camera in front of it (the M0 to M7 benchmark).
	// Field: the grid lies on a ground plane under a high, tilted camera, as an RTS army does, so most
	// objects cast a visible sun shadow (docs/VisualQualityDesign.md, T8 budget).
	enum class Layout
	{
		Wall,
		Field,
	};

	// The most local lights a benchmark scene may ask for.
	constexpr std::uint32_t MaxBenchmarkLights = 4096;

	// create-benchmark's arguments after the output: <mesh-count> [scattered|contiguous|all] [wall|field] [lights]
	// [shadowed].
	struct BenchmarkOptions
	{
		const BenchmarkSize* Size = nullptr;
		Animation Rotating = Animation::Scattered;
		Layout Arrangement = Layout::Wall;
		std::uint32_t Lights = 0;
		std::uint32_t ShadowedLights = 0;
	};

	std::uint32_t ParseCount(std::string_view value, const char* what, std::uint32_t max)
	{
		std::uint32_t count = 0;
		const auto parsed = std::from_chars(value.data(), value.data() + value.size(), count);
		if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || count > max)
			throw std::invalid_argument(std::string(what) + " must be a whole number from 0 to " + std::to_string(max));
		return count;
	}

	BenchmarkOptions ParseBenchmarkOptions(std::span<char* const> arguments)
	{
		BenchmarkOptions options;
		options.Size = &FindBenchmarkSize(ParseCount(arguments[0], "The benchmark mesh count",
			std::numeric_limits<std::uint32_t>::max()));
		if (arguments.size() > 1)
		{
			const std::string_view placement = arguments[1];
			if (placement == "contiguous")
				options.Rotating = Animation::Contiguous;
			else if (placement == "all")
				options.Rotating = Animation::All;
			else if (placement != "scattered")
				throw std::invalid_argument("Benchmark animation must be scattered, contiguous or all");
		}
		if (arguments.size() > 2)
		{
			const std::string_view arrangement = arguments[2];
			if (arrangement != "wall" && arrangement != "field")
				throw std::invalid_argument("Benchmark layout must be wall or field");
			options.Arrangement = arrangement == "field" ? Layout::Field : Layout::Wall;
		}
		if (arguments.size() > 3)
			options.Lights = ParseCount(arguments[3], "Benchmark lights", MaxBenchmarkLights);
		if (arguments.size() > 4)
			options.ShadowedLights = ParseCount(arguments[4], "Benchmark shadowed lights", MaxBenchmarkLights);
		// The lights sit over the near part of the field, 1 to 4 m up, far out of reach of the wall layout's grid.
		if (options.Lights > 0 && options.Arrangement == Layout::Wall)
			throw std::invalid_argument("Benchmark lights need the field layout");
		if (options.ShadowedLights > options.Lights)
			throw std::invalid_argument("Benchmark shadowed lights cannot outnumber the lights");
		return options;
	}

	// The fixed linear congruential sequence that places the benchmark's lights. Recorded V6 field measurements depend on
	// where the lights land, so the sequence must stay bit-identical.
	class BenchmarkSequence
	{
	public:
		float Next(float low, float high) noexcept
		{
			m_State = m_State * 1664525u + 1013904223u;
			return low + (high - low) * static_cast<float>(m_State >> 8) / 16777216.0f;
		}

	private:
		std::uint32_t m_State = 4242u;
	};

	constexpr float BenchmarkSpacing = 1.55f;

	float BenchmarkOffset(std::uint32_t index, std::uint32_t count)
	{
		return (static_cast<float>(index) - .5f * static_cast<float>(count - 1)) * BenchmarkSpacing;
	}

	struct BenchmarkView
	{
		ECS::TransformComponent Spawn;
		ECS::CameraComponent Lens;
	};

	// The wall's camera keeps the whole grid in view (the 4,000-mesh camera frames 80 x 50 meshes at 79 units); the
	// field's sits above the near edge, looking across it, with shadows reaching 150 m from the camera.
	BenchmarkView FitBenchmarkCamera(std::uint32_t columns, std::uint32_t rows, Layout layout)
	{
		BenchmarkView view{ Pose({ 0, -79.0f, 0 }), {} };
		if (columns * rows > 4000)
		{
			const float scale = std::max(static_cast<float>(columns) / 80.0f, static_cast<float>(rows) / 50.0f);
			view.Spawn.Position.Y = -79.0f * scale;
			view.Lens.FarPlane = 100.0f * scale;
		}
		if (layout == Layout::Field)
		{
			const float halfDepth = .5f * BenchmarkSpacing * static_cast<float>(rows);
			view.Spawn = Pose({ 0, -halfDepth - 20.0f, 60.0f }, { 1, 1, 1 }, { -.6f, 0, 0 });
			view.Lens.FarPlane = 600.0f;
		}
		return view;
	}

	void AddBenchmarkGround(SampleSceneBuilder& scene, std::uint32_t columns, std::uint32_t rows)
	{
		const float halfDepth = .5f * BenchmarkSpacing * static_cast<float>(rows);
		const float width = BenchmarkSpacing * static_cast<float>(columns) + 20.0f;
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.6f }, { width, 2.0f * halfDepth + 20.0f, .2f }), { .45f, .5f, .38f, 1 },
			Material(true));
	}

	// Point lights over the near part of the field, the budget of local lights in view (docs/VisualQualityDesign.md, V6);
	// the first shadowedCount cast shadows (V6b).
	void AddBenchmarkLights(SampleSceneBuilder& scene, std::uint32_t rows, std::uint32_t lightCount, std::uint32_t shadowedCount)
	{
		BenchmarkSequence sequence;
		const float near = -.5f * BenchmarkSpacing * static_cast<float>(rows);
		for (std::uint32_t index = 0; index < lightCount; ++index)
		{
			ECS::LocalLightComponent light;
			light.Lumens = sequence.Next(400.0f, 3000.0f);
			light.Temperature = sequence.Next(1800.0f, 6500.0f);
			light.Range = sequence.Next(4.0f, 10.0f);
			light.CastShadows = index < shadowedCount;
			const float x = sequence.Next(-60.0f, 60.0f);
			const float y = sequence.Next(near, near + 100.0f);
			const float z = sequence.Next(1.0f, 4.0f);
			scene.Light("benchmark-light-" + std::to_string(index), Pose({ x, y, z }), light);
		}
	}

	// The grid: a row group per row and a pivot per object holding its mesh; the animated pivots rotate.
	void AddBenchmarkGrid(SampleSceneBuilder& scene, std::uint32_t columns, std::uint32_t rows, Animation animation,
		Layout layout)
	{
		for (std::uint32_t row = 0; row < rows; ++row)
			scene.Group("row-" + std::to_string(row), layout == Layout::Field ? Pose({ 0, BenchmarkOffset(row, rows), 0 }) :
				Pose({ 0, 0, BenchmarkOffset(row, rows) }));
		const auto animated = [animation](std::uint32_t index)
		{
			return animation == Animation::All || index % 5 == 0;
		};
		// Contiguous creates the animated objects first; sequential IDs keep that order in the file.
		std::vector<std::uint32_t> order(rows * columns);
		for (std::uint32_t index = 0; index < order.size(); ++index)
			order[index] = index;
		if (animation == Animation::Contiguous)
			std::stable_partition(order.begin(), order.end(), animated);
		const auto paint = Material(true);
		const auto textured = Material(true, UvGrid);
		for (const auto index : order)
		{
			const auto row = index / columns, column = index % columns;
			const auto suffix = std::to_string(index);
			const bool animate = animated(index);
			const auto pivot = (animate ? "benchmark-rotor-" : "pivot-") + suffix;
			scene.Group(pivot, Pose({ BenchmarkOffset(column, columns), 0, 0 }));
			scene.Parent(pivot, "row-" + std::to_string(row));
			if (animate)
				scene.Rotator(pivot, {}, { 0, .65f, 0 }, 1);
			const auto mesh = "mesh-" + suffix;
			scene.Mesh(mesh, index % 2 == 0 ? Cube : Sphere, Pose({ .12f, 0, 0 }, { .68f, .68f, .68f }),
				index % 2 == 0 ? Vec4{ .9f, .55f, .18f, 1 } : Vec4{ .22f, .67f, .9f, 1 },
				index % 4 == 0 ? textured : paint);
			scene.Parent(mesh, pivot);
		}
	}

	SceneFile CreateBenchmark(const BenchmarkOptions& options)
	{
		const auto columns = options.Size->Columns;
		const auto rows = options.Size->Meshes / columns;
		SampleSceneBuilder scene;
		if (options.Rotating == Animation::Contiguous)
			scene.UseSequentialIds();
		if (options.Arrangement == Layout::Field)
			AddBenchmarkGround(scene, columns, rows);
		AddBenchmarkLights(scene, rows, options.Lights, options.ShadowedLights);
		AddBenchmarkGrid(scene, columns, rows, options.Rotating, options.Arrangement);
		const auto view = FitBenchmarkCamera(columns, rows, options.Arrangement);
		scene.Camera("main", view.Spawn, view.Lens, {});
		scene.Lighting("sun", {});
		return scene.Finish();
	}

	// The sprite budget scene (docs/RenderingContentDesign.md, B1 and the sprite budget): a 100 x 100
	// wall of quads facing the camera, alternating opaque and blended in a checkerboard so blended
	// sprites overlap opaque ones and each other's rows, with both sample textures. Zero sprites gives
	// the control scene: the same camera and light without the wall.
	// The sprite budget scenes' counts and IDs, generated into benchmark snapshots like the stress scenes; the IDs are
	// file format and repeated in scripts/Benchmark3D.py.
	struct SpriteBenchmarkSize
	{
		std::uint32_t Sprites;
		const char* Id;
	};
	constexpr SpriteBenchmarkSize SpriteBenchmarkSizes[]
	{
		{ 0, "c6f2a8d1-4e97-4b3c-8d05-7a1e9f3b6c42" },
		{ 10000, "5b0e9c3a-2f61-4d8e-a7c4-93e1d6f0b215" },
	};

	const SpriteBenchmarkSize& FindSpriteBenchmarkSize(std::uint32_t sprites)
	{
		for (const auto& size : SpriteBenchmarkSizes)
			if (size.Sprites == sprites)
				return size;
		throw std::invalid_argument("Sprite benchmark count must be 0 or 10000");
	}

	SceneFile CreateSpriteBenchmark(const SpriteBenchmarkSize& size)
	{
		const std::uint32_t spriteCount = size.Sprites;
		constexpr std::uint32_t columns = 100;
		constexpr float spacing = .5f;
		const AssetRef<TextureAsset> grid{ Samples::GridTexture };
		const AssetRef<TextureAsset> alternate{ Samples::AlternateTexture };
		SampleSceneBuilder scene;
		for (std::uint32_t index = 0; index < spriteCount; ++index)
		{
			const auto row = index / columns, column = index % columns;
			const bool blended = (row + column) % 2 == 1;
			ECS::SpriteComponent sprite;
			sprite.Texture = row % 2 == 0 ? grid : alternate;
			sprite.Tint = blended ? Vec4{ .65f, .8f, 1.0f, .55f } : Vec4{ 1, 1, 1, 1 };
			sprite.BlendMode = blended ? ECS::SpriteBlendMode::Alpha : ECS::SpriteBlendMode::Opaque;
			sprite.SortOrder = static_cast<std::int32_t>(column);
			// Blended quads sit slightly in front and overlap their neighbours.
			const float depth = blended ? -.05f : 0.0f;
			scene.Sprite("sprite-" + std::to_string(index),
				Pose({ (static_cast<float>(column) - 49.5f) * spacing, depth, (static_cast<float>(row) - 49.5f) * spacing },
					blended ? Vec3{ .7f, 1, .7f } : Vec3{ .45f, 1, .45f }),
				sprite);
		}
		ECS::CameraComponent lens;
		lens.FarPlane = 200.0f;
		scene.Camera("main", Pose({ 0, -60.0f, 0 }), lens, {});
		scene.Lighting("sun", {});
		return scene.Finish();
	}

	SceneFile CreatePuzzle()
	{
		SampleSceneBuilder scene;
		const auto paint = Material(true);
		const auto signal = Material(false);
		// The floor shows the sample material shader; its inline values are the paint fallback.
		auto stripes = paint;
		stripes.Material.Id = StripesMaterial;
		const auto mesh = [&](const std::string& id, Vec3 position, Vec3 scale, Vec4 color, bool sphere = false)
		{
			scene.Mesh(id, sphere ? Sphere : Cube, Pose(position, scale), color,
				id.starts_with("switch") || id == "goal" ? signal : id == "floor" ? stripes : paint);
		};
		scene.Group("rig", Pose({ 0, 10, 0 }));
		scene.Group("assembly-a", Pose({ -2, 9, 0 }));
		scene.Group("assembly-b", Pose({ 2, 9, 0 }, { -1, .8f, 1.2f }));
		for (const std::string tail : { "a", "b" })
		{
			const auto base = "base-" + tail, arm = "arm-" + tail, mount = "mount-" + tail, tip = "tip-" + tail;
			mesh(base, { 0, 0, .7f }, { .3f, .3f, 1.4f }, { .6f, .6f, .8f, 1 });
			mesh(arm, { 0, 0, 1.5f }, { 1.8f, .2f, .2f }, { .9f, .45f, .15f, 1 });
			scene.Group(mount, Pose({ .6f, 0, 0 }));
			mesh(tip, {}, { .25f, 1.5f, 1.5f }, { .2f, .8f, 1, 1 }, true);
			scene.Parent(base, "assembly-" + tail);
			scene.Parent(arm, "assembly-" + tail);
			scene.Parent(mount, arm);
			scene.Parent(tip, mount);
		}
		mesh("switch-a", { -2, 6, .9f }, { .65f, .35f, .65f }, { 1, .4f, .1f, 1 });
		mesh("switch-b", { 2, 6, .9f }, { .65f, .35f, .65f }, { 1, .4f, .1f, 1 });
		mesh("floor", { 0, 10, -.15f }, { 8, 16, .15f }, { .65f, .7f, .8f, 1 });
		mesh("wall-left", { -2.5f, 11, 1.5f }, { 3, .3f, 3 }, { .5f, .55f, .65f, 1 });
		mesh("wall-right", { 2.5f, 11, 1.5f }, { 3, .3f, 3 }, { .5f, .55f, .65f, 1 });
		mesh("gate", { 0, 11, 1.5f }, { 2, .3f, 3 }, { .7f, .25f, .8f, 1 });
		mesh("goal", { 0, 14, .6f }, { 1, 1, 1 }, { .1f, .85f, 1, 1 }, true);
		scene.Camera("main", Pose({ 0, -7.8f, 2.2f }, { 1, 1, 1 }, { -.12f, 0, 0 }), {}, { 0, .5f, .5f });
		scene.Parent("main", "rig");
		scene.Lighting("sun", {});
		scene.WinSound(Win);
		scene.ControlledMesh("arm-a");
		scene.Beacon("goal", 1.25f);
		scene.Switch("switch-a");
		scene.Switch("switch-b");
		scene.Rotator("arm-a", "switch-a", { 0, 0, std::numbers::pi_v<float> / 2 }, 1.2f);
		scene.Rotator("arm-b", "switch-b", { 0, 0, -std::numbers::pi_v<float> / 2 }, 1.2f);
		scene.Door("gate", { "arm-a", "arm-b" }, { 0, 0, 3.6f }, 1.0f);
		scene.Goal("goal", "gate", 1.25f);
		return scene.Finish();
	}

	// Physics bodies on the sample meshes (docs/GameServicesDesign.md, FD-32): a crate pyramid, a ramp
	// and bouncing spheres on a static floor. The cube mesh is 1 m per side and the sphere 1 m across,
	// so the default collider sizes match them at any scale.
	// contentRoot holds Meshes/Cart.fbx with its part table (B7).
	SceneFile CreatePhysics(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		const auto paint = Material(true);
		const auto grid = Material(true, UvGrid);
		ECS::ColliderComponent box;
		ECS::ColliderComponent ball;
		ball.Shape = ECS::ColliderShape::Sphere;
		ECS::RigidBodyComponent crate;
		crate.Mass = 8.0f;
		crate.Friction = 0.6f;
		ECS::RigidBodyComponent bouncy;
		bouncy.Mass = 2.0f;
		bouncy.Restitution = 0.55f;
		bouncy.Friction = 0.3f;

		scene.Mesh("floor", Cube, Pose({ 0, 10, -.25f }, { 16, 16, .5f }), { .55f, .6f, .68f, 1 }, grid);
		scene.Physics("floor", box);
		// A decorative sphere with no collider, drawn by the sample shader that moves its vertices.
		auto wave = paint;
		wave.Material.Id = WaveMaterial;
		scene.Mesh("jelly", Sphere, Pose({ -1.5f, 5.5f, 1.2f }, { 1.6f, 1.6f, 1.6f }), { 1, 1, 1, 1 }, wave);
		// Low walls keep rolling spheres on the floor.
		const std::pair<const char*, ECS::TransformComponent> walls[]{
			{ "wall-near", Pose({ 0, 2.15f, .3f }, { 16, .3f, .6f }) },
			{ "wall-far", Pose({ 0, 17.85f, .3f }, { 16, .3f, .6f }) },
			{ "wall-left", Pose({ -7.85f, 10, .3f }, { .3f, 15.4f, .6f }) },
			{ "wall-right", Pose({ 7.85f, 10, .3f }, { .3f, 15.4f, .6f }) } };
		for (const auto& [name, pose] : walls)
		{
			scene.Mesh(name, Cube, pose, { .4f, .45f, .55f, 1 }, paint);
			scene.Physics(name, box);
		}
		scene.Mesh("ramp", Cube,Pose({ 4.5f, 12, 1.2f }, { 5, 3, .3f }, { 0, -.45f, 0 }), { .45f, .5f, .6f, 1 }, paint);
		scene.Physics("ramp", box);
		constexpr float size = .8f;
		for (int row = 0; row < 5; ++row)
			for (int column = 0; column < 5 - row; ++column)
			{
				const auto name = "crate-" + std::to_string(row) + "-" + std::to_string(column);
				const float x = -3.0f + (static_cast<float>(column) - .5f * static_cast<float>(4 - row)) * (size + .02f);
				scene.Mesh(name, Cube, Pose({ x, 10, size * (static_cast<float>(row) + .5f) + .01f }, { size, size, size }),
					(row + column) % 2 ? Vec4{ .9f, .55f, .18f, 1 } : Vec4{ .8f, .4f, .12f, 1 }, paint);
				scene.Physics(name, box, crate);
			}
		for (int index = 0; index < 6; ++index)
		{
			const auto name = "ball-" + std::to_string(index);
			const float x = 3.0f + static_cast<float>(index % 3) * 1.1f;
			const float y = 11.0f + static_cast<float>(index / 3) * 1.2f;
			scene.Mesh(name, Sphere, Pose({ x, y, 5.0f + static_cast<float>(index) * .9f }, { .7f, .7f, .7f }),
				{ .22f, .67f, .9f, 1 }, paint);
			scene.Physics(name, ball, bouncy);
		}
		// Movers (FD-47): capsules walking circles, over the ramp's foot and through the crates.
		ECS::MoverComponent walker;
		walker.Radius = .35f;
		walker.HalfHeight = .45f;
		const std::tuple<const char*, Vec3, float, float> walkers[]{
			{ "walker-0", { 0, 6, 0 }, 3.0f, 2.5f },
			{ "walker-1", { 3, 12, 0 }, 2.5f, -2.0f },
			{ "walker-2", { -4, 12, 0 }, 2.0f, 3.0f } };
		for (const auto& [name, center, radius, speed] : walkers)
		{
			scene.Mesh(name, Sphere, Pose({ center.X + radius, center.Y, 1.0f }, { .7f, .7f, 1.6f }), { .3f, .85f, .4f, 1 },
				paint);
			Samples::PatrolComponent patrol;
			patrol.Center = center;
			patrol.Radius = radius;
			patrol.Speed = speed;
			scene.Patrol(name, walker, patrol);
		}
		// The model with parts (B7, FD-23), decorative and without colliders: on the left the file's own ID,
		// every part merged into one mesh; on the right its node hierarchy as entities, one per part.
		const auto cart = contentRoot / "Meshes/Cart.fbx";
		const auto model = ReadModel(cart);
		scene.Mesh("cart-whole", model.Id, Pose({ -5.5f, 4, 0 }, { 1.5f, 1.5f, 1.5f }), { .85f, .3f, .25f, 1 }, paint);
		scene.Model("cart-parts", cart, Pose({ 5.5f, 4, 0 }, { 1.5f, 1.5f, 1.5f }), { .2f, .22f, .25f, 1 }, paint,
			{ { "Body", { .85f, .3f, .25f, 1 } } });
		// The skeletal test character (docs/SkeletalAnimationDesign.md, A1) from both formats, its joints shown by Shift+F10.
		scene.Model("character-fbx", contentRoot / "Meshes/Walker.fbx", Pose({ -1.2f, 3.5f, 0 }), { .9f, .75f, .55f, 1 }, paint);
		scene.Model("character-gltf", contentRoot / "Meshes/Walker.gltf", Pose({ 1.2f, 3.5f, 0 }), { .55f, .7f, .9f, 1 }, paint);
		// A real rigged character (AN-F), the CC0 KayKit Knight (Meshes/KayKit/README.md), from both formats. The FBX
		// names its texture by the artist's own path, so it borrows the glTF's material.
		const auto knightGltf = contentRoot / "Meshes/KayKit/Knight.glb";
		scene.Model("knight-fbx", contentRoot / "Meshes/KayKit/Knight.fbx", Pose({ -3.0f, 3.5f, 0 }), { 1, 1, 1, 1 },
			ModelMaterial(knightGltf));
		scene.Model("knight-gltf", knightGltf, Pose({ 3.0f, 3.5f, 0 }), { 1, 1, 1, 1 }, paint);
		// They walk in place (A2): the walkers their own clip, the Knights one from the pack's clip file on their rig, each
		// from its own format, since FBX and glTF turn the rig's root differently and the binding refuses the other's.
		scene.Play("character-fbx", contentRoot / "Meshes/Walker.fbx", "Walk");
		scene.Play("character-gltf", contentRoot / "Meshes/Walker.gltf", "Walk");
		scene.Play("knight-fbx", contentRoot / "Meshes/KayKit/Rig_Medium_MovementBasic.fbx", "Walking_A");
		scene.Play("knight-gltf", contentRoot / "Meshes/KayKit/Rig_Medium_MovementBasic.glb", "Walking_A");
		scene.Camera("main", Pose({ 0, -4, 5 }, { 1, 1, 1 }, { -.42f, 0, 0 }), {}, { 0, 10, 1 });
		scene.Lighting("sun", {});
		return scene.Finish();
	}

	// A fixed pseudo-random sequence, so generated scenes are identical on every run.
	class SceneRandom
	{
	public:
		explicit SceneRandom(std::uint32_t seed) : m_State(seed) {}

		// Uniform in [low, high).
		float Next(float low, float high)
		{
			m_State ^= m_State << 13;
			m_State ^= m_State >> 17;
			m_State ^= m_State << 5;
			return low + (high - low) * static_cast<float>(m_State % 1'000'000u) / 1'000'000.0f;
		}

	private:
		std::uint32_t m_State;
	};

	// The M8 showcase scenes (docs/VisualQualityDesign.md, V0) put the target genres' situations on screen
	// with the sample meshes only; they are the visual reference each M8 step is judged against.
	//
	// Overlook: a wide view from a high, tilted camera at sunset over two bases, many simple units in
	// formation, buildings, towers and forest edges.
	SceneFile CreateOverlook()
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto paint = Material(true);
		SceneRandom random(20261130u);
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.25f }, { 240, 240, .5f }), { .40f, .44f, .30f, 1 }, paint);
		scene.Mesh("road", Cube, Pose({ 0, 0, .01f }, { 6, 200, .04f }), { 1, 1, 1, 1 }, FileMaterial(RoadLongMaterial));
		scene.Mesh("crossroad", Cube, Pose({ 0, 0, .02f }, { 160, 5, .04f }), { 1, 1, 1, 1 }, FileMaterial(RoadCrossMaterial));
		// Two bases at either end of the road: houses, halls and towers.
		for (int side = 0; side < 2; ++side)
		{
			const float baseY = side == 0 ? -62.0f : 62.0f;
			const Vec4 roof = side == 0 ? Vec4{ .62f, .30f, .22f, 1 } : Vec4{ .28f, .36f, .58f, 1 };
			for (int index = 0; index < 36; ++index)
			{
				const auto name = "building-" + std::to_string(side) + "-" + std::to_string(index);
				const float x = random.Next(-34.0f, 34.0f);
				const float y = baseY + random.Next(-20.0f, 20.0f);
				// Keep the road clear.
				if (x > -6.0f && x < 6.0f)
					continue;
				const Vec3 size{ random.Next(4.0f, 10.0f), random.Next(4.0f, 10.0f), random.Next(3.0f, 9.0f) };
				const float stone = random.Next(.8f, 1.0f);
				scene.Mesh(name, Cube, Pose({ x, y, size.Z * .5f }, size, { 0, 0, random.Next(-.2f, .2f) }),
					{ stone, stone * .97f, stone * .92f, 1 }, FileMaterial(BuildingBrickMaterial));
				scene.Mesh(name + "-roof", Cube, Pose({ x, y, size.Z + .4f }, { size.X + .6f, size.Y + .6f, .8f }), roof,
					FileMaterial(RoofMetalMaterial));
			}
			for (int index = 0; index < 4; ++index)
			{
				const auto name = "tower-" + std::to_string(side) + "-" + std::to_string(index);
				const float x = index % 2 == 0 ? -40.0f : 40.0f;
				const float y = baseY + (index < 2 ? -24.0f : 24.0f);
				scene.Mesh(name, Cube, Pose({ x, y, 9 }, { 4, 4, 18 }), { 1, 1, 1, 1 }, FileMaterial(TowerStoneMaterial));
				scene.Mesh(name + "-top", Sphere, Pose({ x, y, 19.5f }, { 5, 5, 3 }), roof, FileMaterial(RoofMetalMaterial));
			}
		}
		// Ten formations of 300 units facing each other across the crossroad.
		constexpr int formationColumns = 20, formationRows = 15;
		constexpr float unitSpacing = 1.25f;
		// Where the near middle formation's units stand, for their selection circles.
		std::vector<Vec3> selectedFeet;
		for (int formation = 0; formation < 10; ++formation)
		{
			const int side = formation / 5;
			const float centerX = (static_cast<float>(formation % 5) - 2.0f) * 30.0f;
			const float centerY = side == 0 ? -18.0f : 18.0f;
			const Vec4 team = side == 0 ? Vec4{ .78f, .22f, .16f, 1 } : Vec4{ .18f, .34f, .82f, 1 };
			for (int row = 0; row < formationRows; ++row)
				for (int column = 0; column < formationColumns; ++column)
				{
					const auto name = "unit-" + std::to_string(formation) + "-" + std::to_string(row * formationColumns + column);
					const float x = centerX + (static_cast<float>(column) - .5f * (formationColumns - 1)) * unitSpacing;
					const float y = centerY + (static_cast<float>(row) - .5f * (formationRows - 1)) * unitSpacing;
					const Vec3 position{ x + random.Next(-.15f, .15f), y + random.Next(-.15f, .15f), .7f };
					scene.Mesh(name, Sphere, Pose(position, { .7f, .7f, 1.4f }), team, FileMaterial(ArmorMaterial));
					if (formation == 2 && row >= 10 && column >= 6 && column < 12)
						selectedFeet.push_back({ position.X, position.Y, 0.0f });
				}
		}
		// A selection (docs/VisualQualityDesign.md, V8): a block of the near middle formation outlined where seen, and
		// a few of the far one outlined through whatever stands in front of them.
		ECS::OutlineComponent selected;
		selected.Color = { 1.0f, .82f, .25f, 1 };
		selected.WidthPixels = 2.0f;
		for (int row = 10; row < 15; ++row)
			for (int column = 6; column < 12; ++column)
				scene.Outline("unit-2-" + std::to_string(row * formationColumns + column), selected);
		// Each selected unit stands in a selection circle, a decal on the ground around its feet that glows so it reads
		// in shade; a glowing rally ring marks the crossroad, drawn over the road (V8).
		ECS::DecalComponent circle;
		circle.Texture.Id = SelectionRing;
		circle.Color = { .55f, 1.0f, .45f, 1 };
		circle.EmissiveLuminance = 3000.0f;
		for (std::size_t index = 0; index < selectedFeet.size(); ++index)
			scene.Decal("selection-" + std::to_string(index), Pose(selectedFeet[index], { 1.6f, 1.6f, .6f }), circle);
		ECS::DecalComponent rally;
		rally.Texture.Id = SelectionRing;
		rally.Color = { .35f, .75f, 1.0f, .9f };
		rally.EmissiveLuminance = 3000.0f;
		rally.SortOrder = 1;
		scene.Decal("rally", Pose({ 0, 0, 0 }, { 8, 8, 1 }), rally);
		// Fog of war (the screen mask, V8): the near base and the selected units see their ground, and so do the tracked
		// scouts in the far formation; the rest of the field is explored ground, dimmed and grayed.
		scene.FogOfWar("fog-of-war", Samples::FogOfWarComponent{});
		scene.Group("near-camp", Pose({ 0, -62, 0 }));
		scene.Vision("near-camp", 52.0f);
		for (int row = 10; row < 15; ++row)
			for (int column = 6; column < 12; ++column)
				scene.Vision("unit-2-" + std::to_string(row * formationColumns + column), 14.0f);
		for (int column = 8; column < 12; ++column)
			scene.Vision("unit-7-" + std::to_string(12 * formationColumns + column), 7.0f);
		ECS::OutlineComponent tracked;
		tracked.Color = { .45f, .85f, 1.0f, 1 };
		tracked.WidthPixels = 3.0f;
		tracked.Visibility = ECS::OutlineVisibility::Always;
		for (int column = 8; column < 12; ++column)
			scene.Outline("unit-7-" + std::to_string(12 * formationColumns + column), tracked);
		// Forest patches along the east and west edges: a trunk and a crown per tree.
		for (int index = 0; index < 300; ++index)
		{
			const auto name = "tree-" + std::to_string(index);
			const float x = (index % 2 == 0 ? -1.0f : 1.0f) * random.Next(70.0f, 115.0f);
			const float y = random.Next(-110.0f, 110.0f);
			const float height = random.Next(5.0f, 9.0f);
			scene.Mesh(name, Cube, Pose({ x, y, height * .35f }, { .5f, .5f, height * .7f }), { .36f, .26f, .18f, 1 }, paint);
			const float crown = random.Next(3.0f, 5.0f);
			scene.Mesh(name + "-crown", Sphere, Pose({ x, y, height * .75f }, { crown, crown, crown * 1.3f }),
				{ .20f, random.Next(.36f, .46f), .16f, 1 }, paint);
		}
		ECS::CameraComponent lens;
		lens.VerticalFovRadians = .75f;
		lens.NearPlane = .5f;
		lens.FarPlane = 400.0f;
		// Late-afternoon light (docs/VisualQualityDesign.md, V-D).
		lens.ExposureEv100 = 13.0f;
		// The sample grade (Content/Grading, scripts/MakeGradingTable.py): warmer highlights for the evening light.
		lens.GradingTable.Id = WarmEveningGrade;
		scene.Camera("main", Pose({ 0, -78, 58 }, { 1, 1, 1 }, { -.72f, 0, 0 }), lens, {});
		// A low sun in the west, warm, under a clear blue sky.
		ECS::LightingComponent sunset;
		sunset.Direction = Normalize(Vec3{ .80f, .35f, -.30f });
		sunset.SunIlluminance = 15000.0f;
		sunset.SunTemperature = 3600.0f;
		sunset.SkyLuminance = 2500.0f;
		sunset.SkyTemperature = 9000.0f;
		scene.Lighting("sun", sunset);
		// An evening haze in the low ground, lit gold toward the sun (docs/VisualQualityDesign.md, V7).
		ECS::FogComponent haze;
		haze.VisibilityMeters = 2500.0f;
		haze.BaseHeight = 0.0f;
		haze.HalvingHeight = 25.0f;
		haze.SunScattering = 0.7f;
		scene.Fog("haze", haze);
		return scene.Finish();
	}

	constexpr Vec4 HallWhite{ 1, 1, 1, 1 };
	constexpr Vec4 HallFlame{ 1.0f, .55f, .15f, 1 };

	// The hall: 14 m by 22 m inside, 4.5 m high, with a 4 m doorway in the north wall, pillars with torches, tables,
	// barrels, crates and a lit window.
	void AddHall(SampleSceneBuilder& scene, SceneRandom& random)
	{
		const auto glow = Material(false);
		constexpr Vec4 white = HallWhite, darkWood{ .7f, .62f, .55f, 1 };
		constexpr Vec4 flame = HallFlame;
		const auto wall = FileMaterial(HallWallMaterial), floor = FileMaterial(HallFloorMaterial);
		// The hall: 14 m by 22 m inside, 4.5 m high, with a 4 m doorway in the north wall.
		scene.Mesh("hall-floor", Cube, Pose({ 0, 0, -.15f }, { 14.6f, 22.6f, .3f }), white, floor);
		scene.Mesh("hall-roof", Cube, Pose({ 0, 0, 4.75f }, { 15, 23, .5f }), darkWood, FileMaterial(RoofMaterial));
		scene.Mesh("wall-west", Cube, Pose({ -7.25f, 0, 2.25f }, { .5f, 23, 4.5f }), white, wall);
		scene.Mesh("wall-east", Cube, Pose({ 7.25f, 0, 2.25f }, { .5f, 23, 4.5f }), white, wall);
		scene.Mesh("wall-south", Cube, Pose({ 0, -11.25f, 2.25f }, { 15, .5f, 4.5f }), white, wall);
		scene.Mesh("wall-north-west", Cube, Pose({ -4.75f, 11.25f, 2.25f }, { 5.5f, .5f, 4.5f }), white, wall);
		scene.Mesh("wall-north-east", Cube, Pose({ 4.75f, 11.25f, 2.25f }, { 5.5f, .5f, 4.5f }), white, wall);
		scene.Mesh("door-lintel", Cube, Pose({ 0, 11.25f, 4.0f }, { 4, .5f, 1 }), white, wall);
		// Cloth runners down the aisle.
		for (int index = 0; index < 2; ++index)
			scene.Mesh("rug-" + std::to_string(index), Cube, Pose({ 0, index == 0 ? -6.0f : 3.0f, .01f }, { 2.4f, 7.5f, .02f }),
				{ .85f, .25f, .22f, 1 }, FileMaterial(RugMaterial));
		for (int index = 0; index < 10; ++index)
		{
			const float x = index < 5 ? -3.5f : 3.5f;
			const float y = -8.0f + static_cast<float>(index % 5) * 4.0f;
			const auto name = "pillar-" + std::to_string(index);
			scene.Mesh(name, Cube, Pose({ x, y, 2.25f }, { .7f, .7f, 4.5f }), white, FileMaterial(PillarMaterial));
			// A torch on the side of each pillar that faces the aisle, and its fire's light (docs/VisualQualityDesign.md, V6)
			// at the flame's centre; the flame casts no shadow of its own light (V6b).
			scene.Mesh("torch-" + std::to_string(index), Sphere, Pose({ x + (x < 0 ? .62f : -.62f), y, 2.75f }, { .18f, .18f, .26f }),
				flame, glow, ECS::MeshShadows::Off);
			ECS::LocalLightComponent fire;
			fire.Shape = ECS::LocalLightShape::Sphere;
			fire.Radius = .09f;
			fire.Lumens = 400.0f;
			fire.Temperature = 1900.0f;
			fire.Range = 9.0f;
			// Every Hall light casts shadows; the eight nearest in view draw them (V6b).
			fire.CastShadows = true;
			scene.Light("torch-light-" + std::to_string(index), Pose({ x + (x < 0 ? .62f : -.62f), y, 2.75f }), fire);
		}
		for (int index = 0; index < 2; ++index)
		{
			const float x = index == 0 ? -5.4f : 5.4f;
			scene.Mesh("table-" + std::to_string(index), Cube, Pose({ x, -1, .4f }, { 1.1f, 9, .8f }), white,
				FileMaterial(WoodPlankMaterial));
			scene.Mesh("bench-" + std::to_string(index), Cube, Pose({ x + (index == 0 ? .95f : -.95f), -1, .23f }, { .4f, 9, .46f }),
				darkWood, FileMaterial(WoodPlankMaterial));
		}
		for (int index = 0; index < 10; ++index)
		{
			const float x = (index % 2 == 0 ? -1.0f : 1.0f) * random.Next(5.6f, 6.4f);
			const float y = random.Next(-10.0f, -6.0f);
			if (index % 3 == 0)
				scene.Mesh("crate-" + std::to_string(index), Cube, Pose({ x, y, .4f }, { .8f, .8f, .8f }, { 0, 0, random.Next(-.4f, .4f) }),
					white, FileMaterial(CrateMaterial));
			else
				scene.Mesh("barrel-" + std::to_string(index), Sphere, Pose({ x, y, .5f }, { .7f, .7f, 1.0f }), white,
					FileMaterial(BarrelMaterial));
		}
		// A lit window in the hall's west wall, glowing into the room: a rect light facing +X (+Y turned to +X).
		ECS::LocalLightComponent window;
		window.Shape = ECS::LocalLightShape::Rect;
		window.Width = 1.2f;
		window.Height = 1.6f;
		window.Lumens = 2000.0f;
		window.Temperature = 2700.0f;
		window.Range = 9.0f;
		window.CastShadows = true;
		scene.Light("west-window", Pose({ -6.98f, -4.0f, 2.3f }, { 1, 1, 1 }, { 0, 0, -std::numbers::pi_v<float> / 2 }), window);
		scene.Mesh("west-window-pane", Cube, Pose({ -6.99f, -4.0f, 2.3f }, { .02f, 1.2f, 1.6f }), flame, glow,
			ECS::MeshShadows::Off);
	}

	// The courtyard beyond the doorway: a 30 m square with low walls, a well under a lantern, braziers and trees.
	void AddCourtyard(SampleSceneBuilder& scene, SceneRandom& random)
	{
		const auto paint = Material(true);
		const auto glow = Material(false);
		constexpr Vec4 white = HallWhite;
		constexpr Vec4 flame = HallFlame;
		const auto wall = FileMaterial(HallWallMaterial);
		scene.Mesh("courtyard", Cube, Pose({ 0, 26.5f, -.16f }, { 30, 30, .3f }), white, FileMaterial(CourtyardMaterial));
		scene.Mesh("court-wall-north", Cube, Pose({ 0, 41.5f, .8f }, { 30, .6f, 1.6f }), white, wall);
		scene.Mesh("court-wall-west", Cube, Pose({ -15, 26.5f, .8f }, { .6f, 30, 1.6f }), white, wall);
		scene.Mesh("court-wall-east", Cube, Pose({ 15, 26.5f, .8f }, { .6f, 30, 1.6f }), white, wall);
		scene.Mesh("well", Cube, Pose({ 0, 26, .5f }, { 2.4f, 2.4f, 1 }), white, FileMaterial(PillarMaterial));
		scene.Mesh("well-water", Sphere, Pose({ 0, 26, 1.0f }, { 1.8f, 1.8f, .05f }), { .10f, .16f, .22f, 1 }, paint);
		// A lantern hung above the well, shining down: a spot light (+Y turned to -Z).
		ECS::LocalLightComponent lantern;
		lantern.Shape = ECS::LocalLightShape::Spot;
		lantern.Lumens = 2000.0f;
		lantern.Temperature = 3000.0f;
		lantern.Range = 10.0f;
		lantern.InnerAngleRadians = .35f;
		lantern.OuterAngleRadians = .6f;
		lantern.CastShadows = true;
		scene.Light("well-lantern", Pose({ 0, 26, 5.5f }, { 1, 1, 1 }, { -std::numbers::pi_v<float> / 2, 0, 0 }), lantern);
		for (int index = 0; index < 4; ++index)
		{
			const float x = index % 2 == 0 ? -6.0f : 6.0f;
			const float y = index < 2 ? 18.0f : 34.0f;
			scene.Mesh("brazier-" + std::to_string(index), Cube, Pose({ x, y, .5f }, { .6f, .6f, 1 }), white, FileMaterial(BarrelMaterial));
			scene.Mesh("brazier-fire-" + std::to_string(index), Sphere, Pose({ x, y, 1.15f }, { .5f, .5f, .4f }), flame, glow,
				ECS::MeshShadows::Off);
			ECS::LocalLightComponent fire;
			fire.Lumens = 1500.0f;
			fire.Temperature = 1800.0f;
			fire.Range = 12.0f;
			fire.CastShadows = true;
			scene.Light("brazier-light-" + std::to_string(index), Pose({ x, y, 1.6f }), fire);
		}
		for (int index = 0; index < 8; ++index)
		{
			const float x = (index % 2 == 0 ? -1.0f : 1.0f) * random.Next(9.0f, 13.0f);
			const float y = random.Next(14.0f, 39.0f);
			const auto name = "court-tree-" + std::to_string(index);
			scene.Mesh(name, Cube, Pose({ x, y, 2 }, { .4f, .4f, 4 }), { .34f, .25f, .17f, 1 }, paint);
			scene.Mesh(name + "-crown", Sphere, Pose({ x, y, 4.6f }, { 3, 3, 3.6f }), { .16f, .30f, .14f, 1 }, paint);
		}
	}

	// Hall: a torch-lit hall at night opening through a doorway onto a courtyard (docs/VisualQualityDesign.md, V0).
	SceneFile CreateHall()
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		SceneRandom random(1130u);
		AddHall(scene, random);
		AddCourtyard(scene, random);
		ECS::CameraComponent lens;
		lens.FarPlane = 120.0f;
		// A moonlit night lit inside by torches (docs/VisualQualityDesign.md, V-D, V6): the camera adapts between the
		// torchlit hall and the dark courtyard.
		lens.ExposureEv100 = 3.0f;
		lens.ExposureMode = ECS::CameraExposureMode::Automatic;
		scene.Camera("main", Pose({ 0, -8.5f, 1.7f }, { 1, 1, 1 }, { -.04f, 0, 0 }), lens, {});
		// A faintly glowing ward circle painted across the end of the far rug and the floor past it (V8).
		ECS::DecalComponent ward;
		ward.Texture.Id = SelectionRing;
		ward.Color = { 1.0f, .78f, .35f, .85f };
		ward.EmissiveLuminance = 2.5f;
		scene.Decal("ward", Pose({ 0, 7.2f, 0 }, { 3, 3, .6f }), ward);
		// Full moonlight and a dark night sky.
		ECS::LightingComponent moon;
		moon.Direction = Normalize(Vec3{ .30f, .60f, -.75f });
		moon.SunIlluminance = 0.3f;
		moon.SunTemperature = 4100.0f;
		moon.SkyLuminance = 0.03f;
		moon.SkyTemperature = 12000.0f;
		// A clear night sky photograph (Content/Skies), turned so its moon lies where this light comes from.
		moon.Sky.Id = NightSky;
		scene.Lighting("moon", moon);
		return scene.Finish();
	}

	// The Khronos glTF test models (docs/VisualQualityDesign.md, V-E), fetched by scripts/FetchTestModels.py into the
	// ignored Content/External/Khronos. Their licenses are beside them: Metal-Rough Spheres and Sponza are CC-BY 4.0
	// (Khronos Group; Frank Meinl and Crytek for Sponza), Flight Helmet and Toy Car CC0.
	std::filesystem::path KhronosModel(const std::filesystem::path& contentRoot, const char* model)
	{
		const auto path = contentRoot / "External/Khronos" / model;
		if (!std::filesystem::is_regular_file(path))
			throw std::runtime_error(PathToUtf8(path) + " is missing: run scripts/FetchTestModels.py --tool <RavenSceneTool>");
		return path;
	}

	// The clear midday daylight the reference scenes share (docs/VisualQualityDesign.md, V-D), from each scene's own sun
	// direction.
	ECS::LightingComponent Daylight(Vec3 direction)
	{
		ECS::LightingComponent sun;
		sun.Direction = Normalize(direction);
		sun.SunIlluminance = 100000.0f;
		sun.SunTemperature = 5600.0f;
		sun.SkyLuminance = 8000.0f;
		sun.SkyTemperature = 9000.0f;
		return sun;
	}

	// How the Knight holds the sword and the shield: each on its hand's joint.
	constexpr const char* KnightSwordJoint = "handslot.r";
	constexpr const char* KnightShieldJoint = "handslot.l";
	// The shield's middle is its plate, with the grip behind it. Here the hand is on the grip, and neither the elbow nor
	// the helmet comes through the plate in any clip the Knight plays.
	ECS::TransformComponent KnightShieldPlace()
	{
		return Pose({ -.1f, -.165f, .05f }, { 1, 1, 1 }, { 0, 0, -.26f });
	}

	// The sword's blade, from the guard to the tip. Only the game asks what it touches.
	ECS::ColliderComponent Blade()
	{
		ECS::ColliderComponent blade;
		blade.Size = { .157f, .05f, .565f };
		blade.Offset = { 0, 0, .845f };
		blade.Sensor = true;
		return blade;
	}

	// Characters (docs/CharactersDesign.md): a Knight that walks a round by itself, up a ramp and off its end, two that
	// practise on each other, and one the player walks. All play Content/Animation/Knight.ravenanim, with a sword and a
	// shield on their hands' joints.
	SceneFile CreateCharacters(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		// Sequential IDs make the file the same on every run.
		scene.UseSequentialIds();
		const auto paint = Material(true);
		ECS::ColliderComponent box;
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.1f }, { 60, 60, .2f }), { .16f, .2f, .13f, 1 }, paint);
		scene.Physics("ground", box);
		// The round crosses the platform from right to left: up the ramp, along the top, and off the far edge.
		constexpr Vec3 center{ 0, 4, 0 };
		constexpr float radius = 5.0f, height = 1.4f, run = 3.4f, width = 3.2f, thick = .3f;
		const float slope = std::atan2(height, run), length = std::hypot(height, run);
		constexpr Vec4 stone{ .3f, .28f, .25f, 1 };
		scene.Mesh("platform", Cube, Pose({ -.6f, 8.7f, height / 2 }, { 2.4f, width, height }), stone, paint);
		scene.Physics("platform", box);
		// Its top edge meets the platform's.
		scene.Mesh("ramp", Cube, Pose({ .6f + run / 2 - std::sin(slope) * thick / 2, 8.1f, height / 2 - std::cos(slope) * thick / 2 },
			{ length, width + 1.2f, thick }, { 0, slope, 0 }), stone, paint);
		scene.Physics("ramp", box);

		const auto model = contentRoot / "Meshes/KayKit/Knight.glb";
		const auto knight = ReadModel(model);
		ECS::MoverComponent mover;
		mover.Origin = ECS::MoverOrigin::Feet;
		// One capsule, as wide as the helmet (1.22 m) and up to its top (2.4 m): the Knight walks with it, and it is all a
		// sword can hit.
		mover.Radius = .6f;
		mover.HalfHeight = .6f;
		mover.Layer = Samples::HitLayer;
		const auto sword = ReadModel(contentRoot / "Meshes/KayKit/sword_1handed.gltf");
		const auto shield = ReadModel(contentRoot / "Meshes/KayKit/shield_badge.gltf");
		const auto add = [&](const std::string& name, Vec3 position, float heading, Vec4 tint,
			Samples::CharacterComponent character)
		{
			character.StepSound.Id = StepSound;
			character.SwingSound.Id = SwingSound;
			character.HitSound.Id = HitSound;
			scene.MergedModel(name, knight, Pose(position, { 1, 1, 1 }, { 0, 0, heading }), tint, paint);
			scene.Model(name + "-sword", sword, Pose({}), { 1, 1, 1, 1 }, paint);
			scene.Physics(name + "-sword", Blade());
			scene.Attach(name + "-sword", name, KnightSwordJoint);
			scene.Model(name + "-shield", shield, KnightShieldPlace(), { 1, 1, 1, 1 }, paint);
			scene.Attach(name + "-shield", name, KnightShieldJoint);
			scene.Character(name, KnightGraph, mover, character, name + "-sword");
		};
		Samples::CharacterComponent walks;
		walks.Center = center;
		walks.Radius = radius;
		// Face to face, each stepping in for its blow while the other rests: turned a little, so each blade passes outside
		// the other's shield the whole way.
		constexpr float apart = 2.1f, stepsIn = .6f, turned = -.21f;
		constexpr Vec3 left{ -1.9f - apart / 2, 4, 0 }, right{ -1.9f + apart / 2, 4, 0 };
		Samples::CharacterComponent practises;
		practises.Center = left;
		practises.StepIn = { stepsIn, 0, 0 };
		add("practises-left", left, HalfTurn / 2 + turned, { .8f, 1.0f, .72f, 1 }, practises);
		practises.Center = right;
		practises.StepIn = { -stepsIn, 0, 0 };
		practises.Clock = 1.75f;
		add("practises-right", right, -HalfTurn / 2 + turned, { 1.0f, .92f, .6f, 1 }, practises);
		add("walks-alone", { center.X, center.Y - radius, 0 }, 0, { .68f, .8f, 1.0f, 1 }, walks);
		Samples::CharacterComponent steered;
		steered.Steered = true;
		add("steered", { 1.2f, 2.2f, 0 }, 0, { 1.0f, .72f, .68f, 1 }, steered);

		ECS::CameraComponent lens;
		lens.FarPlane = 200.0f;
		scene.Camera("main", Pose({ 0, -6.0f, 3.6f }, { 1, 1, 1 }, { -.26f, 0, 0 }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// For looking at how a character and what it holds fit together (docs/AnimationGuide.md): the Knight with sword and
	// shield in two clips a page, four moments of each from left to right, seen from the front, its left side and behind.
	struct SheetClip
	{
		const char* File;
		const char* Name;
		float Seconds;
	};
	constexpr SheetClip SheetClips[] = {
		{ "General", "Idle_A", 1.067f }, { "MovementBasic", "Walking_A", 1.067f }, { "MovementBasic", "Running_A", 0.8f }, { "MovementBasic", "Jump_Idle", 1.067f },
		{ "MovementBasic", "Jump_Land", 0.667f }, { "General", "Hit_A", 0.667f }, { "MovementAdvanced", "Dodge_Forward", 0.4f }, { "MovementAdvanced", "Dodge_Backward", 0.4f },
		{ "MovementAdvanced", "Dodge_Left", 0.4f }, { "MovementAdvanced", "Dodge_Right", 0.4f }, { "CombatMelee", "Melee_1H_Attack_Slice_Diagonal", 1.0f },
		{ "MovementAdvanced", "Walking_Backwards", 1.067f } };
	SceneFile CreatePoseSheet(const std::filesystem::path& contentRoot, std::uint32_t page)
	{
		constexpr std::uint32_t moments = 4, clipsOnPage = 2;
		constexpr float across = 2.4f, down = 3.4f;
		if (page >= std::size(SheetClips) / clipsOnPage)
			throw std::invalid_argument(std::format("The pose sheet has pages 0 to {}", std::size(SheetClips) / clipsOnPage - 1));
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto folder = contentRoot / "Meshes/KayKit";
		const auto knight = ReadModel(folder / "Knight.glb"), sword = ReadModel(folder / "sword_1handed.gltf"),
			shield = ReadModel(folder / "shield_badge.gltf");
		const auto paint = Material(true);
		for (std::uint32_t column = 0; column < moments * clipsOnPage; ++column)
		{
			const auto& clip = SheetClips[page * clipsOnPage + column / moments];
			const auto file = folder / (std::string("Rig_Medium_") + clip.File + ".glb");
			const auto id = SampleSceneBuilder::FindClip(file, clip.Name);
			for (int row = 0; row < 3; ++row)
			{
				const auto name = std::format("{}-{}-{}", clip.Name, column, row);
				const float x = (static_cast<float>(column) - .5f * static_cast<float>(moments * clipsOnPage - 1)) * across;
				scene.MergedModel(name, knight, Pose({ x, 0, static_cast<float>(1 - row) * down }, { 1, 1, 1 },
					{ 0, 0, static_cast<float>(-row) * HalfTurn / 2 }), { 1, 1, 1, 1 }, paint);
				scene.Hold(name, id, clip.Seconds * (static_cast<float>(column % moments) + .5f) / static_cast<float>(moments));
				scene.Model(name + "-sword", sword, Pose({}), { 1, 1, 1, 1 }, paint);
				scene.Attach(name + "-sword", name, KnightSwordJoint);
				scene.Model(name + "-shield", shield, KnightShieldPlace(), { 1, 1, 1, 1 }, paint);
				scene.Attach(name + "-shield", name, KnightShieldJoint);
			}
		}
		ECS::CameraComponent lens;
		lens.ProjectionMode = ECS::CameraProjectionMode::Orthographic;
		lens.OrthographicHeight = 3 * down + .6f;
		lens.FarPlane = 60.0f;
		scene.Camera("main", Pose({ 0, -20, 1.2f }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// The scenes of CH6's measurements (docs/CharactersDesign.md), generated into benchmark reports by
	// scripts/Benchmark3D.py `characters` and never tracked in Content. Their characters come from `create-cast-model`.
	const AssetId CastGraph = AssetId::Parse("c2d4a8f0-6b13-4e97-8a5c-7f0e39d1b264");
	constexpr const char* CastModelPath = "Meshes/Cast.gltf";

	// The Knight's graph in small, for the clips of `create-cast-model`: a blend by speed, a swing of the upper body, a
	// dodge and a flinch. The clips' IDs are new on every import, so the graph is written after it.
	std::string CreateCastGraph(const std::filesystem::path& contentRoot)
	{
		const auto clip = [&](const char* name) { return SampleSceneBuilder::FindClip(contentRoot / CastModelPath, name).ToString(); };
		return std::format(R"(raven-animation-graph 1
id {}
parameter speed 0 smooth 0.12
flag airborne
trigger attack wait 0.2
trigger hit
trigger dodge wait 0.1
parameter ahead
parameter side
layer Body
state Move
  blend speed
    0.0 clip {}
    1.6 clip {}
      event step 0.25
      event step 0.75
    4.0 clip {}
      event step 0.17
      event step 0.52
state Dodge
  clip {} once
transition Move -> Dodge when dodge fade 0.05
transition Dodge -> Move at end fade 0.15
layer Arms mask Chest
state Rest
  empty
state Swing
  clip {} once
    event blow 0.38
transition Rest -> Swing when attack fade 0.1
transition Swing -> Rest at end fade 0.25
layer Flinch additive
state Calm
  empty
state Hit
  clip {} once
transition Calm -> Hit when hit fade 0.05
transition Hit -> Calm at end fade 0.2
)", CastGraph.ToString(), clip("Idle"), clip("Walk"), clip("Run"), clip("Dodge"), clip("Slash"), clip("Flinch"));
	}

	// Characters on circles around one middle. All on a circle stand, walk and run at the same time, so none runs into
	// the next.
	struct CastRing
	{
		float Radius;
		std::uint32_t Count;
	};

	// Decision 1's 50 characters, around `middle`, each with a sword and a shield.
	constexpr CastRing CastRings[] = { { 2.5f, 8 }, { 4.0f, 16 }, { 5.5f, 26 } };
	void AddCast(SampleSceneBuilder& scene, const std::filesystem::path& contentRoot, Vec3 middle)
	{
		const auto person = ReadModel(contentRoot / CastModelPath);
		const auto sword = ReadModel(contentRoot / "Meshes/KayKit/sword_1handed.gltf");
		const auto shield = ReadModel(contentRoot / "Meshes/KayKit/shield_badge.gltf");
		const auto paint = Material(true);
		ECS::MoverComponent mover;
		mover.Origin = ECS::MoverOrigin::Feet;
		mover.Radius = .3f;
		mover.HalfHeight = .55f;
		// Its capsule is what a sword can hit of it.
		mover.Layer = Samples::HitLayer;
		std::uint32_t number = 0;
		for (const auto& ring : CastRings)
		{
			for (std::uint32_t place = 0; place < ring.Count; ++place)
			{
				const float angle = 2.0f * HalfTurn * static_cast<float>(place) / static_cast<float>(ring.Count);
				const auto name = "cast-" + std::to_string(number++);
				Samples::CharacterComponent character;
				character.Center = middle;
				character.Radius = ring.Radius;
				// Each circle is elsewhere in its round.
				character.Clock = ring.Radius;
				const float shade = static_cast<float>(number % 5) * .12f;
				scene.MergedModel(name, person, Pose(middle + Vec3{ std::cos(angle), std::sin(angle), 0 } * ring.Radius, { 1, 1, 1 },
					{ 0, 0, std::remainder(angle + HalfTurn, 2.0f * HalfTurn) }), { .9f - shade, .62f, .45f + shade, 1 }, paint);
				// The hand hangs, so what it holds points forward.
				scene.Model(name + "-sword", sword, Pose({ 0, 0, -.09f }, { 1, 1, 1 }, { HalfTurn / 2, 0, 0 }), { 1, 1, 1, 1 }, paint);
				scene.Physics(name + "-sword", Blade());
				scene.Attach(name + "-sword", name, "Hand.R");
				scene.Model(name + "-shield", shield, Pose({ 0, -.12f, -.09f }), { 1, 1, 1, 1 }, paint);
				scene.Attach(name + "-shield", name, "Hand.L");
				scene.Character(name, CastGraph, mover, character, name + "-sword");
			}
		}
	}

	// Decision 1's scene: 50 characters of 150 joints and 30,000 vertices near the camera, in daylight between pillars.
	SceneFile CreateCast(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		scene.UseSequentialIds();
		const auto paint = Material(true);
		constexpr Vec4 stone{ .5f, .47f, .42f, 1 };
		ECS::ColliderComponent box;
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.1f }, { 60, 60, .2f }), { .4f, .42f, .36f, 1 }, paint);
		scene.Physics("ground", box);
		scene.Mesh("wall", Cube, Pose({ 0, 9.0f, 2.0f }, { 22, .5f, 4 }), stone, paint);
		scene.Physics("wall", box);
		for (int index = 0; index < 6; ++index)
		{
			const auto name = "pillar-" + std::to_string(index);
			scene.Mesh(name, Cube, Pose({ index % 2 ? 7.5f : -7.5f, static_cast<float>(index / 2) * 5.0f - 3.0f, 2.0f }, { .8f, .8f, 4 }), stone, paint);
			scene.Physics(name, box);
		}
		AddCast(scene, contentRoot, {});
		ECS::CameraComponent lens;
		lens.FarPlane = 200.0f;
		scene.Camera("main", Pose({ 0, -9.0f, 3.2f }, { 1, 1, 1 }, { -.28f, 0, 0 }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// What graphs cost a crowd: 5,000 Knights that all play the Knight's graph, moved by the crowd backend and seen
	// from above. They stand, walk, run, dodge and swing, each circle at another time. Without graphs, for comparison,
	// they stand and play one clip.
	SceneFile CreateGraphCrowd(const std::filesystem::path& contentRoot, bool graphs)
	{
		constexpr std::uint32_t units = 5000;
		constexpr float spacing = 1.5f;
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		scene.UseSequentialIds();
		ECS::ColliderComponent box;
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.1f }, { 260, 200, .2f }), { .45f, .5f, .38f, 1 }, Material(true));
		scene.Physics("ground", box);
		const auto knight = ReadModel(contentRoot / "Meshes/KayKit/Knight.glb");
		const auto walk = SampleSceneBuilder::FindClip(contentRoot / "Meshes/KayKit/Rig_Medium_MovementBasic.glb", "Walking_A");
		auto mover = Samples::BattleMover({}, 0);
		// Fast enough to run.
		mover.MaxSpeed = 4.0f;
		std::uint32_t number = 0;
		for (int circle = 2; number < units; ++circle)
		{
			const float radius = static_cast<float>(circle) * spacing;
			const auto places = std::min(static_cast<std::uint32_t>(2.0f * HalfTurn * radius / spacing), units - number);
			for (std::uint32_t place = 0; place < places; ++place)
			{
				const float angle = 2.0f * HalfTurn * static_cast<float>(place) / static_cast<float>(places);
				const auto name = "unit-" + std::to_string(number++);
				Samples::CharacterComponent character;
				character.Radius = radius;
				character.Clock = std::fmod(radius, 14.0f);
				scene.MergedModel(name, knight, Pose(Vec3{ std::cos(angle), std::sin(angle), 0 } * radius, { 1, 1, 1 },
					{ 0, 0, std::remainder(angle + HalfTurn, 2.0f * HalfTurn) }), { .68f, .8f, 1.0f, 1 }, Material(true));
				if (graphs)
					scene.Character(name, KnightGraph, mover, character, {}, false);
				else
					scene.Play(name, walk, radius);
			}
		}
		ECS::CameraComponent lens;
		lens.FarPlane = 400.0f;
		scene.Camera("main", Pose({ 0, -85.0f, 62.5f }, { 1, 1, 1 }, { -.69f, 0, 0 }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// The GI test room (docs/GlobalIlluminationDesign.md, G8, exit checklist item 3): two closed rooms in the midday sun
	// sharing a 0.25 m wall, with every wall and the roof 0.25 m thick. The west room's only light is a deep orange lamp
	// half a metre from the shared wall. The east room, where the camera stands, is lit only by a glowing green panel
	// (Materials/Glow.ravenmaterial). With the panel's emissive-luminance set to 0, the east room must look black in
	// the indirect light view: any light left there came through a wall or the roof.
	SceneFile CreateTestRoom()
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto paint = Material(true);
		constexpr Vec4 white{ .8f, .8f, .8f, 1 };
		constexpr float thick = .25f, height = 3.0f;
		// Each room is 5 m by 6 m inside and 3 m high; the shared wall stands at x = 0, where a probe plane lies.
		constexpr float inner = 5.0f + thick / 2, outer = inner + thick / 2, side = 3.0f + thick / 2;
		scene.Mesh("ground", Cube, Pose({ 0, 0, -thick / 2 }, { 40, 40, thick }), white, paint);
		scene.Mesh("wall-shared", Cube, Pose({ 0, 0, height / 2 }, { thick, 6, height }), white, paint);
		scene.Mesh("wall-west", Cube, Pose({ -inner - thick / 2, 0, height / 2 }, { thick, 2 * side + thick, height }), white, paint);
		scene.Mesh("wall-east", Cube, Pose({ inner + thick / 2, 0, height / 2 }, { thick, 2 * side + thick, height }), white, paint);
		scene.Mesh("wall-south", Cube, Pose({ 0, -side, height / 2 }, { 2 * outer, thick, height }), white, paint);
		scene.Mesh("wall-north", Cube, Pose({ 0, side, height / 2 }, { 2 * outer, thick, height }), white, paint);
		scene.Mesh("roof", Cube, Pose({ 0, 0, height + thick / 2 }, { 2 * outer, 2 * side + thick, thick }), white, paint);
		ECS::LocalLightComponent lamp;
		lamp.Shape = ECS::LocalLightShape::Sphere;
		lamp.Radius = .1f;
		lamp.Lumens = 1500.0f;
		lamp.Temperature = 1000.0f;
		lamp.Range = 8.0f;
		lamp.CastShadows = true;
		scene.Light("west-lamp", Pose({ -thick / 2 - .5f, 0, 1.5f }), lamp);
		scene.Mesh("east-panel", Cube, Pose({ 2.6f, 3.0f - .01f, 1.5f }, { 1.2f, .02f, 1.2f }), { 1, 1, 1, 1 },
			FileMaterial(GlowMaterial), ECS::MeshShadows::Off);
		ECS::CameraComponent lens;
		lens.FarPlane = 60.0f;
		// A brightly lit interior (docs/LightingGuide.md): the panel's light, bounced between white walls, stays below white,
		// and light from outside shows once it reaches about a thousandth of the sky's.
		lens.ExposureEv100 = 7.0f;
		// From the east room's south-east corner toward the shared wall and the panel.
		scene.Camera("main", Pose({ 4.6f, -2.5f, 1.6f }, { 1, 1, 1 }, { -.10f, 0, .80f }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// The Battle scene (docs/CrowdsDesign.md, CR0): two armies of Knights facing each other, 5,000 units, in daylight. It
	// is measured from two cameras, one scene each: `high` sees the whole battle, `close` stands at the end of the front
	// line. The armies fight (CR7), and reinforcements walk in around the stones behind them. Generated into benchmark reports and never
	// tracked in Content; scripts/Benchmark3D.py repeats the IDs. The IDs are file format: never change one.
	struct BattleView
	{
		std::string_view Name;
		const char* Id;
		Vec3 Position;
		Vec3 Rotation;
	};
	const BattleView BattleViews[]
	{
		{ "high", "b1d5a0a4-6b0e-4c52-9a3f-5b7e0c2f41d8", { 0, -85.0f, 62.5f }, { -.69f, 0, 0 } },
		{ "close", "e7c94f1b-28d6-4f7a-8e05-91a3d6b8c270", { 0, -41.0f, 2.2f }, { -.06f, 0, 0 } },
		// For looking, not measured: the front line from where crowd units are largest on screen (CR3).
		{ "middle", "5d0f3a92-c81e-4b67-9d24-7a6be1f0c935", { 0, -47.0f, 4.6f }, { -.24f, 0, 0 } },
	};

	const BattleView& FindBattleView(std::string_view name)
	{
		for (const auto& view : BattleViews)
			if (view.Name == name)
				return view;
		throw std::invalid_argument("The battle view must be high, close or middle");
	}

	// Frozen, the units stand in their bind pose without skeletons, which measures drawing alone (CR2's gate). They stay out of
	// GI's voxel copy as animated units do (StaticMeshComponent::Bounce), so its light is the battle's: still meshes are kept,
	// and 5,000 of them, coarse blocks in the copy, left blotches in the ground's bounce light (docs/CrowdsDesign.md, section 8).
	// Wide, the armies are twice as wide: 10,000 units, which is recorded and has no budget (CR9).
	// With the cast, decision 1's 50 characters walk in front of the cameras near the fight (docs/CharactersDesign.md, CH6); the
	// units whose place they take stay out.
	// A model held on a joint of `unit`, merged into one mesh on one entity: the fewest entities for thousands of units, and
	// one the battle's reinforcements copy with the unit's other meshes.
	void Hold(SampleSceneBuilder& scene, const std::string& name, const std::string& unit, const ModelDescription& model,
		const ECS::TransformComponent& place, const char* joint)
	{
		if (model.Merged.size() != 1)
			throw std::runtime_error(name + ": a held model must merge into one mesh");
		auto material = Material(true);
		material.Material.Id = model.Merged.front().Material;
		scene.Mesh(name, model.Merged.front().Mesh, place, { 1, 1, 1, 1 }, material);
		scene.Attach(name, unit, joint);
	}

	SceneFile CreateBattle(const std::filesystem::path& contentRoot, BattleView view, bool frozen, bool wide, bool cast)
	{
		// Each army is 50 ranks deep and 50 files wide, in meters.
		constexpr std::uint32_t ranks = 50;
		const std::uint32_t files = wide ? 100 : 50;
		constexpr float halfGap = 1.5f;
		// How far a unit stands from its exact place, so the ranks do not line up like a grid.
		constexpr float disorder = .1f;
		// Start times spread over a second, so no two neighbours are in step.
		constexpr float startSpread = 1.0f;
		// A company is a block of this many units a side, 100 in all.
		constexpr std::uint32_t companySide = 10;
		constexpr Vec3 castMiddle{ 0, -31.0f, 0 };
		constexpr float castRoom = 7.0f;

		const auto folder = contentRoot / "Meshes/KayKit";
		// glTF throughout: the sword's clips come only in glTF, whose root joint lies a quarter turn from the FBX files'.
		const auto knight = ReadModel(folder / "Knight.glb");
		const auto material = ModelMaterial(folder / "Knight.glb");
		const auto sword = ReadModel(folder / "sword_1handed.gltf");
		const auto shield = ReadModel(folder / "shield_badge.gltf");
		Samples::BattleComponent battle;
		const float spacing = battle.Spacing;
		const auto moving = folder / "Rig_Medium_MovementBasic.glb", general = folder / "Rig_Medium_General.glb";
		const auto find = [](auto& refs, const std::filesystem::path& file, std::initializer_list<const char*> names, std::size_t first)
		{
			for (const auto* name : names)
				refs.at(first++).Id = SampleSceneBuilder::FindClip(file, name);
		};
		find(battle.Walks, moving, { "Walking_A", "Walking_B" }, 0);
		find(battle.Runs, moving, { "Running_A", "Running_B" }, 0);
		find(battle.Idles, general, { "Idle_A", "Idle_B" }, 0);
		find(battle.Hits, general, { "Hit_A", "Hit_B" }, 0);
		find(battle.Deaths, general, { "Death_A", "Death_B" }, 0);
		// The Characters scene's swing and its moment, the blade right in front (Content/Animation/Knight.ravenanim).
		battle.Attack.Id = SampleSceneBuilder::FindClip(folder / "Rig_Medium_CombatMelee.glb", "Melee_1H_Attack_Slice_Diagonal");
		battle.BlowAt = .35f;
		battle.RearWidth = static_cast<float>(files) * spacing;
		if (wide)
			// Back by what the armies gained, and high enough to see them whole.
			view.Position = view.Position.Z > 10.0f ? Vec3{ 0, -127.5f, 90.0f } : view.Position - Vec3{ 0, 37.5f, 0 };
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		// Sequential IDs make the file the same on every run.
		scene.UseSequentialIds();
		scene.Mesh("ground", Cube, Pose({ 0, 0, -.1f }, { 260, 200, .2f }), { .45f, .5f, .38f, 1 }, Material(true));
		if (!frozen)
		{
			ECS::ColliderComponent box;
			box.Size = { .5f, .5f, .5f };
			scene.Physics("ground", box);
			// Stones behind each army, which its reinforcements walk around.
			for (const float side : { -1.0f, 1.0f })
				for (int row = wide ? -2 : -1; row <= (wide ? 2 : 1); ++row)
				{
					const float y = static_cast<float>(row) * 26.0f;
					const auto stone = (side < 0.0f ? "stone-west-" : "stone-east-") + std::to_string(row);
					scene.Mesh(stone, Cube, Pose({ side * 90.0f, y, 1.0f }, { 4.0f, 14.0f, 2.0f }), { .5f, .48f, .45f, 1 }, Material(true));
					scene.Physics(stone, box);
				}
			// The cameras near the fight stand on a rock, which it goes around.
			if (view.Position.Z < 10.0f)
			{
				scene.Mesh("rock", Cube, Pose({ view.Position.X, view.Position.Y, .5f }, { 3, 3, 1 }), { .5f, .48f, .45f, 1 }, Material(true));
				scene.Physics("rock", box);
			}
		}
		SceneRandom random(20251225);
		for (std::uint32_t index = 0; index < 2 * ranks * files; ++index)
		{
			// The west army faces east (+X), the east army west; a model faces -Y unturned.
			const bool west = index < ranks * files;
			const float side = west ? -1.0f : 1.0f;
			const auto rank = index % (ranks * files) / files, file = index % files;
			const float x = side * (halfGap + static_cast<float>(rank) * spacing) + random.Next(-disorder, disorder);
			const float y = (static_cast<float>(file) - .5f * static_cast<float>(files - 1)) * spacing + random.Next(-disorder, disorder);
			if (cast && std::hypot(x - castMiddle.X, y - castMiddle.Y) < castRoom)
				continue;
			const auto name = (west ? "west-" : "east-") + std::to_string(index % (ranks * files));
			scene.MergedModel(name, knight, Pose({ x, y, 0 }, { 1, 1, 1 }, { 0, 0, -side * HalfTurn / 2 }),
				west ? Vec4{ 1.0f, .72f, .68f, 1 } : Vec4{ .68f, .8f, 1.0f, 1 }, material, !frozen,
				frozen ? ECS::MeshBounce::Off : ECS::MeshBounce::Auto);
			const float start = random.Next(0.0f, startSpread);
			if (frozen)
				continue;
			scene.Play(name, battle.Walks[index % battle.Walks.size()].Id, start);
			Hold(scene, name + "-sword", name, sword, Pose({}), KnightSwordJoint);
			Hold(scene, name + "-shield", name, shield, KnightShieldPlace(), KnightShieldJoint);
			Samples::BattleUnitComponent unit;
			unit.Army = west ? 0 : 1;
			unit.Company = static_cast<std::uint16_t>(rank / companySide * (files / companySide) + file / companySide);
			// Rank 0 is the front, toward the enemy; files count from the company's left, which is +Y facing east.
			const auto companyFile = west ? companySide - 1 - file % companySide : file % companySide;
			unit.Place = static_cast<std::uint16_t>(rank % companySide * companySide + companyFile);
			unit.Wide = static_cast<std::uint16_t>(companySide);
			unit.FacingX = -side;
			unit.FacingY = 0.0f;
			// Neighbouring seeds would start neighbours alike.
			unit.Random = (index + 1) * 2654435761u;
			unit.Health = battle.Health;
			// Through the enemy, each company in its shape, 50 metres on from where its front rank starts.
			const float frontX = side * (halfGap + static_cast<float>(rank / companySide * companySide) * spacing);
			const float middleY = (static_cast<float>(file / companySide * companySide) + .5f * static_cast<float>(companySide - 1) -
				.5f * static_cast<float>(files - 1)) * spacing;
			ECS::MoverGoalComponent goal;
			goal.Goal = { frontX - side * 50.0f, middleY, 0 };
			goal.Offset = Samples::PlaceInCompany(battle, unit);
			goal.KeepsApart = true;
			scene.BattleUnit(name, unit, Samples::BattleMover(battle, unit.Army), goal);
		}
		if (!frozen)
			scene.Battle("battle", battle);
		if (cast)
			AddCast(scene, contentRoot, castMiddle);
		ECS::CameraComponent lens;
		lens.FarPlane = 400.0f;
		scene.Camera("main", Pose(view.Position, { 1, 1, 1 }, view.Rotation), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// Materials: three glTF test models on a stone floor in daylight, the reference for physically based
	// materials (metals and dielectrics over the whole roughness range, leather, glass, fabric).
	SceneFile CreateMaterialsScene(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto paint = Material(true);
		scene.Mesh("floor", Cube, Pose({ 0, 1, -.15f }, { 12, 8, .3f }), { 1, 1, 1, 1 }, FileMaterial(HallFloorMaterial));
		// Each model turned half round, so its front faces the camera: glTF fronts face -Y (Blender's, docs/CoordinateSystem.md).
		scene.Model("spheres", KhronosModel(contentRoot, "MetalRoughSpheres/MetalRoughSpheres.glb"),
			Pose({ -2.4f, 1.2f, .45f }, { .3f, .3f, .3f }, { 0, 0, HalfTurn }), { 1, 1, 1, 1 }, paint);
		scene.Model("helmet", KhronosModel(contentRoot, "FlightHelmet/FlightHelmet.gltf"),
			Pose({ .4f, 0, 0 }, { 1.6f, 1.6f, 1.6f }, { 0, 0, HalfTurn }), { 1, 1, 1, 1 }, paint);
		scene.Model("car", KhronosModel(contentRoot, "ToyCar/ToyCar.glb"), Pose({ 2.5f, -.4f, 0 }, { 20, 20, 20 }, { 0, 0, HalfTurn }),
			{ 1, 1, 1, 1 }, paint);
		ECS::CameraComponent lens;
		lens.FarPlane = 60.0f;
		scene.Camera("main", Pose({ 0, -3.6f, 1.15f }, { 1, 1, 1 }, { -.1f, 0, 0 }), lens, {});
		auto sun = Daylight({ .5f, .6f, -.62f });
		// A partly cloudy midday photograph (Content/Skies), the reference sky for materials.
		sun.Sky.Id = MiddaySky;
		scene.Lighting("sun", sun);
		return scene.Finish();
	}

	// Sponza: the classic atrium, the reference for sunlight, shadows and bounced light in an interior.
	SceneFile CreateSponza(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		// Turned half round, so the camera below looks down the atrium as it did before glTF kept Blender's axes.
		scene.Model("sponza", KhronosModel(contentRoot, "Sponza/Sponza.gltf"), Pose({ 0, 0, 0 }, { 1, 1, 1 }, { 0, 0, HalfTurn }),
			{ 1, 1, 1, 1 }, Material(true));
		ECS::CameraComponent lens;
		lens.FarPlane = 80.0f;
		lens.ExposureEv100 = 14.0f;
		// Sunlit stone and shaded arcades: the camera adapts like an eye (docs/VisualQualityDesign.md, V5).
		lens.ExposureMode = ECS::CameraExposureMode::Automatic;
		// Down the atrium's length.
		scene.Camera("main", Pose({ 9.5f, -.6f, 1.8f }, { 1, 1, 1 }, { .05f, 0, std::numbers::pi_v<float> / 2 }), lens, {});
		scene.Lighting("sun", Daylight({ .25f, .35f, -.9f }));
		return scene.Finish();
	}

	SceneFile CreateCollection()
	{
		SampleSceneBuilder scene;
		const auto structure = Material(true);
		const auto marker = Material(false);
		scene.Mesh("floor", Cube, Pose({ 0, 12, -.2f }, { 8, 16, .2f }), { .27f, .31f, .38f, 1 }, structure);
		scene.Mesh("exit-post-left", Cube, Pose({ -1.45f, 17, 1.55f }, { .24f, .24f, 3.1f }), { .2f, .55f, .7f, 1 }, structure);
		scene.Mesh("exit-post-right", Cube, Pose({ 1.45f, 17, 1.55f }, { .24f, .24f, 3.1f }), { .2f, .55f, .7f, 1 }, structure);
		scene.Mesh("exit-header", Cube, Pose({ 0, 17, 3.05f }, { 3.15f, .24f, .24f }), { .2f, .55f, .7f, 1 }, structure);
		constexpr Vec4 gold{ 1, .67f, .12f, 1 };
		constexpr Vec3 pickupSize{ .8f, .8f, .8f };
		scene.Mesh("pickup-left", Sphere, Pose({ -1.6f, 12, 1.6f }, pickupSize), gold, marker);
		scene.Mesh("pickup-center", Sphere, Pose({ 0, 12, .85f }, pickupSize), gold, marker);
		scene.Mesh("pickup-right", Sphere, Pose({ 1.6f, 12, 1.6f }, pickupSize), gold, marker);
		scene.Mesh("exit", Sphere, Pose({ 0, 17, 1.6f }), { .1f, .85f, 1, 1 }, marker);
		scene.Camera("main", Pose({ 0, 6, 1.6f }), {}, { 0, 12, 1 });
		scene.Lighting("sun", {});
		scene.WinSound(Win);
		scene.Goal("exit", {}, 1.35f);
		for (const auto* pickup : { "pickup-left", "pickup-center", "pickup-right" })
			scene.Pickup(pickup);
		return scene.Finish();
	}
}

namespace
{
	// A scene written to <Content>/Levels/<name> finds its content two folders up.
	std::filesystem::path ContentRootOf(const char* output)
	{
		return std::filesystem::absolute(output).parent_path().parent_path();
	}

	// The tool-made scenes and the ID each carries in its header (docs/RenderingContentDesign.md, B0 contract 9); the IDs
	// are file format: never change one. The showcase IDs are repeated in scripts/Benchmark3D.py.
	struct SceneCommand
	{
		std::string_view Name;
		const char* Id;
		SceneFile (*Create)(const std::filesystem::path& contentRoot);
		const char* Note = "";
	};
	const SceneCommand SceneCommands[]
	{
		{ "create-puzzle", "7e6879b6-0ceb-4327-95a6-354cc4cc0863", [](const std::filesystem::path&) { return CreatePuzzle(); } },
		{ "create-collection", "72c6c544-fcf5-44fd-8e87-09e507df67d8",
			[](const std::filesystem::path&) { return CreateCollection(); } },
		{ "create-physics", "e28e2f44-752b-4474-9ce4-0677d5177af2", CreatePhysics },
		{ "create-characters", "a4d1c3be-57f2-4b0e-8c69-2f9e01b7d35a", CreateCharacters },
		{ "create-cast", "9b7e2f54-3c08-4d6a-b1f7-50e8c4a2d913", CreateCast, "   (needs create-cast-model)" },
		{ "create-graph-crowd", "27c5d9e1-84fa-4b32-9e60-d3a1f7b80c46",
			[](const std::filesystem::path& contentRoot) { return CreateGraphCrowd(contentRoot, true); } },
		{ "create-clip-crowd", "e1b86f02-5d7a-4c93-a4f8-6c09d2e7315b",
			[](const std::filesystem::path& contentRoot) { return CreateGraphCrowd(contentRoot, false); } },
		{ "create-overlook", "4a40e415-d516-4327-b91a-e9929d85f293", [](const std::filesystem::path&) { return CreateOverlook(); } },
		{ "create-hall", "3c98e81c-66cb-472d-96a2-cf97d1bf1e36", [](const std::filesystem::path&) { return CreateHall(); } },
		{ "create-test-room", "e86cdb2f-93c2-45f0-ad91-dc280b57c9d4", [](const std::filesystem::path&) { return CreateTestRoom(); } },
		{ "create-materials", "0f9134f7-ed21-4273-9366-bf969afe65ab", CreateMaterialsScene, "   (needs scripts/FetchTestModels.py)" },
		{ "create-sponza", "4c850e8c-2913-4bf5-a585-787b5aa8858f", CreateSponza, "   (needs scripts/FetchTestModels.py)" },
	};

	std::string Usage()
	{
		std::string text = "Usage: SamplesTool <command> <output> [arguments]\n";
		for (const auto& command : SceneCommands)
			text += "  " + std::string(command.Name) + " <output.ravenscene>" + command.Note + "\n";
		text += "  create-benchmark <output.ravenscene> <mesh-count> [scattered|contiguous|all] [wall|field] [lights] [shadowed]\n"
			"      mesh counts: " + BenchmarkCounts() + "; lights only with the field layout\n"
			"  create-sprite-benchmark <output.ravenscene> <sprite-count>   (0 or 10000)\n"
			"  create-battle <output.ravenscene> <high|close|middle> [frozen] [wide] [cast]\n"
			"  create-pose-sheet <output.ravenscene> <page>\n"
			"  create-cart-model <output.fbx>\n"
			"  create-walker-model <output.fbx|output.gltf>\n"
			"  create-cast-model <output.gltf>\n"
			"  create-cast-graph <output.ravenanim>   (needs create-cast-model)";
		return text;
	}

	void SaveScene(SceneFile file, const char* id, const char* path)
	{
		file.Id = AssetId::Parse(id);
		file.Save(path);
		std::cout << "Saved scene " << path << '\n';
	}

	void Run(std::span<char* const> arguments)
	{
		const std::string_view command = arguments.size() > 1 ? arguments[1] : "";
		for (const auto& scene : SceneCommands)
			if (command == scene.Name && arguments.size() == 3)
				return SaveScene(scene.Create(ContentRootOf(arguments[2])), scene.Id, arguments[2]);
		if (command == "create-benchmark" && arguments.size() >= 4 && arguments.size() <= 8)
		{
			const auto options = ParseBenchmarkOptions(arguments.subspan(3));
			return SaveScene(CreateBenchmark(options), options.Size->Id, arguments[2]);
		}
		if (command == "create-sprite-benchmark" && arguments.size() == 4)
		{
			const auto& size = FindSpriteBenchmarkSize(ParseCount(arguments[3], "The sprite count",
				std::numeric_limits<std::uint32_t>::max()));
			return SaveScene(CreateSpriteBenchmark(size), size.Id, arguments[2]);
		}
		if (command == "create-pose-sheet" && arguments.size() == 4)
			return SaveScene(CreatePoseSheet(ContentRootOf(arguments[2]), ParseCount(arguments[3], "The page", 99)),
				"b7f3c2d8-19a4-4e65-8d70-c5e2a91b64f3", arguments[2]);
		if (command == "create-battle" && arguments.size() >= 4 && std::ranges::all_of(arguments.subspan(4),
			[](std::string_view option) { return option == "frozen" || option == "wide" || option == "cast"; }))
		{
			const auto& view = FindBattleView(arguments[3]);
			const auto has = [&](std::string_view option) { return std::ranges::contains(arguments.subspan(4), option); };
			return SaveScene(CreateBattle(ContentRootOf(arguments[2]), view, has("frozen"), has("wide"), has("cast")), view.Id, arguments[2]);
		}
		if (command == "create-cart-model" && arguments.size() == 3)
		{
			// Then `RavenSceneTool <Content> import-model Meshes/Cart.fbx` writes its sidecar and part table.
			const auto text = Samples::CreateCartModel();
			Files::WriteAtomic(arguments[2], std::as_bytes(std::span(text.data(), text.size())));
			std::cout << "Saved model " << arguments[2] << '\n';
			return;
		}
		if (command == "create-walker-model" && arguments.size() == 3)
		{
			// Then `RavenSceneTool <Content> import-model Meshes/Walker.fbx` (and .gltf) writes its sidecar.
			const std::filesystem::path output = arguments[2];
			const auto text = output.extension() == ".gltf" ? Samples::CreateWalkerGltf() : Samples::CreateWalkerFbx();
			Files::WriteAtomic(output, std::as_bytes(std::span(text.data(), text.size())));
			std::cout << "Saved model " << arguments[2] << '\n';
			return;
		}
		if ((command == "create-cast-model" || command == "create-cast-graph") && arguments.size() == 3)
		{
			// Between the two, `RavenSceneTool <Content> import-model Meshes/Cast.gltf` writes the sidecar the graph reads.
			const auto text = command == "create-cast-model" ? Samples::CreateCastGltf() : CreateCastGraph(ContentRootOf(arguments[2]));
			Files::WriteAtomic(arguments[2], std::as_bytes(std::span(text.data(), text.size())));
			std::cout << "Saved " << arguments[2] << '\n';
			return;
		}
		throw std::invalid_argument(Usage());
	}
}

int main(int argc, char** argv)
{
	try
	{
		Run(std::span<char* const>(argv, static_cast<std::size_t>(argc)));
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
