#include "Platform/PlatformProcess.hpp"

#include <dlfcn.h>

#include <stdexcept>
#include <string>

// Game modules on POSIX (docs/EngineModules.md, module contract). The search order matches the
// Windows loader's (AA2-HR-07): a module's dependencies resolve through its run path, which
// cmake/RavenGame.cmake sets to the module's own folder and then the application folder
// (@loader_path and @executable_path on macOS). A path with a slash is never searched for, so PATH
// and the current directory play no part.
namespace Raven::Platform
{
	namespace
	{
		std::string LastLoaderError(const char* operation)
		{
			const char* detail = dlerror();
			return std::string(operation) + ": " + (detail ? detail : "unknown loader error");
		}
	}

	void* LoadGameLibrary(const std::filesystem::path& path)
	{
		// Every symbol resolved now, so a missing engine export fails the load, not a later call; and
		// local, so one generation's symbols never satisfy another's.
		void* library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!library)
			throw std::runtime_error(LastLoaderError("Load game library"));
		return library;
	}

	GameEntryPoint FindGameEntryPoint(void* library, const char* name)
	{
		dlerror();
		void* entry = dlsym(library, name);
		if (!entry)
			throw std::runtime_error(LastLoaderError(name));
		return reinterpret_cast<GameEntryPoint>(entry);
	}

	void UnloadGameLibrary(void* library) noexcept
	{
		// The image stays mapped if it cannot unload (thread-local storage in use, for example); its copy
		// still has a path of its own, so the next generation loads beside it.
		if (library)
			dlclose(library);
	}

	bool ImageContains(void* library, const void* address) noexcept
	{
		Dl_info info{};
		if (!library || !dladdr(address, &info) || !info.dli_fname)
			return false;
		// Asks for the handle of the image holding `address` without loading anything; handles are per
		// image, so it equals `library` exactly when that image is the module's.
		void* owner = dlopen(info.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
		if (!owner)
			return false;
		const bool same = owner == library;
		dlclose(owner);
		return same;
	}
}
