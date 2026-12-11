#pragma once

#include "Raven/Math/Transform.hpp"

#include <algorithm>

namespace Raven
{
	// Where GI's copies of the scene are placed (docs/GlobalIlluminationDesign.md, G5b): the voxel copy's levels and
	// the probe grids, each a box around the camera's view that moves in whole steps.
	//
	// A box half Half metres wide is centred half of that ahead of the camera along Forward, so an RPG camera keeps a
	// quarter of each box behind it. A camera high above everything it sees (an RTS view) would leave its finer boxes
	// in the air, so a box moves toward the surface the view's centre shows once the nearest surface drawn is more than
	// Half away along Forward, fully at twice that: the finer boxes then sit on the ground the player looks at and the
	// coarser ones stay around the camera, which they reach the ground from.
	struct GlobalIlluminationView
	{
		Vec3 Camera;
		// Unit length.
		Vec3 Forward{ 0.0f, 0.0f, -1.0f };
		// Metres along Forward to the surface the view's centre shows, and how much that surface counts: 0 where the
		// centre shows sky or no frame was measured yet, 1 where it was measured, between while it changes.
		float CentreDistance = 0.0f;
		float CentreWeight = 0.0f;
		// The nearest surface drawn, in metres along Forward; 0 when not measured.
		float NearestDepth = 0.0f;

		Vec3 Anchor(float half) const noexcept
		{
			const float ahead = 0.5f * half;
			const Vec3 near{ Camera.X + Forward.X * ahead, Camera.Y + Forward.Y * ahead, Camera.Z + Forward.Z * ahead };
			const float t = CentreWeight * std::clamp((NearestDepth - half) / half, 0.0f, 1.0f);
			if (t <= 0.0f)
				return near;
			const Vec3 seen{ Camera.X + Forward.X * CentreDistance, Camera.Y + Forward.Y * CentreDistance,
				Camera.Z + Forward.Z * CentreDistance };
			return { near.X + (seen.X - near.X) * t, near.Y + (seen.Y - near.Y) * t, near.Z + (seen.Z - near.Z) * t };
		}
	};
}
