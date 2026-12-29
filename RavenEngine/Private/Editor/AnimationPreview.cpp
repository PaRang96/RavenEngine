#include "Editor/AnimationPreview.hpp"

#include "Animation/Animators.hpp"
#include "Raven/Assets/AssetCatalog.hpp"
#include "Raven/Assets/AssetStore.hpp"
#include "Raven/Components/AnimationGraphComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace Raven
{
	void AnimationPreview::Toggle()
	{
		m_Playing = !m_Playing;
		m_Steps = 0;
		m_Seconds = 0.0f;
		m_Clips.clear();
	}

	void AnimationPreview::ChangeClip(int steps)
	{
		if (!m_Playing)
			Toggle();
		m_Steps += steps;
		m_Seconds = 0.0f;
	}

	const std::vector<AssetId>& AnimationPreview::FindClips(Scene& scene, const AssetCatalog& catalog,
		const ECS::AnimatorComponent& animator, AssetId graph)
	{
		const auto source = graph.IsValid() ? graph : animator.Clip.Id.IsValid() ? animator.Clip.Id : animator.Skeleton.Id;
		if (const auto known = m_Clips.find(source); known != m_Clips.end())
			return known->second;
		std::vector<AssetId> clips;
		if (graph.IsValid())
		{
			const auto* lease = scene.TryUseAsset(catalog, graph, AssetKind::AnimationGraph);
			if (!lease || !lease->GetAnimationGraph())
			{
				// Asked for again while it loads.
				static const std::vector<AssetId> none;
				return none;
			}
			clips = lease->GetAnimationGraph()->Clips;
		}
		else if (const auto* record = catalog.Find(source))
			for (const auto& other : catalog.GetRecords())
				if (other.Kind == AssetKind::Animation && other.SourcePath == record->SourcePath)
					clips.push_back(other.Id);
		return m_Clips.emplace(source, std::move(clips)).first->second;
	}

	void AnimationPreview::Lend(Scene& scene, ECS::Registry& registry, std::span<const ECS::EntityRef> selection,
		const AssetCatalog& catalog, float seconds)
	{
		m_Lent.clear();
		if (!m_Playing)
			return;
		m_Seconds += seconds;
		m_Line = "No animated character here";
		m_Characters.clear();
		// A selected mesh, sword or joint stands for its character.
		for (const auto id : selection)
			for (auto at = scene.Resolve(id); !at.IsNull(); at = scene.GetParent(at))
				if (registry.TryGet<const ECS::AnimatorComponent>(at))
				{
					if (std::ranges::find(m_Characters, at) == m_Characters.end())
						m_Characters.push_back(at);
					break;
				}
		if (m_Characters.empty())
			registry.View<const ECS::AnimatorComponent>().Each([&](ECS::Entity entity, const ECS::AnimatorComponent&)
			{
				if (scene.Owns(entity))
					m_Characters.push_back(entity);
			});
		for (const auto entity : m_Characters)
		{
			const auto* states = registry.TryGet<const ECS::AnimationGraphComponent>(entity);
			const auto graph = states ? states->Graph.Id : AssetId{};
			const auto& before = *registry.TryGet<const ECS::AnimatorComponent>(entity);
			const auto& clips = FindClips(scene, catalog, before, graph);
			if (clips.empty())
				continue;
			const auto count = static_cast<int>(clips.size());
			// A clip its file no longer has starts from the first.
			const auto own = std::ranges::find(clips, before.Clip.Id);
			const int first = own == clips.end() ? 0 : static_cast<int>(own - clips.begin());
			const int place = ((first + m_Steps) % count + count) % count;
			const auto id = clips[static_cast<std::size_t>(place)];
			m_Lent.push_back({ entity, before, graph });
			auto& animator = *registry.TryGet<ECS::AnimatorComponent>(entity);
			animator.Clip.Id = id;
			animator.FadeFrom = {};
			animator.FadeLength = 0.0f;
			animator.Loop = true;
			if (graph.IsValid())
				registry.TryGet<ECS::AnimationGraphComponent>(entity)->Graph = {};
			// It loads the first time it is shown.
			scene.TryUseAsset(catalog, id, AssetKind::Animation);
			const auto& clip = FindClip(scene, id);
			const float length = clip ? clip->Compressed.Duration() : 0.0f;
			animator.Time = AdvanceClipTime(0.0f, m_Seconds * (animator.Speed != 0.0f ? animator.Speed : 1.0f), length, true);
			if (m_Lent.size() > 1)
				continue;
			const auto* record = catalog.Find(id);
			m_Line = std::format("{}{}: {} ({} of {}), {:.2f} of {:.2f} s", scene.GetLabel(entity), m_Characters.size() > 1 ?
				std::format(" and {} more", m_Characters.size() - 1) : "", record ? record->Part : id.ToString(), place + 1, count,
				animator.Time, length);
		}
	}

	void AnimationPreview::Restore(ECS::Registry& registry) noexcept
	{
		for (const auto& lent : m_Lent)
		{
			if (auto* animator = registry.TryGet<ECS::AnimatorComponent>(lent.Entity))
				*animator = lent.Animator;
			if (auto* states = lent.Graph.IsValid() ? registry.TryGet<ECS::AnimationGraphComponent>(lent.Entity) : nullptr)
				states->Graph.Id = lent.Graph;
		}
		m_Lent.clear();
	}
}
