#pragma once

#include <string>

namespace Samples
{
	// The test character for the limits of docs/CharactersDesign.md (decision 1 and CH6): as heavy as a large game's main
	// character, 150 joints and 30,000 vertices, with fingers, hair, a cloak and a skirt whose joints all move in every
	// clip. A person made of rounded pieces, as glTF (Y up, metres, facing +Z, one embedded buffer). Its clips are Idle,
	// Walk, Run, Slash, Dodge and Flinch, keyed at 30 Hz. The right hand's joint is "Hand.R".
	// Generated into benchmark reports and never tracked in Content.
	std::string CreateCastGltf();
}
