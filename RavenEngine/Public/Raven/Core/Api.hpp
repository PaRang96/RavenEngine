#pragma once

#if defined(_WIN32)
#if defined(RAVEN_CORE_EXPORTS)
#define RAVEN_API __declspec(dllexport)
#else
#define RAVEN_API __declspec(dllimport)
#endif
#else
#define RAVEN_API __attribute__((visibility("default")))
#endif

// The class-level part of RAVEN_API, for a class whose vtable another image links against (tests
// instantiate UserDataService directly). GCC and Clang keep a class's vtable hidden even when every
// member carries RAVEN_API, so the class itself must be default visible. MSVC exports the vtable
// with the member's __declspec(dllexport) and refuses both together (C2487), so it stays empty there.
#if defined(_WIN32)
#define RAVEN_API_CLASS
#else
#define RAVEN_API_CLASS __attribute__((visibility("default")))
#endif

// For an exception type thrown in one image (RavenCore, a game module, the host, a test) and caught in another.
// macOS's C++ runtime matches a catch by the address of the type's information, and hidden visibility gives each
// image its own copy, so the catch would miss; default visibility makes it one. MSVC and libstdc++ match by name.
#if defined(_WIN32)
#define RAVEN_EXCEPTION
#else
#define RAVEN_EXCEPTION __attribute__((visibility("default")))
#endif

#if defined(_WIN32)
#if defined(RAVEN_GAME_EXPORTS)
#define RAVEN_GAME_API __declspec(dllexport)
#else
#define RAVEN_GAME_API __declspec(dllimport)
#endif
#else
#define RAVEN_GAME_API __attribute__((visibility("default")))
#endif
