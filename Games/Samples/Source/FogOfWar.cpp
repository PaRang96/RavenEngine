// Overlook's fog of war (docs/VisualQualityDesign.md, V8): the ground the units with a VisionComponent see is shown
// as it is; the rest of the scene's FogOfWarComponent square is explored ground, dimmed and grayed by the engine's
// screen mask. The units stand still, so the mask is drawn once each time the scene starts.

#include "SampleSystems.hpp"

#include "Raven/Components/TransformComponent.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Samples
{
	void FogOfWarSystem(SystemContext& context)
	{
		auto& scene = context.World;
		const auto entity = First<FogOfWarComponent>(scene);
		auto* fog = entity.IsNull() ? nullptr : scene.TryGet<FogOfWarComponent>(entity);
		if (!fog || fog->Applied || fog->Cells < 1 || fog->Size <= 0.0f)
			return;
		const auto cells = static_cast<std::uint32_t>(std::min(fog->Cells, 2048));
		const float cellSize = fog->Size / static_cast<float>(cells);
		const auto explored = static_cast<std::uint8_t>(std::clamp(fog->Explored, 0.0f, 1.0f) * 255.0f);
		std::vector<std::uint8_t> values(std::size_t{ cells } * cells, explored);
		// Each unit's sight, full inside its radius and fading over the last two metres. The units stand at the top of
		// the scene, so their own positions are where they are (world transforms are not built before the first frame).
		constexpr float Edge = 2.0f;
		scene.View<const VisionComponent, const ECS::TransformComponent>().Each(
			[&](ECS::Entity, const VisionComponent& vision, const ECS::TransformComponent& transform)
			{
				const float x = transform.Position.X;
				const float y = transform.Position.Y;
				const float reach = vision.Radius + Edge;
				const auto first = [&](float low) { return static_cast<int>(std::max(0.0f, std::floor(low / cellSize))); };
				const auto last = [&](float high)
				{
					return static_cast<int>(std::min(static_cast<float>(cells) - 1.0f, std::floor(high / cellSize)));
				};
				for (int row = first(y - reach - fog->MinY); row <= last(y + reach - fog->MinY); ++row)
					for (int column = first(x - reach - fog->MinX); column <= last(x + reach - fog->MinX); ++column)
					{
						const float dx = fog->MinX + (static_cast<float>(column) + 0.5f) * cellSize - x;
						const float dy = fog->MinY + (static_cast<float>(row) + 0.5f) * cellSize - y;
						const float seen = std::clamp((reach - std::sqrt(dx * dx + dy * dy)) / Edge, 0.0f, 1.0f);
						auto& value = values[static_cast<std::size_t>(row) * cells + static_cast<std::size_t>(column)];
						value = std::max(value, static_cast<std::uint8_t>(explored + (255.0f - explored) * seen));
					}
			});
		ScreenMask mask;
		mask.MinX = fog->MinX;
		mask.MinY = fog->MinY;
		mask.SizeX = fog->Size;
		mask.SizeY = fog->Size;
		mask.Width = cells;
		mask.Height = cells;
		mask.Values = values;
		mask.HiddenBrightness = fog->HiddenBrightness;
		mask.HiddenSaturation = fog->HiddenSaturation;
		context.Services.SetScreenMask(mask);
		fog->Applied = true;
	}
}
