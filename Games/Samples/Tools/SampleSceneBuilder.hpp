#pragma once

#include "SampleComponents.hpp"

#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/Components/CameraComponent.hpp"
#include "Raven/Components/FogComponent.hpp"
#include "Raven/Components/JointAttachmentComponent.hpp"
#include "Raven/Components/LightingComponent.hpp"
#include "Raven/Components/LocalLightComponent.hpp"
#include "Raven/Components/MaterialComponent.hpp"
#include "Raven/Components/DecalComponent.hpp"
#include "Raven/Components/OutlineComponent.hpp"
#include "Raven/Components/PhysicsComponents.hpp"
#include "Raven/Components/SpriteComponent.hpp"
#include "Raven/Components/StaticMeshComponent.hpp"
#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Assets/Model.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Samples
{
	// The sample textures in Content/Textures: the UV grid and its alternate. Asset IDs are file format: never change one.
	inline const Raven::AssetId GridTexture = Raven::AssetId::Parse("7a590cee-ec82-4a27-927f-860e64619c19");
	inline const Raven::AssetId AlternateTexture = Raven::AssetId::Parse("a1552d51-3e07-483c-aabd-366e71785a34");

	// Authors a 3D sample scene as components (docs/DataModelDesign.md, FD-10). Names are entity
	// labels; references between entities become EntityRef values in Finish.
	class SampleSceneBuilder
	{
	public:
		SampleSceneBuilder();

		// Entities created from now on get sequential IDs, so the scene file keeps their creation
		// order (its rows are sorted by ID) and a loaded scene's pools follow it.
		void UseSequentialIds() noexcept { m_NextId = 1; }
		// A scene that only shows what it authors (the M8 showcase scenes, docs/VisualQualityDesign.md, V0):
		// no transparency demo quads and no orbiting camera.
		void OmitDemoExtras() noexcept { m_DemoExtras = false; }

		void Group(const std::string& name, const Raven::ECS::TransformComponent& transform);
		void Mesh(const std::string& name, Raven::AssetId mesh, const Raven::ECS::TransformComponent& transform,
			Raven::Vec4 tint, const Raven::ECS::MaterialComponent& material,
			Raven::ECS::MeshShadows shadows = Raven::ECS::MeshShadows::On, Raven::ECS::MeshBounce bounce = Raven::ECS::MeshBounce::Auto);
		void Parent(const std::string& child, const std::string& parent);
		// A model's node hierarchy as entities (docs/RenderingContentDesign.md, FD-23): a group named `name`
		// placed by `transform`, and below it one entity per node, "<name>/<node path>", with the node's
		// transform and, for a part, its mesh. A part named in `tints` takes that tint instead of `tint`.
		// A glTF part takes its own material file instead of `material`.
		void Model(const std::string& name, const std::filesystem::path& file, const Raven::ECS::TransformComponent& transform,
			Raven::Vec4 tint, const Raven::ECS::MaterialComponent& material,
			const std::vector<std::pair<std::string, Raven::Vec4>>& tints = {});
		// The same for a model already read, so a crowd of one model reads its file once.
		void Model(const std::string& name, const Raven::ModelDescription& model, const Raven::ECS::TransformComponent& transform,
			Raven::Vec4 tint, const Raven::ECS::MaterialComponent& material,
			const std::vector<std::pair<std::string, Raven::Vec4>>& tints = {});
		// A model as one mesh for each of its materials (ModelDescription::Merged; docs/CrowdsDesign.md, CR2), "<name>/<n>" below
		// a group named `name`, for crowds. Not animated leaves out a character's skeleton: it stands in its bind pose, and
		// every such one draws the same vertices. bounce goes to every mesh (StaticMeshComponent::Bounce).
		void MergedModel(const std::string& name, const Raven::ModelDescription& model,
			const Raven::ECS::TransformComponent& transform, Raven::Vec4 tint, const Raven::ECS::MaterialComponent& material,
			bool animated = true, Raven::ECS::MeshBounce bounce = Raven::ECS::MeshBounce::Auto);
		// The character `name` (a Model or MergedModel with joints) plays the clip `clip` of the model file `file`, which may be another
		// file on the same rig (docs/SkeletalAnimationDesign.md, A2), looping.
		void Play(const std::string& name, const std::filesystem::path& file, const std::string& clip);
		// The same for a clip already found (FindClip), starting `time` seconds into it.
		void Play(const std::string& name, Raven::AssetId clip, float time = 0.0f);
		// Stands still, `time` seconds into the clip.
		void Hold(const std::string& name, Raven::AssetId clip, float time);
		static Raven::AssetId FindClip(const std::filesystem::path& file, const std::string& clip);
		// The active camera, orbiting target in the orbit demo and returning to spawn on reset.
		void Camera(const std::string& name, const Raven::ECS::TransformComponent& spawn,
			const Raven::ECS::CameraComponent& lens, Raven::Vec3 orbitTarget);
		void Lighting(const std::string& name, const Raven::ECS::LightingComponent& lighting);
		void Fog(const std::string& name, const Raven::ECS::FogComponent& fog);
		// A local light (docs/VisualQualityDesign.md, V6), placed and turned by transform.
		void Light(const std::string& name, const Raven::ECS::TransformComponent& transform,
			const Raven::ECS::LocalLightComponent& light);
		// An outline (docs/VisualQualityDesign.md, V8) on an existing mesh entity.
		void Outline(const std::string& name, const Raven::ECS::OutlineComponent& outline);
		// A decal (docs/VisualQualityDesign.md, V8), its box placed, sized and turned by transform.
		void Decal(const std::string& name, const Raven::ECS::TransformComponent& transform,
			const Raven::ECS::DecalComponent& decal);
		// The scene's fog of war (the sample's use of the screen mask, V8), and what an existing entity sees through it.
		void FogOfWar(const std::string& name, const FogOfWarComponent& fog);
		void Vision(const std::string& name, float radius);
		// The Battle scene's clips, and an existing character that plays them in turn.
		void Battle(const std::string& name, const BattleComponent& battle);
		// A crowd unit that walks to `goal` and fights on the way.
		void BattleUnit(const std::string& name, const BattleUnitComponent& unit, const Raven::ECS::MoverComponent& mover,
			const Raven::ECS::MoverGoalComponent& goal);
		void ControlledMesh(const std::string& name);
		// Without authored goals, the beacon becomes a spinning goal of this radius.
		void Beacon(const std::string& name, float radius);
		void WinSound(Raven::AssetRef<Raven::AudioAsset> sound);
		void Switch(const std::string& name);
		void Rotator(const std::string& name, const std::string& switchName, Raven::Vec3 rotation, float duration);
		void Door(const std::string& name, const std::vector<std::string>& rotators, Raven::Vec3 openOffset, float duration);
		void Goal(const std::string& name, const std::string& door, float radius);
		void Pickup(const std::string& name);
		// A collider, and a rigid body unless static, on an existing entity (docs/GameServicesDesign.md, FD-32).
		void Physics(const std::string& name, const Raven::ECS::ColliderComponent& collider,
			std::optional<Raven::ECS::RigidBodyComponent> body = {});
		// A world-space quad (docs/RenderingContentDesign.md, FD-20).
		void Sprite(const std::string& name, const Raven::ECS::TransformComponent& transform,
			const Raven::ECS::SpriteComponent& sprite);
		// A mover walking a circle (FD-47) on an existing entity.
		void Patrol(const std::string& name, const Raven::ECS::MoverComponent& mover, const PatrolComponent& patrol);
		// An existing character that plays an animation graph and moves (Source/Characters.cpp).
		// `sword` is the entity its blows are asked at. `nearby` draws its whole graph at any size on screen.
		void Character(const std::string& name, Raven::AssetId graph, const Raven::ECS::MoverComponent& mover,
			const CharacterComponent& character, const std::string& sword, bool nearby = true);

		// Puts an existing entity on a joint of the character `name` (docs/CharactersDesign.md, CH4).
		void Attach(const std::string& entity, const std::string& name, const std::string& joint);

		// Adds the derived gameplay state and the transparency demo sprites, and captures the scene.
		Raven::SceneFile Finish();

	private:
		Raven::ECS::Entity Create(const std::string& name);
		Raven::ECS::Entity Find(const std::string& name) const;
		Raven::ECS::EntityRef Ref(const std::string& name) const;

		Raven::ECS::Registry m_Registry;
		Raven::Scene m_Scene;
		std::vector<std::pair<std::string, std::string>> m_Parents;
		std::string m_Beacon;
		float m_BeaconRadius = 0.0f;
		bool m_AuthoredMotion = false;
		bool m_HasGoal = false;
		// A battle is no puzzle: nothing to complete, or to pause with Space.
		bool m_HasAttempt = true;
		bool m_DemoExtras = true;
		Raven::AssetRef<Raven::AudioAsset> m_WinSound;
		// Zero: random IDs.
		std::uint64_t m_NextId = 0;
	};
}
