#include "Editor/EditorHandles.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace Raven
{
	namespace
	{
		// Shape sizes in points.
		constexpr float ArrowLength = 14.0f;
		constexpr float ArrowWidth = 5.0f;
		constexpr float PlaneNear = 25.0f;
		constexpr float PlaneFar = 45.0f;
		constexpr float TipHalf = 5.0f;
		constexpr float CenterHalf = 8.0f;
		constexpr int RingSegments = 64;
		// A scale factor never reaches zero.
		constexpr float MinScaleFactor = 0.01f;

		std::size_t AxisOf(HandlePart part) noexcept
		{
			switch (part)
			{
			case HandlePart::AxisY: case HandlePart::PlaneY: return 1;
			case HandlePart::AxisZ: case HandlePart::PlaneZ: return 2;
			default: return 0;
			}
		}

		bool IsPlane(HandlePart part) noexcept
		{
			return part == HandlePart::PlaneX || part == HandlePart::PlaneY || part == HandlePart::PlaneZ;
		}

		HandlePart AxisPart(std::size_t axis) noexcept
		{
			return static_cast<HandlePart>(static_cast<std::uint8_t>(HandlePart::AxisX) + axis);
		}

		HandlePart PlanePart(std::size_t axis) noexcept
		{
			return static_cast<HandlePart>(static_cast<std::uint8_t>(HandlePart::PlaneX) + axis);
		}

		Vec3 PositionOf(const Mat4& world) noexcept
		{
			return { world(0, 3), world(1, 3), world(2, 3) };
		}

		Vec3 ColumnOf(const Mat4& matrix, std::size_t column) noexcept
		{
			return { matrix(0, column), matrix(1, column), matrix(2, column) };
		}

		// The rays of a pixel, kept inside the view so a drag still follows a cursor that left it.
		std::optional<Ray> RayAt(const HandleView& view, ViewPoint point)
		{
			if (view.Width == 0 || view.Height == 0)
				return std::nullopt;
			return ScreenPointToRay(view.Camera, view.Width, view.Height, std::clamp(point.X, 0.0, view.Width - 0.001),
				std::clamp(point.Y, 0.0, view.Height - 0.001));
		}

		// Where along the line origin + axis * t the ray passes closest; none when they are nearly parallel or the
		// closest point lies behind the ray's start.
		std::optional<float> AlongAxis(Vec3 origin, Vec3 axis, const Ray& ray) noexcept
		{
			const float b = Dot(axis, ray.Direction);
			const float denominator = 1.0f - b * b;
			if (!(denominator > 1.0e-4f))
				return std::nullopt;
			const Vec3 offset = origin - ray.Origin;
			const float e = Dot(ray.Direction, offset);
			const float d = Dot(axis, offset);
			if ((e - b * d) / denominator < 0.0f)
				return std::nullopt;
			return (b * e - d) / denominator;
		}

		std::optional<Vec3> OnPlane(Vec3 origin, Vec3 normal, const Ray& ray) noexcept
		{
			const float denominator = Dot(ray.Direction, normal);
			if (std::abs(denominator) < 1.0e-4f)
				return std::nullopt;
			const float distance = Dot(origin - ray.Origin, normal) / denominator;
			if (!(distance >= 0.0f) || !std::isfinite(distance))
				return std::nullopt;
			return ray.Origin + ray.Direction * distance;
		}

		float SnapTo(float value, float step) noexcept
		{
			return step > 0.0f ? std::round(value / step) * step : value;
		}

		// A move of `offset` along `axis` from `origin`: on the world's axes the result lands on the grid, on an
		// entity's own the offset moves in whole steps.
		float SnapMove(float offset, Vec3 origin, Vec3 axis, const HandleFrame& frame, float step) noexcept
		{
			if (!(step > 0.0f))
				return offset;
			if (!frame.WorldAligned)
				return SnapTo(offset, step);
			const float start = Dot(origin, axis);
			return SnapTo(start + offset, step) - start;
		}

		float SnapFactor(float factor, float step) noexcept
		{
			const float snapped = SnapTo(factor, step);
			return std::max(snapped, step > 0.0f ? step : MinScaleFactor);
		}

		double SegmentDistance(ViewPoint point, ViewPoint a, ViewPoint b) noexcept
		{
			const double dx = b.X - a.X;
			const double dy = b.Y - a.Y;
			const double length = dx * dx + dy * dy;
			const double t = length > 0.0 ? std::clamp(((point.X - a.X) * dx + (point.Y - a.Y) * dy) / length, 0.0, 1.0) : 0.0;
			return std::hypot(point.X - (a.X + dx * t), point.Y - (a.Y + dy * t));
		}

		bool Inside(ViewPoint point, const std::vector<ViewPoint>& polygon) noexcept
		{
			bool inside = false;
			for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++)
			{
				const auto& a = polygon[i];
				const auto& b = polygon[j];
				if ((a.Y > point.Y) != (b.Y > point.Y) && point.X < (b.X - a.X) * (point.Y - a.Y) / (b.Y - a.Y) + a.X)
					inside = !inside;
			}
			return inside;
		}
	}

	namespace EditorHandles
	{
		HandleFrame MakeFrame(const Mat4& world, HandleSpace space) noexcept
		{
			HandleFrame frame;
			frame.Origin = PositionOf(world);
			if (space == HandleSpace::World)
				return frame;
			// The entity's own axes, made orthonormal and right-handed (a sheared or mirrored placement is shown as
			// near as a rotation can be).
			const auto x = TryNormalize(ColumnOf(world, 0));
			if (!x)
				return frame;
			const Vec3 column = ColumnOf(world, 1);
			const auto y = TryNormalize(column - *x * Dot(*x, column));
			if (!y)
				return frame;
			frame.Axes = { *x, *y, Cross(*x, *y) };
			frame.WorldAligned = false;
			return frame;
		}

		float WorldPerPixel(const HandleView& view, Vec3 point) noexcept
		{
			const Vec4 clip = view.Camera.Projection * (view.Camera.View * Vec4{ point.X, point.Y, point.Z, 1.0f });
			const float scale = std::abs(view.Camera.Projection(1, 1));
			if (view.Height == 0 || !(scale > 0.0f))
				return 0.0f;
			// Clip W is the depth in perspective and one in an orthographic view.
			return 2.0f * std::max(clip.W, 0.0f) / (scale * static_cast<float>(view.Height));
		}

		std::vector<HandleShape> Build(EditorTool tool, const HandleFrame& frame, const HandleView& view)
		{
			std::vector<HandleShape> shapes;
			const float unit = WorldPerPixel(view, frame.Origin) * view.PixelScale;
			if (tool == EditorTool::Select || !(unit > 0.0f) || !std::isfinite(unit))
				return shapes;
			const Vec3 origin = frame.Origin;
			const float length = AxisPoints * unit;
			for (std::size_t axis = 0; axis < 3; ++axis)
			{
				const Vec3 a = frame.Axes[axis];
				const Vec3 b = frame.Axes[(axis + 1) % 3];
				const Vec3 c = frame.Axes[(axis + 2) % 3];
				const Vec3 tip = origin + a * length;
				if (tool == EditorTool::Rotate)
				{
					HandleShape ring{ AxisPart(axis) };
					ring.Closed = true;
					for (int segment = 0; segment < RingSegments; ++segment)
					{
						const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(segment) / RingSegments;
						ring.Points.push_back(origin + (b * std::cos(angle) + c * std::sin(angle)) * (RingPoints * unit));
					}
					shapes.push_back(std::move(ring));
					continue;
				}
				shapes.push_back({ AxisPart(axis), { origin, tip } });
				if (tool == EditorTool::Move)
				{
					// Two crossed arrowheads, and the square of the plane this axis faces.
					const Vec3 back = tip - a * (ArrowLength * unit);
					for (const Vec3 side : { b, c })
						shapes.push_back({ AxisPart(axis),
							{ tip, back + side * (ArrowWidth * unit), back - side * (ArrowWidth * unit) }, true });
					shapes.push_back({ PlanePart(axis),
						{ origin + (b * PlaneNear + c * PlaneNear) * unit, origin + (b * PlaneFar + c * PlaneNear) * unit,
							origin + (b * PlaneFar + c * PlaneFar) * unit, origin + (b * PlaneNear + c * PlaneFar) * unit },
						true, true });
				}
				else
				{
					// A small box at the tip, as two crossed squares.
					for (const Vec3 side : { b, c })
					{
						const Vec3 across = side * (TipHalf * unit);
						const Vec3 along = a * (TipHalf * unit);
						shapes.push_back({ AxisPart(axis),
							{ tip - along - across, tip + along - across, tip + along + across, tip - along + across },
							true, true });
					}
				}
			}
			if (tool == EditorTool::Scale)
			{
				// A square facing the camera; the view's rows are the camera's axes.
				const auto& matrix = view.Camera.View;
				const Vec3 right = Vec3{ matrix(0, 0), matrix(0, 1), matrix(0, 2) } * (CenterHalf * unit);
				const Vec3 up = Vec3{ matrix(1, 0), matrix(1, 1), matrix(1, 2) } * (CenterHalf * unit);
				shapes.push_back({ HandlePart::Center,
					{ origin - right - up, origin + right - up, origin + right + up, origin - right + up }, true, true });
			}
			return shapes;
		}

		HandlePart HitTest(EditorTool tool, const HandleFrame& frame, const HandleView& view, ViewPoint cursor)
		{
			HandlePart best = HandlePart::None;
			double nearest = HitPoints * view.PixelScale;
			for (const auto& shape : Build(tool, frame, view))
			{
				std::vector<ViewPoint> pixels;
				for (const auto point : shape.Points)
				{
					const auto pixel = WorldPointToScreen(view.Camera, view.Width, view.Height, point);
					if (!pixel)
						break;
					pixels.push_back(*pixel);
				}
				if (pixels.size() != shape.Points.size() || pixels.empty())
					continue;
				double distance = std::numeric_limits<double>::max();
				if (shape.Filled && pixels.size() > 2 && Inside(cursor, pixels))
					distance = 0.0;
				const std::size_t segments = shape.Closed ? pixels.size() : pixels.size() - 1;
				for (std::size_t index = 0; index < segments; ++index)
					distance = std::min(distance, SegmentDistance(cursor, pixels[index], pixels[(index + 1) % pixels.size()]));
				// Filled parts win a tie: the plane squares and the middle sit where the axes meet.
				if (distance < nearest || (distance == 0.0 && shape.Filled))
				{
					nearest = distance;
					best = shape.Part;
				}
			}
			return best;
		}

		std::optional<ECS::TransformComponent> Apply(const HandleChange& change, const HandleFrame& frame,
			const HandleTarget& target) noexcept
		{
			// The inverse of the parent's linear part is the transpose of its normal matrix.
			Mat4 inverseTranspose;
			if (!TryNormalMatrix(target.ParentWorld, inverseTranspose))
				return std::nullopt;
			const Vec3 position = PositionOf(target.World);
			Vec3 moved = frame.Origin + Rotate(change.Rotate, position - frame.Origin);
			if (change.Scale.X == change.Scale.Y && change.Scale.Y == change.Scale.Z)
				moved = frame.Origin + (moved - frame.Origin) * change.Scale.X;
			const Vec3 delta = moved + change.Move - position;

			auto result = target.Local;
			result.Position = result.Position + Vec3{ Dot(ColumnOf(inverseTranspose, 0), delta),
				Dot(ColumnOf(inverseTranspose, 1), delta), Dot(ColumnOf(inverseTranspose, 2), delta) };
			if (change.Rotate.X != 0.0f || change.Rotate.Y != 0.0f || change.Rotate.Z != 0.0f)
			{
				// The turn in the parent's space: exact for parents without a non-uniform scale.
				const auto parent = MakeFrame(target.ParentWorld, HandleSpace::Local);
				const Quat parentRotation = QuatFromBasis(parent.Axes[0], parent.Axes[1], parent.Axes[2]);
				const Quat turned = Conjugate(parentRotation) * change.Rotate * parentRotation *
					QuatFromEuler(target.Local.Rotation);
				result.Rotation = EulerFromQuat(turned, target.Local.Rotation);
			}
			result.Scale = { result.Scale.X * change.Scale.X, result.Scale.Y * change.Scale.Y,
				result.Scale.Z * change.Scale.Z };
			for (const auto value : { result.Position, result.Rotation, result.Scale })
				if (!std::isfinite(value.X) || !std::isfinite(value.Y) || !std::isfinite(value.Z))
					return std::nullopt;
			return result;
		}
	}

	HandleDrag::HandleDrag(EditorTool tool, HandlePart part, const HandleFrame& frame, const HandleView& view,
		ViewPoint start)
		: m_Tool(tool), m_Part(part), m_Frame(frame), m_Start(start)
	{
		const auto ray = RayAt(view, start);
		if (!ray || part == HandlePart::None)
			return;
		const Vec3 axis = m_Frame.Axes[AxisOf(part)];
		if (tool == EditorTool::Move)
		{
			if (IsPlane(part))
			{
				const auto point = OnPlane(m_Frame.Origin, axis, *ray);
				m_Valid = point.has_value();
				m_StartPoint = point.value_or(Vec3{});
			}
			else
			{
				const auto along = AlongAxis(m_Frame.Origin, axis, *ray);
				m_Valid = along.has_value();
				m_StartAlong = along.value_or(0.0f);
			}
			return;
		}
		const auto origin = WorldPointToScreen(view.Camera, view.Width, view.Height, m_Frame.Origin);
		if (!origin)
			return;
		if (tool == EditorTool::Rotate)
		{
			// A ring seen from the side turns with the cursor's motion across it; otherwise with the cursor around it.
			const auto point = OnPlane(m_Frame.Origin, axis, *ray);
			m_ScreenTurn = std::abs(Dot(ray->Direction, axis)) < 0.15f || !point;
			m_StartPoint = point.value_or(Vec3{});
			if (m_ScreenTurn)
			{
				const float unit = EditorHandles::WorldPerPixel(view, m_Frame.Origin);
				const auto end = WorldPointToScreen(view.Camera, view.Width, view.Height, m_Frame.Origin + axis * unit * 100.0f);
				if (!end)
					return;
				const double dx = end->X - origin->X;
				const double dy = end->Y - origin->Y;
				const double length = std::hypot(dx, dy);
				if (!(length > 0.0))
					return;
				m_ScreenX = -dy / length;
				m_ScreenY = dx / length;
				m_ScreenLength = EditorHandles::RingPoints * view.PixelScale;
			}
			m_Valid = true;
			return;
		}
		if (part == HandlePart::Center)
		{
			// Right and up grow everything.
			m_ScreenX = std::numbers::sqrt2 * 0.5;
			m_ScreenY = -std::numbers::sqrt2 * 0.5;
			m_ScreenLength = EditorHandles::AxisPoints * view.PixelScale;
			m_Valid = true;
			return;
		}
		const float unit = EditorHandles::WorldPerPixel(view, m_Frame.Origin) * view.PixelScale;
		const auto tip = WorldPointToScreen(view.Camera, view.Width, view.Height,
			m_Frame.Origin + axis * (EditorHandles::AxisPoints * unit));
		if (!tip)
			return;
		const double dx = tip->X - origin->X;
		const double dy = tip->Y - origin->Y;
		const double length = std::hypot(dx, dy);
		// An axis seen end-on cannot be dragged along.
		if (!(length > 4.0))
			return;
		m_ScreenX = dx / length;
		m_ScreenY = dy / length;
		m_ScreenLength = length;
		m_Valid = true;
	}

	std::optional<HandleChange> HandleDrag::Follow(const HandleView& view, ViewPoint cursor, const HandleSnap& snap)
	{
		if (!m_Valid)
			return std::nullopt;
		HandleChange change;
		const std::size_t index = AxisOf(m_Part);
		const Vec3 axis = m_Frame.Axes[index];
		const double alongScreen = (cursor.X - m_Start.X) * m_ScreenX + (cursor.Y - m_Start.Y) * m_ScreenY;
		if (m_Tool == EditorTool::Move)
		{
			const auto ray = RayAt(view, cursor);
			if (!ray)
				return std::nullopt;
			if (IsPlane(m_Part))
			{
				const auto point = OnPlane(m_Frame.Origin, axis, *ray);
				if (!point)
					return std::nullopt;
				const Vec3 delta = *point - m_StartPoint;
				for (const auto other : { (index + 1) % 3, (index + 2) % 3 })
				{
					const Vec3 direction = m_Frame.Axes[other];
					change.Move = change.Move + direction *
						SnapMove(Dot(delta, direction), m_Frame.Origin, direction, m_Frame, snap.Move);
				}
				return change;
			}
			const auto along = AlongAxis(m_Frame.Origin, axis, *ray);
			if (!along)
				return std::nullopt;
			change.Move = axis * SnapMove(*along - m_StartAlong, m_Frame.Origin, axis, m_Frame, snap.Move);
			return change;
		}
		if (m_Tool == EditorTool::Rotate)
		{
			if (m_ScreenTurn)
				m_Angle = static_cast<float>(alongScreen / m_ScreenLength);
			else
			{
				const auto ray = RayAt(view, cursor);
				const auto point = ray ? OnPlane(m_Frame.Origin, axis, *ray) : std::nullopt;
				if (!point)
					return std::nullopt;
				const Vec3 from = m_StartPoint - m_Frame.Origin;
				const Vec3 to = *point - m_Frame.Origin;
				if (!(Dot(from, from) > 0.0f) || !(Dot(to, to) > 0.0f))
					return std::nullopt;
				// The angle in (-pi, pi], then the whole turns that keep it nearest the last one.
				const float raw = std::atan2(Dot(Cross(from, to), axis), Dot(from, to));
				constexpr float turn = 2.0f * std::numbers::pi_v<float>;
				m_Angle = raw + turn * std::round((m_Angle - raw) / turn);
			}
			change.Rotate = QuatFromAxisAngle(axis, SnapTo(m_Angle, snap.RotateRadians));
			return change;
		}
		const float factor = SnapFactor(static_cast<float>(1.0 + alongScreen / m_ScreenLength), snap.Scale);
		if (m_Part == HandlePart::Center)
			change.Scale = { factor, factor, factor };
		else
			(index == 0 ? change.Scale.X : index == 1 ? change.Scale.Y : change.Scale.Z) = factor;
		return change;
	}
}
