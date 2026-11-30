#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "Platform/PlatformProcess.hpp"

#include <stdexcept>
#include <system_error>

namespace Raven::Platform
{
	namespace
	{
		[[noreturn]] void Fail(const char* operation)
		{
			throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
		}
	}

	void* LoadGameLibrary(const std::filesystem::path& path)
	{
		// The module's own folder, then the application folder, where development and players both keep
		// a game's own native DLLs (AA2-HR-07, docs/EngineModules.md), then System32. PATH and the
		// current directory are never searched.
		auto library = LoadLibraryExW(path.c_str(), nullptr,
			LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
		if (!library)
			Fail("Load game library");
		return library;
	}

	GameEntryPoint FindGameEntryPoint(void* library, const char* name)
	{
		auto entry = GetProcAddress(static_cast<HMODULE>(library), name);
		if (!entry)
			Fail(name);
		return reinterpret_cast<GameEntryPoint>(entry);
	}

	void UnloadGameLibrary(void* library) noexcept
	{
		if (library)
			FreeLibrary(static_cast<HMODULE>(library));
	}

	bool ImageContains(void* library, const void* address) noexcept
	{
		HMODULE module = nullptr;
		return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			static_cast<LPCWSTR>(address), &module) && module == static_cast<HMODULE>(library);
	}
}
