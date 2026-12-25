#pragma once

#include "Raven/Core/Api.hpp"

#include <string>
#include <vector>

// Platform area: the player's languages (docs/PlatformLayerDesign.md; docs/UIDesign.md, string tables). Implemented
// per OS under Platform/<OS>/, and from the POSIX locale variables under Platform/Posix/.
namespace Raven::Platform
{
	// The user's interface languages as BCP 47 tags ("ko-KR", "en-US"), most preferred first; empty when the OS
	// names none.
	RAVEN_API std::vector<std::string> GetPreferredLanguages();
}
