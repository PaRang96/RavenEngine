// Generates the tool-made Samples scenes: Puzzle, Collection, Physics, the M8 showcase scenes and the benchmark grids.
//   SamplesTool create-puzzle <output.ravenscene>
//   SamplesTool create-collection <output.ravenscene>
//   SamplesTool create-benchmark <output.ravenscene> <mesh-count>
//   SamplesTool create-sprite-benchmark <output.ravenscene> <sprite-count>
//   SamplesTool create-physics <output.ravenscene>
//   SamplesTool create-overlook <output.ravenscene>
//   SamplesTool create-hall <output.ravenscene>
//   SamplesTool create-materials <output.ravenscene>   (needs scripts/FetchTestModels.py)
//   SamplesTool create-sponza <output.ravenscene>      (needs scripts/FetchTestModels.py)
//   SamplesTool create-cart-model <output.fbx>

#include "Raven/Core/PathText.hpp"
#include "CartModel.hpp"
#include "SampleSceneBuilder.hpp"

#include "Raven/Assets/Model.hpp"
#include "Raven/Core/Files.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <span>
#include <iostream>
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
	const AssetId Sphere = AssetId::Parse("79607ed4-7591-4672-b47b-7107b21ac4ac");
	const AssetRef<AudioAsset> Win{ AssetId::Parse("ef451c5a-02db-4d81-89a1-ec2ea98ed719") };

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
	const AssetId UvGrid = AssetId::Parse("7a590cee-ec82-4a27-927f-860e64619c19");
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

	SceneFile CreateBenchmark(std::uint32_t meshCount, Animation animation = Animation::Scattered,
		Layout layout = Layout::Wall, std::uint32_t lightCount = 0, std::uint32_t shadowedCount = 0)
	{
		std::uint32_t columns;
		switch (meshCount)
		{
		case 100: columns = 10; break;
		case 500: columns = 25; break;
		case 2000: columns = 50; break;
		case 4000: columns = 80; break;
		// Stress scenes (docs/GpuDrivenDesign.md, G6), generated locally and never tracked in Content.
		case 10000: columns = 125; break;
		case 50000: columns = 250; break;
		case 100000: columns = 400; break;
		default: throw std::invalid_argument("Benchmark mesh count must be 100, 500, 2000, 4000, 10000, 50000 or 100000");
		}
		const auto rows = meshCount / columns;
		constexpr float spacing = 1.55f;
		const auto centered = [](std::uint32_t index, std::uint32_t count)
		{
			return (static_cast<float>(index) - .5f * static_cast<float>(count - 1)) * spacing;
		};
		SampleSceneBuilder scene;
		if (animation == Animation::Contiguous)
			scene.UseSequentialIds();
		ECS::TransformComponent spawn = Pose({ 0, -79.0f, 0 });
		ECS::CameraComponent lens;
		if (meshCount > 4000)
		{
			// Keep the whole grid in view: the 4,000-mesh camera frames 80 x 50 meshes at 79 units.
			const float scale = std::max(static_cast<float>(columns) / 80.0f, static_cast<float>(rows) / 50.0f);
			spawn.Position.Y = -79.0f * scale;
			lens.FarPlane = 100.0f * scale;
		}
		const auto paint = Material(true);
		const auto textured = Material(true, UvGrid);
		const bool field = layout == Layout::Field;
		if (field)
		{
			// Above the near edge of the field, looking across it; shadows reach 150 m from the camera.
			const float halfDepth = .5f * spacing * static_cast<float>(rows);
			spawn = Pose({ 0, -halfDepth - 20.0f, 60.0f }, { 1, 1, 1 }, { -.6f, 0, 0 });
			lens.FarPlane = 600.0f;
			const float width = spacing * static_cast<float>(columns) + 20.0f;
			scene.Mesh("ground", Cube, Pose({ 0, 0, -.6f }, { width, 2.0f * halfDepth + 20.0f, .2f }),
				{ .45f, .5f, .38f, 1 }, Material(true));
		}
		// Point lights over the near part of the field, the budget of local lights in view (docs/VisualQualityDesign.md, V6),
		// placed by a fixed linear congruential sequence; the first shadowedCount cast shadows (V6b).
		std::uint32_t state = 4242u;
		const auto next = [&state](float low, float high)
		{
			state = state * 1664525u + 1013904223u;
			return low + (high - low) * static_cast<float>(state >> 8) / 16777216.0f;
		};
		for (std::uint32_t index = 0; index < lightCount; ++index)
		{
			ECS::LocalLightComponent light;
			light.Lumens = next(400.0f, 3000.0f);
			light.Temperature = next(1800.0f, 6500.0f);
			light.Range = next(4.0f, 10.0f);
			light.CastShadows = index < shadowedCount;
			const float near = -.5f * spacing * static_cast<float>(rows);
			scene.Light("benchmark-light-" + std::to_string(index),
				Pose({ next(-60.0f, 60.0f), next(near, near + 100.0f), next(1.0f, 4.0f) }), light);
		}
		for (std::uint32_t row = 0; row < rows; ++row)
			scene.Group("row-" + std::to_string(row), field ? Pose({ 0, centered(row, rows), 0 }) :
				Pose({ 0, 0, centered(row, rows) }));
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
		for (const auto index : order)
		{
			const auto row = index / columns, column = index % columns;
			const auto group = "row-" + std::to_string(row);
			const auto suffix = std::to_string(index);
			const bool animate = animated(index);
			const auto pivot = (animate ? "benchmark-rotor-" : "pivot-") + suffix;
			scene.Group(pivot, Pose({ centered(column, columns), 0, 0 }));
			scene.Parent(pivot, group);
			if (animate)
				scene.Rotator(pivot, {}, { 0, .65f, 0 }, 1);
			const auto mesh = "mesh-" + suffix;
			scene.Mesh(mesh, index % 2 == 0 ? Cube : Sphere, Pose({ .12f, 0, 0 }, { .68f, .68f, .68f }),
				index % 2 == 0 ? Vec4{ .9f, .55f, .18f, 1 } : Vec4{ .22f, .67f, .9f, 1 },
				index % 4 == 0 ? textured : paint);
			scene.Parent(mesh, pivot);
		}
		scene.Camera("main", spawn, lens, {});
		scene.Lighting("sun", {});
		return scene.Finish();
	}

	// The sprite budget scene (docs/RenderingContentDesign.md, B1 and the sprite budget): a 100 x 100
	// wall of quads facing the camera, alternating opaque and blended in a checkerboard so blended
	// sprites overlap opaque ones and each other's rows, with both sample textures. Zero sprites gives
	// the control scene: the same camera and light without the wall.
	SceneFile CreateSpriteBenchmark(std::uint32_t spriteCount)
	{
		if (spriteCount != 0 && spriteCount != 10000)
			throw std::invalid_argument("Sprite benchmark count must be 0 or 10000");
		constexpr std::uint32_t columns = 100;
		constexpr float spacing = .5f;
		const AssetRef<TextureAsset> grid{ AssetId::Parse("7a590cee-ec82-4a27-927f-860e64619c19") };
		const AssetRef<TextureAsset> alternate{ AssetId::Parse("a1552d51-3e07-483c-aabd-366e71785a34") };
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

	// Hall: a torch-lit hall at night opening through a doorway onto a courtyard, with pillars, tables,
	// barrels and crates. The torches are unlit markers until local lights exist (V6).
	SceneFile CreateHall()
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto paint = Material(true);
		const auto glow = Material(false);
		constexpr Vec4 white{ 1, 1, 1, 1 }, darkWood{ .7f, .62f, .55f, 1 };
		constexpr Vec4 flame{ 1.0f, .55f, .15f, 1 };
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
		SceneRandom random(1130u);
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
		// The courtyard beyond the doorway: a 30 m square with low walls, a well, braziers and trees.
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

	// Materials: three glTF test models on a stone floor in daylight, the reference for physically based
	// materials (metals and dielectrics over the whole roughness range, leather, glass, fabric).
	SceneFile CreateMaterialsScene(const std::filesystem::path& contentRoot)
	{
		SampleSceneBuilder scene;
		scene.OmitDemoExtras();
		const auto paint = Material(true);
		scene.Mesh("floor", Cube, Pose({ 0, 1, -.15f }, { 12, 8, .3f }), { 1, 1, 1, 1 }, FileMaterial(HallFloorMaterial));
		scene.Model("spheres", KhronosModel(contentRoot, "MetalRoughSpheres/MetalRoughSpheres.glb"),
			Pose({ -2.4f, 1.2f, .45f }, { .3f, .3f, .3f }), { 1, 1, 1, 1 }, paint);
		scene.Model("helmet", KhronosModel(contentRoot, "FlightHelmet/FlightHelmet.gltf"),
			Pose({ .4f, 0, 0 }, { 1.6f, 1.6f, 1.6f }), { 1, 1, 1, 1 }, paint);
		scene.Model("car", KhronosModel(contentRoot, "ToyCar/ToyCar.glb"), Pose({ 2.5f, -.4f, 0 }, { 20, 20, 20 }), { 1, 1, 1, 1 }, paint);
		ECS::CameraComponent lens;
		lens.FarPlane = 60.0f;
		scene.Camera("main", Pose({ 0, -3.6f, 1.15f }, { 1, 1, 1 }, { -.1f, 0, 0 }), lens, {});
		ECS::LightingComponent sun;
		sun.Direction = Normalize(Vec3{ .5f, .6f, -.62f });
		sun.SunIlluminance = 100000.0f;
		sun.SunTemperature = 5600.0f;
		sun.SkyLuminance = 8000.0f;
		sun.SkyTemperature = 9000.0f;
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
		scene.Model("sponza", KhronosModel(contentRoot, "Sponza/Sponza.gltf"), Pose({ 0, 0, 0 }), { 1, 1, 1, 1 }, Material(true));
		ECS::CameraComponent lens;
		lens.FarPlane = 80.0f;
		lens.ExposureEv100 = 14.0f;
		// Sunlit stone and shaded arcades: the camera adapts like an eye (docs/VisualQualityDesign.md, V5).
		lens.ExposureMode = ECS::CameraExposureMode::Automatic;
		// Down the atrium's length.
		scene.Camera("main", Pose({ 9.5f, -.6f, 1.8f }, { 1, 1, 1 }, { .05f, 0, std::numbers::pi_v<float> / 2 }), lens, {});
		ECS::LightingComponent sun;
		sun.Direction = Normalize(Vec3{ .25f, .35f, -.9f });
		sun.SunIlluminance = 100000.0f;
		sun.SunTemperature = 5600.0f;
		sun.SkyLuminance = 8000.0f;
		sun.SkyTemperature = 9000.0f;
		scene.Lighting("sun", sun);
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
	// The IDs generated scenes carry in their header (docs/RenderingContentDesign.md, B0 contract 9).
	// Stress and sprite scenes are generated into benchmark snapshots only; their IDs match
	// scripts/Benchmark-Windows3D.py.
	AssetId BenchmarkId(std::uint32_t count)
	{
		switch (count)
		{
		case 100: return AssetId::Parse("5f708ee7-8927-4b46-9434-20a5392eb2c4");
		case 500: return AssetId::Parse("675da478-1d28-4440-8d75-4bccd9942c31");
		case 2000: return AssetId::Parse("84d2e14b-30ba-4158-b3e4-dcfad32b35e0");
		case 4000: return AssetId::Parse("b61438cc-321d-41da-b9ec-1d17b34d7357");
		case 10000: return AssetId::Parse("3c5e1f0a-7d2b-4e61-9a84-1b0c6f2d9e31");
		case 50000: return AssetId::Parse("8a41d7c2-5b9e-4f03-b6d1-2e7f90c4a358");
		default: return AssetId::Parse("d29f6b14-0c83-4a7e-8f52-6b1e3a9d07c4");
		}
	}

	void SaveScene(SceneFile file, AssetId id, const char* path)
	{
		file.Id = id;
		file.Save(path);
	}
}

int main(int argc, char** argv)
{
	try
	{
		const std::string_view command = argc > 1 ? argv[1] : "";
		if (command == "create-puzzle" && argc == 3)
			SaveScene(CreatePuzzle(), AssetId::Parse("7e6879b6-0ceb-4327-95a6-354cc4cc0863"), argv[2]);
		else if (command == "create-collection" && argc == 3)
			SaveScene(CreateCollection(), AssetId::Parse("72c6c544-fcf5-44fd-8e87-09e507df67d8"), argv[2]);
		else if (command == "create-physics" && argc == 3)
			// The scene goes to <Content>/Levels, so its content root is two levels up.
			SaveScene(CreatePhysics(std::filesystem::absolute(argv[2]).parent_path().parent_path()),
				AssetId::Parse("e28e2f44-752b-4474-9ce4-0677d5177af2"), argv[2]);
		else if (command == "create-overlook" && argc == 3)
			SaveScene(CreateOverlook(), AssetId::Parse("4a40e415-d516-4327-b91a-e9929d85f293"), argv[2]);
		else if (command == "create-hall" && argc == 3)
			SaveScene(CreateHall(), AssetId::Parse("3c98e81c-66cb-472d-96a2-cf97d1bf1e36"), argv[2]);
		else if (command == "create-materials" && argc == 3)
			// The scene goes to <Content>/Levels, so its content root is two levels up.
			SaveScene(CreateMaterialsScene(std::filesystem::absolute(argv[2]).parent_path().parent_path()),
				AssetId::Parse("0f9134f7-ed21-4273-9366-bf969afe65ab"), argv[2]);
		else if (command == "create-sponza" && argc == 3)
			SaveScene(CreateSponza(std::filesystem::absolute(argv[2]).parent_path().parent_path()),
				AssetId::Parse("4c850e8c-2913-4bf5-a585-787b5aa8858f"), argv[2]);
		else if (command == "create-cart-model" && argc == 3)
		{
			// Then `RavenSceneTool <Content> import-model Meshes/Cart.fbx` writes its sidecar and part table.
			const auto text = Samples::CreateCartModel();
			Files::WriteAtomic(argv[2], std::as_bytes(std::span(text.data(), text.size())));
			std::cout << "Saved model " << argv[2] << '\n';
			return 0;
		}
		else if (command == "create-sprite-benchmark" && argc == 4)
		{
			std::uint32_t count = 0;
			const std::string_view value(argv[3]);
			if (std::from_chars(value.data(), value.data() + value.size(), count).ec != std::errc{})
				throw std::invalid_argument("Sprite count must be a number");
			SaveScene(CreateSpriteBenchmark(count), AssetId::Parse(count == 0 ? "c6f2a8d1-4e97-4b3c-8d05-7a1e9f3b6c42"
				: "5b0e9c3a-2f61-4d8e-a7c4-93e1d6f0b215"), argv[2]);
		}
		else if (command == "create-benchmark" && argc >= 4 && argc <= 8)
		{
			const std::string_view placement = argc >= 5 ? argv[4] : "scattered";
			const std::string_view arrangement = argc >= 6 ? argv[5] : "wall";
			std::uint32_t lights = 0;
			std::uint32_t shadowed = 0;
			for (int argument = 6; argument < argc; ++argument)
			{
				const std::string_view value(argv[argument]);
				auto& target = argument == 6 ? lights : shadowed;
				const auto parsed = std::from_chars(value.data(), value.data() + value.size(), target);
				if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || target > 4096)
					throw std::invalid_argument("Benchmark lights and shadowed lights must be 0 to 4096");
			}
			if (arrangement != "wall" && arrangement != "field")
				throw std::invalid_argument("Benchmark layout must be wall or field");
			Animation animation = Animation::Scattered;
			if (placement == "contiguous")
				animation = Animation::Contiguous;
			else if (placement == "all")
				animation = Animation::All;
			else if (placement != "scattered")
				throw std::invalid_argument("Benchmark animation must be scattered, contiguous or all");
			std::uint32_t count = 0;
			const std::string_view value(argv[3]);
			const auto result = std::from_chars(value.data(), value.data() + value.size(), count);
			if (result.ec != std::errc{} || result.ptr != value.data() + value.size())
				throw std::invalid_argument("Expected a benchmark mesh count");
			SaveScene(CreateBenchmark(count, animation, arrangement == "field" ? Layout::Field : Layout::Wall, lights,
				shadowed),
				BenchmarkId(count), argv[2]);
		}
		else
			throw std::invalid_argument("Usage: SamplesTool create-puzzle|create-collection|create-physics|create-overlook|create-hall|"
				"create-materials|create-sponza|"
				"create-cart-model <output> | "
				"create-benchmark <output> <mesh-count> [scattered|contiguous|all] [wall|field] [lights] [shadowed] | "
				"create-sprite-benchmark <output> <sprite-count>");
		std::cout << "Saved scene " << argv[2] << '\n';
		return 0;
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
