// Guards the move, rotate and scale handles (docs/EditorDesign.md, section 3.5, F7): a press finds the part under the
// cursor; dragging a parented, scaled object along a world axis, around a ring and along its own axis changes it as the
// cursor says, with the game's snapping steps; each drag is one history step that one undo reverts byte for byte; and
// the quaternion arithmetic they rest on matches the transform's Euler angles.

#include "Editor/EditHistory.hpp"
#include "Editor/EditorCamera.hpp"
#include "Editor/EditorHandles.hpp"

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Support/Check.hpp"

#include <cmath>
#include <cstddef>
#include <numbers>
#include <optional>
#include <vector>

namespace
{
	using Raven::EditCommand;
	using Raven::EditHistory;
	using Raven::EditorTool;
	using Raven::HandleDrag;
	using Raven::HandlePart;
	using Raven::HandleSnap;
	using Raven::HandleSpace;
	using Raven::HandleView;
	using Raven::Mat4;
	using Raven::Quat;
	using Raven::Vec3;
	using Raven::Vec4;
	using Raven::ViewPoint;
	using Raven::ECS::TransformComponent;
	namespace Handles = Raven::EditorHandles;

	constexpr float Pi = std::numbers::pi_v<float>;

	bool Near(float left, float right, float tolerance = 1e-3f)
	{
		return std::abs(left - right) <= tolerance;
	}

	bool Near(Vec3 left, Vec3 right, float tolerance = 1e-3f)
	{
		return Near(left.X, right.X, tolerance) && Near(left.Y, right.Y, tolerance) && Near(left.Z, right.Z, tolerance);
	}

	Vec3 Transform(const Mat4& matrix, Vec3 point, float w = 1.0f)
	{
		const Vec4 result = matrix * Vec4{ point.X, point.Y, point.Z, w };
		return { result.X, result.Y, result.Z };
	}

	Vec3 Column(const Mat4& matrix, int column)
	{
		return { matrix(0, column), matrix(1, column), matrix(2, column) };
	}

	void Quaternions()
	{
		const Vec3 angles[]{ { 0.3f, -0.7f, 1.9f }, { -2.5f, 0.4f, -0.2f }, { 1.2f, 1.4f, 3.0f } };
		const Vec3 vector{ 0.4f, -1.5f, 2.25f };
		for (const auto euler : angles)
		{
			TransformComponent transform;
			transform.Rotation = euler;
			const Mat4 matrix = transform.GetMatrix();
			const Quat rotation = Raven::QuatFromEuler(euler);
			RAVEN_CHECK(Near(Raven::Rotate(rotation, vector), Transform(matrix, vector, 0.0f)));
			// The basis of the matrix gives the same rotation back.
			const Quat basis = Raven::QuatFromBasis(Column(matrix, 0), Column(matrix, 1), Column(matrix, 2));
			RAVEN_CHECK(Near(Raven::Rotate(basis, vector), Transform(matrix, vector, 0.0f)));
			// Composition and the inverse.
			const Quat twice = rotation * rotation;
			RAVEN_CHECK(Near(Raven::Rotate(twice, vector), Transform(matrix * matrix, vector, 0.0f)));
			RAVEN_CHECK(Near(Raven::Rotate(Raven::Conjugate(rotation) * rotation, vector), vector));
		}
		// Counterclockwise looking down the axis: a quarter turn about Z takes X to Y.
		RAVEN_CHECK(Near(Raven::Rotate(Raven::QuatFromAxisAngle({ 0.0f, 0.0f, 1.0f }, Pi * 0.5f), { 1.0f, 0.0f, 0.0f }),
			{ 0.0f, 1.0f, 0.0f }));
	}

	// A scene with a scaled, turned parent and a child with a non-uniform scale of its own, edited through the history.
	struct World
	{
		Raven::ECS::Registry Entities;
		Raven::Scene Edited{ Entities };
		EditHistory History;
		Raven::ECS::Entity Parent;
		Raven::ECS::Entity Child;
		Raven::ECS::EntityRef ChildId;
		HandleView View;

		World()
		{
			Entities.Register<TransformComponent>();
			Entities.Register<Raven::ECS::ParentComponent>();
			Parent = Edited.CreateEntity("Parent");
			Child = Edited.CreateEntity("Child");
			TransformComponent parent;
			parent.Position = { 3.0f, 1.0f, 0.0f };
			parent.Rotation = { 0.0f, 0.0f, Pi / 6.0f };
			parent.Scale = { 2.0f, 2.0f, 2.0f };
			Entities.Add(Parent, parent);
			TransformComponent child;
			child.Position = { 1.0f, 0.0f, 0.5f };
			child.Rotation = { 0.2f, 0.1f, 0.3f };
			child.Scale = { 1.0f, 2.0f, 0.5f };
			Entities.Add(Child, child);
			Edited.SetParent(Child, Parent);
			ChildId = Edited.GetRef(Child);
			History.Reset(Edited, Entities);

			// Looking at the child from above and to the side.
			const Vec3 target = Origin();
			Raven::EditorCamera camera;
			camera.PlaceAt(target + Vec3{ 4.0f, -6.0f, 3.0f }, Vec3{ -4.0f, 6.0f, -3.0f });
			View.Width = 800;
			View.Height = 600;
			View.Camera = camera.GetView(800.0f / 600.0f);
		}

		Vec3 Origin() const
		{
			const Mat4 world = Edited.GetWorldTransform(Child);
			return { world(0, 3), world(1, 3), world(2, 3) };
		}

		Raven::HandleTarget Target() const
		{
			return { *Edited.FindComponent<TransformComponent>(Child), Edited.GetWorldTransform(Child),
				Edited.GetWorldTransform(Parent) };
		}

		ViewPoint Pixel(Vec3 point) const
		{
			return Raven::WorldPointToScreen(View.Camera, View.Width, View.Height, point).value_or(ViewPoint{ -1.0, -1.0 });
		}

		float Unit() const
		{
			return Handles::WorldPerPixel(View, Origin()) * View.PixelScale;
		}

		std::vector<std::byte> Bytes() const { return Raven::CaptureScene(Edited).Encode(); }

		// One drag as the viewport runs it: a step opened on press, the newest change applied each frame, committed on
		// release. False when the press found another part.
		bool DragOnce(EditorTool tool, HandleSpace space, HandlePart part, Vec3 from, const std::vector<Vec3>& path,
			const HandleSnap& snap)
		{
			const auto frame = Handles::MakeFrame(Edited.GetWorldTransform(Child), tool == EditorTool::Scale ?
				HandleSpace::Local : space);
			const auto start = Pixel(from);
			if (Handles::HitTest(tool, frame, View, start) != part)
				return false;
			const auto target = Target();
			HandleDrag drag(tool, part, frame, View, start);
			History.Begin({ "Drag {0}", { "Child" } });
			for (const auto point : path)
				if (const auto change = drag.Follow(View, Pixel(point), snap))
					if (const auto placed = Handles::Apply(*change, frame, target))
						History.Apply(EditCommand::Set<TransformComponent>(ChildId, *placed));
			History.Commit();
			return true;
		}
	};

	void Hits()
	{
		World world;
		const auto frame = Handles::MakeFrame(world.Edited.GetWorldTransform(world.Child), HandleSpace::World);
		const Vec3 origin = world.Origin();
		const float unit = world.Unit();
		const auto hit = [&](EditorTool tool, Vec3 point) { return Handles::HitTest(tool, frame, world.View, world.Pixel(point)); };
		RAVEN_CHECK(hit(EditorTool::Move, origin + Vec3{ 70.0f * unit, 0.0f, 0.0f }) == HandlePart::AxisX);
		RAVEN_CHECK(hit(EditorTool::Move, origin + Vec3{ 0.0f, 0.0f, 70.0f * unit }) == HandlePart::AxisZ);
		// The square between Y and Z moves on the plane facing X.
		RAVEN_CHECK(hit(EditorTool::Move, origin + Vec3{ 0.0f, 35.0f * unit, 35.0f * unit }) == HandlePart::PlaneX);
		RAVEN_CHECK(hit(EditorTool::Move, origin + Vec3{ 0.0f, 300.0f * unit, -300.0f * unit }) == HandlePart::None);
		RAVEN_CHECK(hit(EditorTool::Select, origin + Vec3{ 70.0f * unit, 0.0f, 0.0f }) == HandlePart::None);
		const float ring = Handles::RingPoints * unit;
		RAVEN_CHECK(hit(EditorTool::Rotate, origin + Vec3{ std::cos(0.5f), std::sin(0.5f), 0.0f } * ring) == HandlePart::AxisZ);
		RAVEN_CHECK(hit(EditorTool::Scale, origin) == HandlePart::Center);
		// The handle keeps its size on the screen: twice the pixel scale, twice as far.
		auto doubled = world.View;
		doubled.PixelScale = 2.0f;
		RAVEN_CHECK(Handles::HitTest(EditorTool::Move, frame, doubled, world.Pixel(origin + Vec3{ 150.0f * unit, 0.0f, 0.0f })) ==
			HandlePart::AxisX);
		RAVEN_CHECK(hit(EditorTool::Move, origin + Vec3{ 150.0f * unit, 0.0f, 0.0f }) == HandlePart::None);
	}

	// Move, rotate and scale the child of a scaled, turned parent; one undo reverts each drag exactly.
	void ParentedDrags()
	{
		World world;
		const auto start = world.Bytes();
		const Vec3 origin = world.Origin();
		const float unit = world.Unit();
		const Vec3 x{ 1.0f, 0.0f, 0.0f };

		// Along the world's X by 1.3 m, unsnapped, through several frames.
		const Vec3 grab = origin + x * (70.0f * unit);
		RAVEN_CHECK(world.DragOnce(EditorTool::Move, HandleSpace::World, HandlePart::AxisX, grab,
			{ grab + x * 0.4f, grab + x * 0.9f, grab + x * 1.3f }, {}));
		RAVEN_CHECK(Near(world.Origin(), origin + x * 1.3f, 2e-3f));
		const auto moved = world.Bytes();
		RAVEN_CHECK(world.History.GetUndoCount() == 1);
		RAVEN_CHECK(world.History.Undo() && world.Bytes() == start);
		RAVEN_CHECK(world.History.Redo() && world.Bytes() == moved);

		// Snapped on the world's grid: the child lands on a multiple of half a metre.
		const Vec3 now = world.Origin();
		const Vec3 grabNow = now + x * (70.0f * world.Unit());
		RAVEN_CHECK(world.DragOnce(EditorTool::Move, HandleSpace::World, HandlePart::AxisX, grabNow, { grabNow + x * 0.8f },
			{ 0.5f, 0.0f, 0.0f }));
		const float snappedX = world.Origin().X;
		RAVEN_CHECK(Near(std::remainder(snappedX, 0.5f), 0.0f, 2e-3f) && !Near(snappedX, now.X, 0.1f));
		RAVEN_CHECK(Near(world.Origin().Y, now.Y) && Near(world.Origin().Z, now.Z));
		RAVEN_CHECK(world.History.Undo() && world.Bytes() == moved);

		// Around the world's Z by 60 degrees, snapped to 15: the child's axes turn and its position stays.
		const Mat4 before = world.Edited.GetWorldTransform(world.Child);
		const float ring = Handles::RingPoints * world.Unit();
		const auto onRing = [&](float degrees)
		{
			const float radians = degrees * Pi / 180.0f;
			return now + Vec3{ std::cos(radians), std::sin(radians), 0.0f } * ring;
		};
		RAVEN_CHECK(world.DragOnce(EditorTool::Rotate, HandleSpace::World, HandlePart::AxisZ, onRing(30.0f),
			{ onRing(50.0f), onRing(75.0f), onRing(92.0f) }, { 0.0f, 15.0f * Pi / 180.0f, 0.0f }));
		const Mat4 after = world.Edited.GetWorldTransform(world.Child);
		const Quat turn = Raven::QuatFromAxisAngle({ 0.0f, 0.0f, 1.0f }, 60.0f * Pi / 180.0f);
		for (int column = 0; column < 3; ++column)
			RAVEN_CHECK(Near(Column(after, column), Raven::Rotate(turn, Column(before, column)), 2e-3f));
		RAVEN_CHECK(Near(world.Origin(), now, 2e-3f));
		RAVEN_CHECK(world.History.Undo() && world.Bytes() == moved);

		// Along its own X, half the axis's length on the screen further: half as large again, snapped to 0.1.
		const auto frame = Raven::EditorHandles::MakeFrame(world.Edited.GetWorldTransform(world.Child), HandleSpace::Local);
		const Vec3 axis = frame.Axes[0];
		const float length = Handles::AxisPoints * world.Unit();
		RAVEN_CHECK(world.DragOnce(EditorTool::Scale, HandleSpace::World, HandlePart::AxisX, now + axis * (length * 0.7f),
			{ now + axis * (length * 1.2f) }, { 0.0f, 0.0f, 0.1f }));
		const auto& scaled = *world.Edited.FindComponent<TransformComponent>(world.Child);
		RAVEN_CHECK(Near(scaled.Scale, { 1.5f, 2.0f, 0.5f }, 1e-4f));
		RAVEN_CHECK(Near(world.Origin(), now, 2e-3f));
		RAVEN_CHECK(world.History.Undo() && world.Bytes() == moved);
		RAVEN_CHECK(world.History.Undo() && world.Bytes() == start);
	}

	// The local axes, the plane handle, an axis seen end-on, and the middle of the scale handle.
	void Frames()
	{
		World world;
		const Mat4 placed = world.Edited.GetWorldTransform(world.Child);
		const auto local = Handles::MakeFrame(placed, HandleSpace::Local);
		RAVEN_CHECK(!local.WorldAligned);
		for (int axis = 0; axis < 3; ++axis)
		{
			RAVEN_CHECK(Near(Raven::Dot(local.Axes[axis], local.Axes[axis]), 1.0f));
			RAVEN_CHECK(Near(Raven::Dot(local.Axes[axis], local.Axes[(axis + 1) % 3]), 0.0f));
		}
		RAVEN_CHECK(Near(Raven::Cross(local.Axes[0], local.Axes[1]), local.Axes[2]));
		// The world's axes for a collapsed placement.
		RAVEN_CHECK(Handles::MakeFrame(Raven::Scale({ 0.0f, 1.0f, 1.0f }), HandleSpace::Local).WorldAligned);

		// The plane facing Z moves along X and Y only.
		const Vec3 origin = world.Origin();
		const float unit = world.Unit();
		const auto frame = Handles::MakeFrame(placed, HandleSpace::World);
		const Vec3 corner = origin + Vec3{ 35.0f * unit, 35.0f * unit, 0.0f };
		RAVEN_CHECK(Handles::HitTest(EditorTool::Move, frame, world.View, world.Pixel(corner)) == HandlePart::PlaneZ);
		HandleDrag plane(EditorTool::Move, HandlePart::PlaneZ, frame, world.View, world.Pixel(corner));
		const auto change = plane.Follow(world.View, world.Pixel(corner + Vec3{ 0.7f, -0.4f, 0.0f }), {});
		RAVEN_CHECK(change && Near(change->Move, { 0.7f, -0.4f, 0.0f }, 2e-3f));

		// An axis pointing at the camera gives no answer.
		Raven::EditorCamera camera;
		camera.PlaceAt(origin - Vec3{ 10.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f });
		HandleView along = world.View;
		along.Camera = camera.GetView(800.0f / 600.0f);
		const auto center = Raven::WorldPointToScreen(along.Camera, along.Width, along.Height, origin).value_or(ViewPoint{});
		HandleDrag endOn(EditorTool::Move, HandlePart::AxisX, frame, along, center);
		RAVEN_CHECK(!endOn.Follow(along, { center.X + 30.0, center.Y }, {}));

		// The middle scales all three axes, and two entities' positions about the handle's origin.
		const auto scaleFrame = Handles::MakeFrame(placed, HandleSpace::Local);
		const auto middle = world.Pixel(origin);
		HandleDrag uniform(EditorTool::Scale, HandlePart::Center, scaleFrame, world.View, middle);
		const auto grown = uniform.Follow(world.View, { middle.X + 100.0 * std::numbers::sqrt2 * 0.5,
			middle.Y - 100.0 * std::numbers::sqrt2 * 0.5 }, {});
		RAVEN_CHECK(grown && Near(grown->Scale, { 2.0f, 2.0f, 2.0f }, 1e-3f));
		Raven::HandleTarget other;
		other.World = Raven::Translation(origin + Vec3{ 1.0f, 0.0f, 0.0f });
		other.Local.Position = origin + Vec3{ 1.0f, 0.0f, 0.0f };
		const auto apart = Handles::Apply(*grown, scaleFrame, other);
		RAVEN_CHECK(apart && Near(apart->Position, origin + Vec3{ 2.0f, 0.0f, 0.0f }, 2e-3f) &&
			Near(apart->Scale, { 2.0f, 2.0f, 2.0f }, 1e-3f));
		// Scale never reaches zero.
		const auto shrunk = uniform.Follow(world.View, { middle.X - 500.0, middle.Y + 500.0 }, {});
		RAVEN_CHECK(shrunk && shrunk->Scale.X > 0.0f);
		// A parent that cannot be inverted gives no result.
		Raven::HandleTarget collapsed;
		collapsed.ParentWorld = Raven::Scale({ 0.0f, 1.0f, 1.0f });
		RAVEN_CHECK(!Handles::Apply(*grown, scaleFrame, collapsed));
	}
}

int main()
{
	return RavenTests::Run("EditorHandleTests", []
	{
		Quaternions();
		Hits();
		ParentedDrags();
		Frames();
	});
}
