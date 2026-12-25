// Guards the scene view's arithmetic (docs/EditorDesign.md, section 3.5, F6): a framebuffer press lands at the right pixel
// of the view rectangle at any rectangle and framebuffer size; the ray through the pixel the editor camera draws a point
// at passes through that point, in every view mode and at several rectangle shapes, so a click selects what is under the
// cursor; and each camera move keeps what it promises.

#include "Editor/EditorCamera.hpp"

#include "Raven/Renderer/CameraView.hpp"
#include "Support/Check.hpp"

#include <cmath>
#include <cstdint>
#include <utility>

namespace
{
	using Raven::EditorCamera;
	using Raven::EditorCameraInput;
	using Raven::EditorViewMode;
	using Raven::Vec3;
	using Raven::Vec4;

	bool Near(float left, float right, float tolerance = 1e-3f)
	{
		return std::abs(left - right) <= tolerance;
	}

	bool Near(Vec3 left, Vec3 right, float tolerance = 1e-3f)
	{
		return Near(left.X, right.X, tolerance) && Near(left.Y, right.Y, tolerance) && Near(left.Z, right.Z, tolerance);
	}

	float Length(Vec3 value)
	{
		return std::sqrt(Raven::Dot(value, value));
	}

	// Where the camera draws a world point in a width x height view rectangle: the inverse of ScreenPointToRay's mapping.
	std::pair<double, double> Project(const Raven::CameraView& view, Vec3 point, std::uint32_t width, std::uint32_t height)
	{
		const Vec4 clip = view.Projection * (view.View * Vec4{ point.X, point.Y, point.Z, 1.0f });
		return { (clip.X / clip.W + 1.0) * 0.5 * width, (clip.Y / clip.W + 1.0) * 0.5 * height };
	}

	void RectangleMapping()
	{
		const Raven::ViewRect rect{ 100, 50, 400, 300 };
		auto point = Raven::FramebufferPointToView(100, 50, 800, 600, 800, 600, rect);
		RAVEN_CHECK(point && point->X == 0.5 && point->Y == 0.5);
		point = Raven::FramebufferPointToView(499, 349, 800, 600, 800, 600, rect);
		RAVEN_CHECK(point && point->X == 399.5 && point->Y == 299.5);
		// Just outside each edge.
		RAVEN_CHECK(!Raven::FramebufferPointToView(99, 60, 800, 600, 800, 600, rect));
		RAVEN_CHECK(!Raven::FramebufferPointToView(500, 60, 800, 600, 800, 600, rect));
		RAVEN_CHECK(!Raven::FramebufferPointToView(200, 49, 800, 600, 800, 600, rect));
		RAVEN_CHECK(!Raven::FramebufferPointToView(200, 350, 800, 600, 800, 600, rect));
		RAVEN_CHECK(!Raven::FramebufferPointToView(-1, 60, 800, 600, 800, 600, rect));
		// Mid-resize the framebuffer input reports is half the drawable's size: its pixels are scaled.
		point = Raven::FramebufferPointToView(50, 25, 400, 300, 800, 600, rect);
		RAVEN_CHECK(point && point->X == 1.0 && point->Y == 1.0);
		RAVEN_CHECK(!Raven::FramebufferPointToView(0, 0, 0, 0, 800, 600, rect));
	}

	// For every view mode and several rectangle shapes, the ray through the pixel a point is drawn at passes through it.
	void ClicksFindWhatIsDrawn()
	{
		constexpr std::pair<std::uint32_t, std::uint32_t> Sizes[]{ { 1280, 720 }, { 800, 500 }, { 300, 560 }, { 37, 19 } };
		constexpr EditorViewMode Modes[]{ EditorViewMode::Perspective, EditorViewMode::Top, EditorViewMode::Front,
			EditorViewMode::Side };
		const Vec3 offsets[]{ { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.5f, -0.25f }, { -2.0f, 1.0f, 1.5f } };
		for (const auto mode : Modes)
			for (const auto& [width, height] : Sizes)
			{
				EditorCamera camera;
				camera.PlaceAt({ 2.0f, -8.0f, 3.0f }, { -0.2f, 1.0f, -0.3f });
				camera.SetMode(mode);
				const auto view = camera.TakeView(static_cast<float>(width) / static_cast<float>(height));
				for (const auto offset : offsets)
				{
					const Vec3 point = camera.GetPivot() + offset;
					const auto [x, y] = Project(view, point, width, height);
					const auto ray = Raven::ScreenPointToRay(view, width, height, x, y);
					RAVEN_CHECK(ray.has_value());
					if (!ray)
						continue;
					// The point's distance from the ray's line.
					const Vec3 along = ray->Direction * Raven::Dot(point - ray->Origin, ray->Direction);
					RAVEN_CHECK(Length(point - ray->Origin - along) < 2e-3f);
				}
			}
	}

	void Navigation()
	{
		EditorCamera camera;
		camera.PlaceAt({ 0.0f, -10.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
		RAVEN_CHECK(Near(camera.GetEye(), { 0.0f, -10.0f, 0.0f }));
		RAVEN_CHECK(Near(camera.GetForward(), { 0.0f, 1.0f, 0.0f }));
		RAVEN_CHECK(Near(camera.GetPivot(), { 0.0f, 0.0f, 0.0f }));
		// A jump is a cut for temporal anti-aliasing; a view that follows the last one is not.
		RAVEN_CHECK(camera.TakeView(1.0f).Cut);
		RAVEN_CHECK(!camera.TakeView(1.0f).Cut);

		// Looking turns the camera where it stands; orbiting turns it around the pivot at the same distance.
		EditorCameraInput input;
		input.Look = true;
		input.CursorX = 100.0f;
		input.CursorY = -40.0f;
		camera.Navigate(input);
		RAVEN_CHECK(Near(camera.GetEye(), { 0.0f, -10.0f, 0.0f }));
		RAVEN_CHECK(camera.GetForward().X > 0.1f && camera.GetForward().Z > 0.1f);
		const Vec3 pivot = camera.GetPivot();
		input = {};
		input.Orbit = true;
		input.CursorX = -150.0f;
		input.CursorY = 80.0f;
		camera.Navigate(input);
		RAVEN_CHECK(Near(camera.GetPivot(), pivot));
		RAVEN_CHECK(Near(Length(camera.GetEye() - pivot), 10.0f));

		// The wheel zooms toward the pivot; while looking it sets the fly speed instead, within its limits.
		input = {};
		input.Wheel = 1.0f;
		camera.Navigate(input);
		RAVEN_CHECK(Near(Length(camera.GetEye() - camera.GetPivot()), 8.5f));
		input.Look = true;
		camera.Navigate(input);
		RAVEN_CHECK(Near(camera.GetFlySpeed(), 6.0f));
		input.Wheel = 100.0f;
		camera.Navigate(input);
		RAVEN_CHECK(camera.GetFlySpeed() == EditorCamera::MaxFlySpeed);
		input.Wheel = -200.0f;
		camera.Navigate(input);
		RAVEN_CHECK(camera.GetFlySpeed() == EditorCamera::MinFlySpeed);

		// Flying moves at the fly speed along the view.
		camera.PlaceAt({ 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
		input = {};
		input.Look = true;
		input.Fly = { 0.0f, 1.0f, 0.0f };
		input.Seconds = 0.2f;
		const float speed = camera.GetFlySpeed();
		camera.Navigate(input);
		RAVEN_CHECK(Near(camera.GetEye(), { 0.0f, speed * 0.2f, 0.0f }));

		// An orthographic view keeps the scale the perspective view showed at the pivot, and a pan moves the pivot's plane
		// with the cursor: ten pixels of a hundred-pixel view are a tenth of its height.
		camera.PlaceAt({ 0.0f, -10.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
		camera.SetMode(EditorViewMode::Top);
		RAVEN_CHECK(Near(camera.GetForward(), { 0.0f, 0.0f, -1.0f }));
		const float height = 2.0f * 10.0f * std::tan(EditorCamera::VerticalFov * 0.5f);
		const auto top = camera.TakeView(1.0f);
		RAVEN_CHECK(top.Cut && Near(2.0f / std::abs(top.Projection(1, 1)), height));
		input = {};
		input.Pan = true;
		input.CursorX = 10.0f;
		input.ViewHeight = 100;
		camera.Navigate(input);
		RAVEN_CHECK(Near(camera.GetPivot(), { -height * 0.1f, 0.0f, 0.0f }));
		camera.SetMode(EditorViewMode::Perspective);
		RAVEN_CHECK(Near(Length(camera.GetEye() - camera.GetPivot()), 10.0f));
	}

	// Framing puts the box at the centre with every corner in view.
	void Framing()
	{
		EditorCamera camera;
		camera.PlaceAt({ 5.0f, -20.0f, 8.0f }, { -0.3f, 1.0f, -0.4f });
		const Vec3 minimum{ 3.0f, 4.0f, -1.0f };
		const Vec3 maximum{ 5.0f, 7.0f, 2.0f };
		camera.Frame(minimum, maximum);
		RAVEN_CHECK(Near(camera.GetPivot(), { 4.0f, 5.5f, 0.5f }));
		for (const auto mode : { EditorViewMode::Perspective, EditorViewMode::Top, EditorViewMode::Side })
		{
			camera.SetMode(mode);
			camera.Frame(minimum, maximum);
			const auto view = camera.TakeView(1.0f);
			for (int corner = 0; corner < 8; ++corner)
			{
				const Vec3 point{ (corner & 1) ? maximum.X : minimum.X, (corner & 2) ? maximum.Y : minimum.Y,
					(corner & 4) ? maximum.Z : minimum.Z };
				const auto [x, y] = Project(view, point, 100, 100);
				RAVEN_CHECK(x > 0.0 && x < 100.0 && y > 0.0 && y < 100.0);
			}
		}
	}
}

int main()
{
	return RavenTests::Run("EditorViewTests", []
	{
		RectangleMapping();
		ClicksFindWhatIsDrawn();
		Navigation();
		Framing();
	});
}
