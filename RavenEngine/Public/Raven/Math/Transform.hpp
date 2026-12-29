#pragma once

#include <cmath>
#include <array>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <type_traits>

namespace Raven
{
	struct Vec3
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
	};

	struct Vec4
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		float W = 0.0f;
	};

	constexpr Vec3 operator+(Vec3 left, Vec3 right)
	{
		return { left.X + right.X, left.Y + right.Y, left.Z + right.Z };
	}

	constexpr Vec3 operator-(Vec3 left, Vec3 right)
	{
		return { left.X - right.X, left.Y - right.Y, left.Z - right.Z };
	}

	constexpr Vec3 operator*(Vec3 value, float scale)
	{
		return { value.X * scale, value.Y * scale, value.Z * scale };
	}

	constexpr float Dot(Vec3 left, Vec3 right)
	{
		return left.X * right.X + left.Y * right.Y + left.Z * right.Z;
	}

	constexpr Vec3 Cross(Vec3 left, Vec3 right)
	{
		return { left.Y * right.Z - left.Z * right.Y,
			left.Z * right.X - left.X * right.Z,
			left.X * right.Y - left.Y * right.X };
	}

	// The shortest direction Normalize and TryNormalize accept, squared: below it, rounding dominates the result.
	inline constexpr float MinNormalizeLengthSquared = 1.0e-12f;

	// The direction of value, or nothing for a zero, too short or non-finite vector. Engine code reading scene data
	// uses this, never the throwing Normalize (docs/CodingRules.md, rule 12).
	inline std::optional<Vec3> TryNormalize(Vec3 value) noexcept
	{
		const float squaredLength = Dot(value, value);
		if (!std::isfinite(squaredLength) || squaredLength <= MinNormalizeLengthSquared)
			return std::nullopt;
		return value * (1.0f / std::sqrt(squaredLength));
	}

	inline Vec3 Normalize(Vec3 value)
	{
		const auto direction = TryNormalize(value);
		if (!direction)
			throw std::invalid_argument("Cannot normalize a zero or non-finite direction");
		return *direction;
	}

	// Column-major storage and column vectors: clip = projection * view * model * local.
	struct alignas(16) Mat4
	{
		float Columns[4][4]{};

		constexpr float& operator()(std::size_t row, std::size_t column)
		{
			return Columns[column][row];
		}

		constexpr float operator()(std::size_t row, std::size_t column) const
		{
			return Columns[column][row];
		}

		static constexpr Mat4 Identity()
		{
			Mat4 result;
			for (std::size_t index = 0; index < 4; ++index)
				result(index, index) = 1.0f;
			return result;
		}
	};

	static_assert(std::is_standard_layout_v<Mat4>);
	static_assert(std::is_trivially_copyable_v<Mat4>);
	static_assert(sizeof(Mat4) == 64);
	static_assert(sizeof(Vec4) == 16);

	constexpr Mat4 operator*(const Mat4& left, const Mat4& right)
	{
		Mat4 result;
		for (std::size_t column = 0; column < 4; ++column)
			for (std::size_t row = 0; row < 4; ++row)
				for (std::size_t index = 0; index < 4; ++index)
					result(row, column) += left(row, index) * right(index, column);
		return result;
	}

	constexpr Vec4 operator*(const Mat4& matrix, Vec4 value)
	{
		return {
			matrix(0, 0) * value.X + matrix(0, 1) * value.Y + matrix(0, 2) * value.Z + matrix(0, 3) * value.W,
			matrix(1, 0) * value.X + matrix(1, 1) * value.Y + matrix(1, 2) * value.Z + matrix(1, 3) * value.W,
			matrix(2, 0) * value.X + matrix(2, 1) * value.Y + matrix(2, 2) * value.Z + matrix(2, 3) * value.W,
			matrix(3, 0) * value.X + matrix(3, 1) * value.Y + matrix(3, 2) * value.Z + matrix(3, 3) * value.W
		};
	}

	constexpr Mat4 Translation(Vec3 position)
	{
		Mat4 result = Mat4::Identity();
		result(0, 3) = position.X;
		result(1, 3) = position.Y;
		result(2, 3) = position.Z;
		return result;
	}

	constexpr Mat4 Scale(Vec3 scale)
	{
		Mat4 result = Mat4::Identity();
		result(0, 0) = scale.X;
		result(1, 1) = scale.Y;
		result(2, 2) = scale.Z;
		return result;
	}

	inline Mat4 RotationX(float radians)
	{
		Mat4 result = Mat4::Identity();
		const float sine = std::sin(radians);
		const float cosine = std::cos(radians);
		result(1, 1) = cosine;
		result(1, 2) = -sine;
		result(2, 1) = sine;
		result(2, 2) = cosine;
		return result;
	}

	inline Mat4 RotationY(float radians)
	{
		Mat4 result = Mat4::Identity();
		const float sine = std::sin(radians);
		const float cosine = std::cos(radians);
		result(0, 0) = cosine;
		result(0, 2) = sine;
		result(2, 0) = -sine;
		result(2, 2) = cosine;
		return result;
	}

	inline Mat4 RotationZ(float radians)
	{
		Mat4 result = Mat4::Identity();
		const float sine = std::sin(radians);
		const float cosine = std::cos(radians);
		result(0, 0) = cosine;
		result(0, 1) = -sine;
		result(1, 0) = sine;
		result(1, 1) = cosine;
		return result;
	}
	// Inverse transpose of the affine model's linear part, including reflected scale. Returns false,
	// leaving `result` unspecified, for a non-affine, singular or out-of-range transform; a collapsed
	// (zero-scale) object has no normal transform and draws nothing.
	inline bool TryNormalMatrix(const Mat4& model, Mat4& result) noexcept
	{
		if (model(3, 0) != 0.0f || model(3, 1) != 0.0f || model(3, 2) != 0.0f || model(3, 3) != 1.0f)
			return false;
		const Vec3 x{ model(0, 0), model(1, 0), model(2, 0) };
		const Vec3 y{ model(0, 1), model(1, 1), model(2, 1) };
		const Vec3 z{ model(0, 2), model(1, 2), model(2, 2) };
		const float determinant = Dot(x, Cross(y, z));
		if (!std::isfinite(determinant) || determinant == 0.0f)
			return false;
		const std::array columns{ Cross(y, z), Cross(z, x), Cross(x, y) };
		result = Mat4::Identity();
		for (std::size_t column = 0; column < columns.size(); ++column)
		{
			const Vec3 value = columns[column] * (1.0f / determinant);
			if (!std::isfinite(value.X) || !std::isfinite(value.Y) || !std::isfinite(value.Z))
				return false;
			result(0, column) = value.X;
			result(1, column) = value.Y;
			result(2, column) = value.Z;
		}
		return true;
	}

	// The inverse of an affine transform. False, leaving `result` unspecified, where TryNormalMatrix is.
	inline bool TryInverseAffine(const Mat4& matrix, Mat4& result) noexcept
	{
		Mat4 inverseTranspose;
		if (!TryNormalMatrix(matrix, inverseTranspose))
			return false;
		result = Mat4::Identity();
		for (std::size_t row = 0; row < 3; ++row)
		{
			float moved = 0.0f;
			for (std::size_t column = 0; column < 3; ++column)
			{
				result(row, column) = inverseTranspose(column, row);
				moved += result(row, column) * matrix(column, 3);
			}
			result(row, 3) = -moved;
		}
		return true;
	}

	// Throwing form for authored-data validation.
	inline Mat4 NormalMatrix(const Mat4& model)
	{
		if (model(3, 0) != 0.0f || model(3, 1) != 0.0f || model(3, 2) != 0.0f || model(3, 3) != 1.0f)
			throw std::invalid_argument("Lit mesh model must be affine");
		Mat4 result;
		if (!TryNormalMatrix(model, result))
			throw std::invalid_argument("Lit mesh transform must be nonsingular and within the supported numeric range");
		return result;
	}

	// Rotation as a unit quaternion (X, Y, Z vector part, W scalar). Transform stores XYZ Euler angles
	// (R = Rz * Ry * Rx); quaternions are for blending them (render interpolation) and for physics.
	struct Quat
	{
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		float W = 1.0f;
	};

	inline Quat QuatFromEuler(Vec3 radians) noexcept
	{
		const float cx = std::cos(radians.X * 0.5f), sx = std::sin(radians.X * 0.5f);
		const float cy = std::cos(radians.Y * 0.5f), sy = std::sin(radians.Y * 0.5f);
		const float cz = std::cos(radians.Z * 0.5f), sz = std::sin(radians.Z * 0.5f);
		return { sx * cy * cz - cx * sy * sz, cx * sy * cz + sx * cy * sz, cx * cy * sz - sx * sy * cz,
			cx * cy * cz + sx * sy * sz };
	}

	// The XYZ Euler angles of `rotation` closest to `reference`, so a stored rotation that changes a
	// little never jumps by a full turn or flips to its equivalent form (179° to -179°).
	inline Vec3 EulerFromQuat(Quat q, Vec3 reference = {}) noexcept
	{
		constexpr float pi = 3.14159265358979323846f;
		constexpr float turn = 2.0f * pi;
		const float sinY = std::fmax(-1.0f, std::fmin(1.0f, 2.0f * (q.W * q.Y - q.Z * q.X)));
		const Vec3 first{ std::atan2(2.0f * (q.W * q.X + q.Y * q.Z), 1.0f - 2.0f * (q.X * q.X + q.Y * q.Y)),
			std::asin(sinY), std::atan2(2.0f * (q.W * q.Z + q.X * q.Y), 1.0f - 2.0f * (q.Y * q.Y + q.Z * q.Z)) };
		const Vec3 second{ first.X + pi, pi - first.Y, first.Z + pi };
		const auto nearest = [&](float angle, float target)
		{
			return angle + turn * std::round((target - angle) / turn);
		};
		const auto align = [&](Vec3 angles)
		{
			return Vec3{ nearest(angles.X, reference.X), nearest(angles.Y, reference.Y), nearest(angles.Z, reference.Z) };
		};
		const Vec3 a = align(first);
		const Vec3 b = align(second);
		const auto distance = [&](Vec3 angles)
		{
			const Vec3 d = angles - reference;
			return d.X * d.X + d.Y * d.Y + d.Z * d.Z;
		};
		return distance(a) <= distance(b) ? a : b;
	}

	// The rotation `right` followed by `left` (the Hamilton product), so QuatFromEuler is Z * Y * X.
	constexpr Quat operator*(Quat left, Quat right) noexcept
	{
		return { left.W * right.X + left.X * right.W + left.Y * right.Z - left.Z * right.Y,
			left.W * right.Y - left.X * right.Z + left.Y * right.W + left.Z * right.X,
			left.W * right.Z + left.X * right.Y - left.Y * right.X + left.Z * right.W,
			left.W * right.W - left.X * right.X - left.Y * right.Y - left.Z * right.Z };
	}

	// The inverse of a unit quaternion.
	constexpr Quat Conjugate(Quat rotation) noexcept
	{
		return { -rotation.X, -rotation.Y, -rotation.Z, rotation.W };
	}

	// A turn of `radians` about a unit axis, counterclockwise looking down the axis.
	inline Quat QuatFromAxisAngle(Vec3 axis, float radians) noexcept
	{
		const float sine = std::sin(radians * 0.5f);
		return { axis.X * sine, axis.Y * sine, axis.Z * sine, std::cos(radians * 0.5f) };
	}

	inline Vec3 Rotate(Quat rotation, Vec3 value) noexcept
	{
		const Vec3 axis{ rotation.X, rotation.Y, rotation.Z };
		const Vec3 twice = Cross(axis, value) * 2.0f;
		return value + twice * rotation.W + Cross(axis, twice);
	}

	// The rotation whose matrix has these columns; they are an orthonormal, right-handed basis.
	inline Quat QuatFromBasis(Vec3 x, Vec3 y, Vec3 z) noexcept
	{
		Quat result;
		const float trace = x.X + y.Y + z.Z;
		if (trace > 0.0f)
		{
			const float s = std::sqrt(trace + 1.0f) * 2.0f;
			result = { (y.Z - z.Y) / s, (z.X - x.Z) / s, (x.Y - y.X) / s, 0.25f * s };
		}
		else if (x.X > y.Y && x.X > z.Z)
		{
			const float s = std::sqrt(1.0f + x.X - y.Y - z.Z) * 2.0f;
			result = { 0.25f * s, (y.X + x.Y) / s, (z.X + x.Z) / s, (y.Z - z.Y) / s };
		}
		else if (y.Y > z.Z)
		{
			const float s = std::sqrt(1.0f + y.Y - x.X - z.Z) * 2.0f;
			result = { (y.X + x.Y) / s, 0.25f * s, (z.Y + y.Z) / s, (z.X - x.Z) / s };
		}
		else
		{
			const float s = std::sqrt(1.0f + z.Z - x.X - y.Y) * 2.0f;
			result = { (z.X + x.Z) / s, (z.Y + y.Z) / s, 0.25f * s, (x.Y - y.X) / s };
		}
		const float length = std::sqrt(result.X * result.X + result.Y * result.Y + result.Z * result.Z + result.W * result.W);
		if (!(length > 0.0f) || !std::isfinite(length))
			return {};
		return { result.X / length, result.Y / length, result.Z / length, result.W / length };
	}

	// Normalized linear blend along the shorter arc; accurate for the small steps between two fixed
	// ticks.
	inline Quat Nlerp(Quat from, Quat to, float t) noexcept
	{
		const float dot = from.X * to.X + from.Y * to.Y + from.Z * to.Z + from.W * to.W;
		const float sign = dot < 0.0f ? -1.0f : 1.0f;
		Quat result{ from.X + (sign * to.X - from.X) * t, from.Y + (sign * to.Y - from.Y) * t,
			from.Z + (sign * to.Z - from.Z) * t, from.W + (sign * to.W - from.W) * t };
		const float length = std::sqrt(result.X * result.X + result.Y * result.Y + result.Z * result.Z + result.W * result.W);
		if (!(length > 0.0f))
			return to;
		return { result.X / length, result.Y / length, result.Z / length, result.W / length };
	}
}
