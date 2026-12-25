// Guards which graphics settings a renderer accepts (GraphicsSettings::IsValid): the render scale is automatic or
// from its least value to 1, and the sharpening keeps its own range. Games, saved profiles and the command line all
// reach the renderer through this check, so a value it lets through sizes the scene's images.

#include "Raven/Renderer/RendererConfig.hpp"
#include "Support/Check.hpp"

#include <limits>

namespace RavenTests
{
	using namespace Raven;

	bool AcceptsRenderScale(float scale)
	{
		GraphicsSettings settings;
		settings.RenderScale = scale;
		return settings.IsValid();
	}

	void RenderScaleRange()
	{
		RAVEN_CHECK(AcceptsRenderScale(0.0f));
		RAVEN_CHECK(AcceptsRenderScale(0.5f));
		RAVEN_CHECK(AcceptsRenderScale(0.75f));
		RAVEN_CHECK(AcceptsRenderScale(1.0f));

		RAVEN_CHECK(!AcceptsRenderScale(0.49f));
		RAVEN_CHECK(!AcceptsRenderScale(1.01f));
		RAVEN_CHECK(!AcceptsRenderScale(-1.0f));
		RAVEN_CHECK(!AcceptsRenderScale(std::numeric_limits<float>::quiet_NaN()));
	}

	void SharpeningRange()
	{
		// A valid render scale does not excuse a sharpening outside its range.
		GraphicsSettings settings;
		settings.RenderScale = 0.75f;
		settings.Sharpening = 1.5f;
		RAVEN_CHECK(!settings.IsValid());
	}
}

int main()
{
	return RavenTests::Run("GraphicsSettingsTests", []
	{
		RavenTests::RenderScaleRange();
		RavenTests::SharpeningRange();
	});
}
