#pragma once

#include "Raven/Assets/AssetId.hpp"
#include "Raven/Components/AnimatorComponent.hpp"
#include "Raven/ECS/Entity.hpp"

#include <map>
#include <span>
#include <string>
#include <vector>

namespace Raven
{
	class AssetCatalog;
	class Scene;
	namespace ECS
	{
		class Registry;
	}

	// Plays clips on characters while editing (docs/CharactersDesign.md, CH5): on the selected ones, or on every character
	// when none is selected. The clip and its time are lent to the animators only while the frame's poses are sampled, so
	// the scene, its undo steps and its file never see them.
	class AnimationPreview
	{
	public:
		bool IsPlaying() const noexcept { return m_Playing; }
		void Toggle();
		// Another of the clips a character can show, `steps` on from the one that plays: its graph's clips, or those of its
		// clip's file. Starts the preview.
		void ChangeClip(int steps);
		void Stop() noexcept { m_Playing = false; }

		// Before the poses are sampled, `seconds` after the last call; Restore follows as soon as they are.
		void Lend(Scene& scene, ECS::Registry& registry, std::span<const ECS::EntityRef> selection, const AssetCatalog& catalog,
			float seconds);
		void Restore(ECS::Registry& registry) noexcept;

		// The first character, its clip and where it is in it, for the screen.
		const std::string& Describe() const noexcept { return m_Line; }

	private:
		struct Lent
		{
			ECS::Entity Entity;
			ECS::AnimatorComponent Animator;
			// AnimationGraphComponent::Graph, taken away so that the clip shows.
			AssetId Graph;
		};

		const std::vector<AssetId>& FindClips(Scene& scene, const AssetCatalog& catalog, const ECS::AnimatorComponent& animator,
			AssetId graph);

		bool m_Playing = false;
		int m_Steps = 0;
		float m_Seconds = 0.0f;
		// By the graph, clip or skeleton they were found for; kept until the preview changes.
		std::map<AssetId, std::vector<AssetId>> m_Clips;
		std::vector<ECS::Entity> m_Characters;
		std::vector<Lent> m_Lent;
		std::string m_Line;
	};
}
