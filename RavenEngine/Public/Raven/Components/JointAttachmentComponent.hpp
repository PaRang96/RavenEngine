#pragma once

#include "Raven/ECS/Component.hpp"
#include "Raven/Math/Transform.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Raven::ECS
{
	// Holds an entity on a joint of a character: a sword in a hand (docs/CharactersDesign.md, CH4). The entity is a child
	// of the one with the AnimatorComponent, and its own TransformComponent then places it on the joint instead of on the
	// character, so it can carry a mesh, colliders and children of its own. To let go, remove this component, or give the
	// entity another parent.
	//
	// What is drawn follows the pose that is drawn. On the fixed step the entity is placed where the step's pose has the
	// joint, the same whether the character is near the camera or part of a crowd, only when something needs it there: a
	// collider on the entity or below it, another attachment above or below it, or PlaceOnStep. Otherwise game code finds
	// it, and its world transform, where the last drawn frame had them, and the step spends nothing on it
	// (docs/CrowdsDesign.md, section 15).
	struct JointAttachmentComponent : Component
	{
		static constexpr std::size_t MaxJointName = 64;

		// The joint's name in the model file, ending with a 0: "handslot.r". Where two joints share a name, their parents'
		// names tell them apart: "arm.r/hand".
		std::array<char, MaxJointName> Joint{};
		// Placed on every fixed step, for game rules that read where the entity is, though it has no collider.
		bool PlaceOnStep = false;

		RAVEN_COMPONENT(Raven::ECS::JointAttachmentComponent, Joint, PlaceOnStep);
	};

	// The joint's name as text.
	constexpr std::string_view GetJoint(const JointAttachmentComponent& attachment) noexcept
	{
		const auto end = std::find(attachment.Joint.begin(), attachment.Joint.end(), '\0');
		return { attachment.Joint.data(), static_cast<std::size_t>(end - attachment.Joint.begin()) };
	}

	// False, and nothing changes, when the name is too long.
	constexpr bool SetJoint(JointAttachmentComponent& attachment, std::string_view joint) noexcept
	{
		if (joint.size() >= JointAttachmentComponent::MaxJointName)
			return false;
		attachment.Joint = {};
		std::copy(joint.begin(), joint.end(), attachment.Joint.begin());
		return true;
	}

	// Where the engine found the joint of a JointAttachmentComponent, in the character's space.
	struct JointPlaceComponent : Component
	{
		// Between the entity's parent and its own transform; no change without an attachment.
		Mat4 Joint = Mat4::Identity();
		// The last fixed step's, which Joint returns to after a frame was drawn, or the last drawn frame's for an entity
		// that is not placed on the step; and the character and joint it is for. Character is null before either.
		Mat4 Stepped = Mat4::Identity();
		EntityRef Character;
		std::uint64_t Name = 0;

		RAVEN_COMPONENT(Raven::ECS::JointPlaceComponent, Joint, Stepped, Character, Name);
		RAVEN_COMPONENT_DISPLAY(
			Field("Joint").Hidden(),
			Field("Stepped").Hidden(),
			Field("Character").Hidden(),
			Field("Name").Hidden());
	};

	template<> inline constexpr bool HostOwned<JointPlaceComponent> = true;
	template<> inline constexpr bool Transient<JointPlaceComponent> = true;
}
