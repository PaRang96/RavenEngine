#include "Platform/PlatformPaths.hpp"
#include "Platform/Windows/Win32Error.hpp"

#include <Windows.h>
#include <ShlObj.h>

#include <stdexcept>
#include <system_error>
#include <vector>

namespace Raven::Platform
{
	std::filesystem::path GetExecutablePath()
	{
		std::vector<wchar_t> buffer(MAX_PATH);
		for (;;)
		{
			const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
				static_cast<DWORD>(buffer.size()));
			if (length == 0)
				ThrowLastError("Cannot locate the executable");
			if (length < buffer.size())
				return std::filesystem::path(buffer.begin(), buffer.begin() + length);
			if (buffer.size() >= 32768)
				throw std::runtime_error("Executable path exceeds the Windows path limit");
			buffer.resize(buffer.size() < 16384 ? buffer.size() * 2 : 32768);
		}
	}

	std::filesystem::path GetUserDataDirectory()
	{
		PWSTR folder = nullptr;
		const HRESULT result = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &folder);
		if (FAILED(result))
		{
			CoTaskMemFree(folder);
			ThrowWindowsError(static_cast<DWORD>(result), "Cannot locate LocalAppData");
		}
		std::filesystem::path path(folder);
		CoTaskMemFree(folder);
		return path;
	}
}
