#include "SampleSceneBuilder.hpp"

#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/Components/SpriteComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Core/PathText.hpp"

#include <algorithm>
#include <stdexcept>

namespace Samples
{
	using namespace Raven;

	SampleSceneBuilder::SampleSceneBuilder()
		: m_Scene(m_Registry)
	{
		m_Registry.Register<SwitchComponent>();
		m_Registry.Register<RotatorComponent>();
		m_Registry.Register<DoorComponent>();
		m_Registry.Register<GoalComponent>();
		m_Registry.Register<PickupComponent>();
		m_Registry.Register<AttemptComponent>();
		m_Registry.Register<OrbitCameraComponent>();
		m_Registry.Register<ControlledMeshComponent>();
		m_Registry.Register<BeaconComponent>();
		m_Registry.Register<DemoComponent>();
		m_Registry.Register<OrderToggleComponent>();
		m_Registry.Register<PatrolComponent>();
		m_Registry.Register<FogOfWarComponent>();
		m_Registry.Register<VisionComponent>();
	}

	ECS::Entity SampleSceneBuilder::Create(const std::string& name)
	{
		if (m_NextId == 0)
			return m_Scene.CreateEntity(name);
		return m_Scene.CreateEntity(name, ECS::EntityRef{ m_NextId++ });
	}

	ECS::Entity SampleSceneBuilder::Find(const std::string& name) const
	{
		const auto entity = m_Scene.FindEntity(name);
		if (entity.IsNull())
			throw std::invalid_argument("Unknown scene entity '" + name + "'");
		return entity;
	}

	ECS::EntityRef SampleSceneBuilder::Ref(const std::string& name) const
	{
		return name.empty() ? ECS::EntityRef{} : m_Scene.GetRef(Find(name));
	}

	void SampleSceneBuilder::Group(const std::string& name, const ECS::TransformComponent& transform)
	{
		m_Registry.Add(Create(name), transform);
	}

	void SampleSceneBuilder::Sprite(const std::string& name, const ECS::TransformComponent& transform,
		const ECS::SpriteComponent& sprite)
	{
		const auto entity = Create(name);
		m_Registry.Add(entity, transform);
		m_Registry.Add(entity, sprite);
	}

	void SampleSceneBuilder::Mesh(const std::string& name, AssetId mesh, const ECS::TransformComponent& transform,
		Vec4 tint, const ECS::MaterialComponent& material, ECS::MeshShadows shadows, ECS::MeshBounce bounce)
	{
		const auto entity = Create(name);
		ECS::StaticMeshComponent component;
		component.Mesh.Id = mesh;
		component.Tint = tint;
		component.Shadows = shadows;
		component.Bounce = bounce;
		m_Registry.Add(entity, transform);
		m_Registry.Add(entity, component);
		m_Registry.Add(entity, material);
	}

	void SampleSceneBuilder::Parent(const std::string& child, const std::string& parent)
	{
		m_Parents.emplace_back(child, parent);
	}

	void SampleSceneBuilder::Model(const std::string& name, const std::filesystem::path& file,
		const ECS::TransformComponent& transform, Vec4 tint, const ECS::MaterialComponent& material,
		const std::vector<std::pair<std::string, Vec4>>& tints)
	{
		Model(name, ReadModel(file), transform, tint, material, tints);
	}

	void SampleSceneBuilder::Model(const std::string& name, const ModelDescription& model,
		const ECS::TransformComponent& transform, Vec4 tint, const ECS::MaterialComponent& material,
		const std::vector<std::pair<std::string, Vec4>>& tints)
	{
		Group(name, transform);
		// A character's skeleton poses in the model's space, the group's (docs/SkeletalAnimationDesign.md, T1).
		if (model.Skeleton.IsValid())
		{
			ECS::AnimatorComponent animator;
			animator.Skeleton.Id = model.Skeleton;
			m_Registry.Add(Find(name), animator);
		}
		std::vector<std::string> names;
		for (const auto& node : model.Nodes)
		{
			names.push_back(name + "/" + node.Path);
			ECS::TransformComponent local;
			local.Position = node.Position;
			local.Rotation = node.Rotation;
			local.Scale = node.Scale;
			if (node.Part.IsValid())
			{
				auto partTint = tint;
				for (const auto& [partName, value] : tints)
					if (partName == node.Name)
						partTint = value;
				// A glTF part brings its own material file; FBX parts take the given material.
				auto partMaterial = material;
				if (node.Material.IsValid())
				{
					partMaterial.Material.Id = node.Material;
					partMaterial.Lit = true;
				}
				Mesh(names.back(), node.Part, local, partTint, partMaterial);
			}
			else
				Group(names.back(), local);
			Parent(names.back(), node.Parent < 0 ? name : names[static_cast<std::size_t>(node.Parent)]);
		}
	}

	void SampleSceneBuilder::MergedModel(const std::string& name, const ModelDescription& model,
		const ECS::TransformComponent& transform, Vec4 tint, const ECS::MaterialComponent& material, bool animated,
		ECS::MeshBounce bounce)
	{
		Group(name, transform);
		if (animated && model.Skeleton.IsValid())
		{
			ECS::AnimatorComponent animator;
			animator.Skeleton.Id = model.Skeleton;
			m_Registry.Add(Find(name), animator);
		}
		for (std::size_t index = 0; index < model.Merged.size(); ++index)
		{
			const auto& merged = model.Merged[index];
			auto own = material;
			if (merged.Material.IsValid())
			{
				own.Material.Id = merged.Material;
				own.Lit = true;
			}
			const auto child = name + "/" + std::to_string(index);
			Mesh(child, merged.Mesh, {}, tint, own, ECS::MeshShadows::On, bounce);
			Parent(child, name);
		}
	}

	AssetId SampleSceneBuilder::FindClip(const std::filesystem::path& file, const std::string& clip)
	{
		const auto model = ReadModel(file);
		const auto found = std::find_if(model.Clips.begin(), model.Clips.end(),
			[&](const ModelClipEntry& entry) { return entry.Name == clip; });
		if (found == model.Clips.end())
			throw std::runtime_error(GenericPathToUtf8(file) + " has no clip \"" + clip + "\"");
		return found->Id;
	}

	void SampleSceneBuilder::Play(const std::string& name, const std::filesystem::path& file, const std::string& clip)
	{
		Play(name, FindClip(file, clip));
	}

	void SampleSceneBuilder::Play(const std::string& name, AssetId clip, float time)
	{
		auto* animator = m_Registry.TryGet<ECS::AnimatorComponent>(Find(name));
		if (!animator)
			throw std::runtime_error(name + " has no skeleton to play a clip on");
		animator->Clip.Id = clip;
		animator->Time = time;
	}

	void SampleSceneBuilder::Hold(const std::string& name, AssetId clip, float time)
	{
		Play(name, clip, time);
		auto* animator = m_Registry.TryGet<ECS::AnimatorComponent>(Find(name));
		animator->Speed = 0.0f;
		animator->Hero = true;
	}

	void SampleSceneBuilder::Camera(const std::string& name, const ECS::TransformComponent& spawn,
		const ECS::CameraComponent& lens, Vec3 orbitTarget)
	{
		const auto entity = Create(name);
		OrbitCameraComponent orbit;
		orbit.Target = orbitTarget;
		orbit.HomePosition = spawn.Position;
		orbit.HomeRotation = spawn.Rotation;
		m_Registry.Add(entity, spawn);
		m_Registry.Add(entity, lens);
		m_Registry.Add(entity, ECS::ActiveCameraComponent{});
		m_Registry.Add(entity, orbit);
	}

	void SampleSceneBuilder::Lighting(const std::string& name, const ECS::LightingComponent& lighting)
	{
		m_Registry.Add(Create(name), lighting);
	}

	void SampleSceneBuilder::Fog(const std::string& name, const ECS::FogComponent& fog)
	{
		m_Registry.Add(Create(name), fog);
	}

	void SampleSceneBuilder::Light(const std::string& name, const ECS::TransformComponent& transform,
		const ECS::LocalLightComponent& light)
	{
		const auto entity = Create(name);
		m_Registry.Add(entity, transform);
		m_Registry.Add(entity, light);
	}

	void SampleSceneBuilder::Outline(const std::string& name, const ECS::OutlineComponent& outline)
	{
		m_Registry.Add(Find(name), outline);
	}

	void SampleSceneBuilder::Decal(const std::string& name, const ECS::TransformComponent& transform,
		const ECS::DecalComponent& decal)
	{
		const auto entity = Create(name);
		m_Registry.Add(entity, transform);
		m_Registry.Add(entity, decal);
	}

	void SampleSceneBuilder::FogOfWar(const std::string& name, const FogOfWarComponent& fog)
	{
		m_Registry.Add(Create(name), fog);
	}

	void SampleSceneBuilder::Vision(const std::string& name, float radius)
	{
		VisionComponent vision;
		vision.Radius = radius;
		m_Registry.Add(Find(name), vision);
	}

	void SampleSceneBuilder::Battle(const std::string& name, const BattleComponent& battle)
	{
		const auto entity = Create(name);
		m_Registry.Add(entity, battle);
		m_Registry.Add(entity, BattleSelectionComponent{});
		m_HasAttempt = false;
	}

	void SampleSceneBuilder::BattleUnit(const std::string& name, const BattleUnitComponent& unit, const ECS::MoverComponent& mover,
		const ECS::MoverGoalComponent& goal)
	{
		const auto entity = Find(name);
		m_Registry.Add(entity, mover);
		m_Registry.Add(entity, goal);
		m_Registry.Add(entity, unit);
	}

	void SampleSceneBuilder::ControlledMesh(const std::string& name)
	{
		const auto entity = Find(name);
		ControlledMeshComponent controlled;
		controlled.InitialRotation = m_Registry.TryGet<const ECS::TransformComponent>(entity)->Rotation;
		m_Registry.Add(entity, controlled);
	}

	void SampleSceneBuilder::Beacon(const std::string& name, float radius)
	{
		const auto entity = Find(name);
		BeaconComponent beacon;
		beacon.InitialRotation = m_Registry.TryGet<const ECS::TransformComponent>(entity)->Rotation;
		m_Registry.Add(entity, beacon);
		m_Beacon = name;
		m_BeaconRadius = radius;
	}

	void SampleSceneBuilder::WinSound(AssetRef<AudioAsset> sound)
	{
		m_WinSound = sound;
	}

	void SampleSceneBuilder::Switch(const std::string& name)
	{
		m_Registry.Add(Find(name), SwitchComponent{});
	}

	void SampleSceneBuilder::Rotator(const std::string& name, const std::string& switchName, Vec3 rotation, float duration)
	{
		const auto entity = Find(name);
		RotatorComponent rotor;
		rotor.Switch = Ref(switchName);
		rotor.BaseRotation = m_Registry.TryGet<const ECS::TransformComponent>(entity)->Rotation;
		rotor.Rotation = rotation;
		rotor.Duration = duration;
		m_Registry.Add(entity, rotor);
		m_AuthoredMotion = true;
	}

	void SampleSceneBuilder::Door(const std::string& name, const std::vector<std::string>& rotators, Vec3 openOffset,
		float duration)
	{
		const auto entity = Find(name);
		if (rotators.empty() || rotators.size() > 4)
			throw std::invalid_argument("A door needs one to four rotators");
		DoorComponent door;
		door.ClosedPosition = m_Registry.TryGet<const ECS::TransformComponent>(entity)->Position;
		door.OpenOffset = openOffset;
		door.Duration = duration;
		door.RequiredCount = static_cast<std::uint32_t>(rotators.size());
		for (std::size_t index = 0; index < rotators.size(); ++index)
			door.RequiredRotators[index] = Ref(rotators[index]);
		m_Registry.Add(entity, door);
		m_AuthoredMotion = true;
	}

	void SampleSceneBuilder::Goal(const std::string& name, const std::string& door, float radius)
	{
		GoalComponent goal;
		goal.Door = Ref(door);
		goal.Radius = radius;
		m_Registry.Add(Find(name), goal);
		m_HasGoal = true;
	}

	void SampleSceneBuilder::Pickup(const std::string& name)
	{
		m_Registry.Add(Find(name), PickupComponent{});
	}

	void SampleSceneBuilder::Physics(const std::string& name, const ECS::ColliderComponent& collider,
		std::optional<ECS::RigidBodyComponent> body)
	{
		const auto entity = Find(name);
		m_Registry.Add(entity, collider);
		if (body)
			m_Registry.Add(entity, *body);
	}

	void SampleSceneBuilder::Patrol(const std::string& name, const ECS::MoverComponent& mover,
		const PatrolComponent& patrol)
	{
		const auto entity = Find(name);
		m_Registry.Add(entity, mover);
		m_Registry.Add(entity, patrol);
	}

	void SampleSceneBuilder::Character(const std::string& name, AssetId graph, const ECS::MoverComponent& mover,
		const CharacterComponent& character, const std::string& sword, bool nearby)
	{
		const auto entity = Find(name);
		if (!m_Registry.Has<ECS::AnimatorComponent>(entity))
			throw std::runtime_error(name + " has no skeleton to play a graph on");
		ECS::AnimationGraphComponent plays;
		plays.Graph.Id = graph;
		m_Registry.Add(entity, plays);
		// Its upper body moves however small the window makes it.
		m_Registry.TryGet<ECS::AnimatorComponent>(entity)->Hero = nearby;
		m_Registry.Add(entity, mover);
		auto own = character;
		own.Sword = Ref(sword);
		m_Registry.Add(entity, own);
		m_HasAttempt = false;
	}

	void SampleSceneBuilder::Attach(const std::string& entity, const std::string& name, const std::string& joint)
	{
		ECS::JointAttachmentComponent attachment;
		if (!SetJoint(attachment, joint))
			throw std::runtime_error("The joint name \"" + joint + "\" is too long");
		m_Registry.Add(Find(entity), attachment);
		Parent(entity, name);
	}

	SceneFile SampleSceneBuilder::Finish()
	{
		for (const auto& [child, parent] : m_Parents)
			m_Scene.SetParent(Find(child), Find(parent));
		// Without authored goals, the beacon is the goal, spinning unless a rotator already drives it.
		if (!m_HasGoal && !m_Beacon.empty())
		{
			const auto beacon = Find(m_Beacon);
			GoalComponent goal;
			goal.Radius = m_BeaconRadius;
			m_Registry.Add(beacon, goal);
			if (!m_Registry.Has<RotatorComponent>(beacon))
			{
				RotatorComponent spin;
				spin.BaseRotation = m_Registry.TryGet<const BeaconComponent>(beacon)->InitialRotation;
				spin.Rotation = { 0, 0, -.455f };
				m_Registry.Add(beacon, spin);
			}
		}
		const auto state = Create("$attempt");
		if (m_HasAttempt)
			m_Registry.Add(state, AttemptComponent{});
		DemoComponent demo;
		demo.WinSound = m_WinSound;
		demo.OrbitAnimation = m_DemoExtras && !m_AuthoredMotion;
		m_Registry.Add(state, demo);
		if (!m_DemoExtras)
			return CaptureScene(m_Scene);

		// The transparency demo: two opaque and two overlapping transparent quads.
		const AssetRef<TextureAsset> grid{ GridTexture };
		const AssetRef<TextureAsset> alternate{ AlternateTexture };
		const auto quad = [&](const char* name, AssetRef<TextureAsset> texture, Vec3 position, Vec3 scale, Vec4 tint,
			ECS::SpriteBlendMode blend)
		{
			const auto entity = Create(name);
			ECS::TransformComponent transform;
			transform.Position = position;
			transform.Scale = scale;
			ECS::SpriteComponent sprite;
			sprite.Texture = texture;
			sprite.Tint = tint;
			sprite.BlendMode = blend;
			m_Registry.Add(entity, transform);
			m_Registry.Add(entity, sprite);
			return entity;
		};
		quad("$quad-grid", grid, { -2.0f, 0.5f, 0.6f }, { 1.6f, 1.0f, 1.6f }, { 1, 1, 1, 1 }, ECS::SpriteBlendMode::Opaque);
		quad("$quad-alternate", alternate, { 2.0f, 0.5f, 0.6f }, { 1.6f, 1.0f, 1.6f }, { 0.8f, 1.0f, 0.8f, 1.0f },
			ECS::SpriteBlendMode::Opaque);
		quad("$glass-red", grid, { -0.45f, -1.55f, 0.65f }, { 1.8f, 1.0f, 1.8f }, { 1.0f, 0.65f, 0.65f, 0.45f },
			ECS::SpriteBlendMode::Alpha);
		const auto blue = quad("$glass-blue", alternate, { 0.45f, -1.15f, 0.85f }, { 1.8f, 1.0f, 1.8f },
			{ 0.65f, 0.8f, 1.0f, 0.65f }, ECS::SpriteBlendMode::Alpha);
		m_Registry.Add(blue, OrderToggleComponent{});
		return CaptureScene(m_Scene);
	}
}
