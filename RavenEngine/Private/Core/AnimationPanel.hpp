#pragma once

#include "Animation/AnimationEvents.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/Math/Transform.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	class AssetCatalog;
	class Scene;
	namespace ECS
	{
		class Registry;
	}
	namespace UI
	{
		class Ui;
	}

	// What the characters nearest to the camera play (docs/CharactersDesign.md, CH5), part of the joint view (Shift+F10):
	// each layer's state with how far round it is and what it fades from, the graph's parameters, and the events of the
	// last seconds.
	class AnimationPanel
	{
	public:
		// After each fixed step.
		void Collect(const AnimationEvents& events);
		void Clear() noexcept { m_Events.clear(); }
		void Draw(UI::Ui& ui, const Scene& scene, ECS::Registry& registry, const AssetCatalog& catalog, Vec3 eye);

	private:
		using Clock = std::chrono::steady_clock;
		struct Sent
		{
			AnimationEvent Event;
			Clock::time_point Time;
		};

		std::vector<Sent> m_Events;
	};

	// The line of the editor's clip preview (AnimationPreview), with the keys that change it.
	void DrawPreviewLine(UI::Ui& ui, std::string_view line, std::string_view keys);
}
