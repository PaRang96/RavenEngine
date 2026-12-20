#pragma once

#include <string>

namespace Samples
{
	// The test character for skeletal animation (docs/SkeletalAnimationDesign.md, A1, AN-F (a)): an 11-joint walker
	// built of boxes, each skinned to its joint, with the shins' tops blended half and half with the thighs at the
	// knees. It has a one-second "Walk" and a two-second "Idle" clip keyed at 30 Hz. The same character comes as
	// ASCII FBX (Y up, centimetres, as a typical export) and as glTF (Y up, metres, one embedded buffer), so both
	// importers are checked against one known answer (Tests/SkeletalImportTests.cpp).
	std::string CreateWalkerFbx();
	std::string CreateWalkerGltf();
}
