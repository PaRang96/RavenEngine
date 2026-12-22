// Guards the editor's saving (docs/EditorDesign.md, section 3.7, F8): a capture written on a background job reopens to
// the identical capture, the writer reports failures instead of losing them, and the recovery copies keep to their
// count and age limits, one folder per scene.

#include "Core/JobSystem.hpp"
#include "Editor/EditorSaving.hpp"

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Files.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Support/Check.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
	using Raven::AssetId;
	using Raven::RecoveryStore;
	using Raven::SceneWriter;
	using Clock = RecoveryStore::Clock;

	// A fresh folder under the system's temporary folder, removed afterwards.
	struct Folder
	{
		std::filesystem::path Path = std::filesystem::temp_directory_path() /
			("RavenEditorSavingTests-" + std::to_string(Clock::now().time_since_epoch().count()));
		Folder() { std::filesystem::create_directories(Path); }
		~Folder()
		{
			std::error_code error;
			std::filesystem::remove_all(Path, error);
		}
	};

	std::vector<std::byte> Bytes(std::string_view text)
	{
		const auto* data = reinterpret_cast<const std::byte*>(text.data());
		return { data, data + text.size() };
	}

	// Save, close, reopen (the F8 check): the capture written by the background job builds a world whose capture is
	// the same bytes, also through a writer that runs on the calling thread.
	void SaveAndReopen()
	{
		Folder folder;
		Raven::ECS::Registry registry;
		registry.Register<Raven::ECS::TransformComponent>();
		registry.Register<Raven::ECS::ParentComponent>();
		Raven::Scene scene(registry);
		const auto root = scene.CreateEntity("Root");
		const auto child = scene.CreateEntity("Child");
		Raven::ECS::TransformComponent transform;
		transform.Position = { 1.0f, -2.0f, 0.25f };
		transform.Scale = { 2.0f, 1.0f, 0.5f };
		registry.Add(root, transform);
		registry.Add(child, transform);
		scene.SetParent(child, root);
		const auto before = Raven::CaptureScene(scene).Encode();

		Raven::JobSystem workers(2);
		for (auto* jobs : { &workers, static_cast<Raven::JobSystem*>(nullptr) })
		{
			const auto path = folder.Path / (jobs ? "Background.ravenscene" : "Inline.ravenscene");
			SceneWriter writer(jobs);
			std::vector<std::byte> seen;
			writer.Start(Raven::CaptureScene(scene), [&](std::span<const std::byte> bytes)
			{
				seen.assign(bytes.begin(), bytes.end());
				Raven::Files::WriteAtomic(path, bytes);
			});
			RAVEN_CHECK(writer.IsBusy());
			bool threw = false;
			try
			{
				writer.Start(Raven::CaptureScene(scene), [](std::span<const std::byte>) {});
			}
			catch (const std::logic_error&)
			{
				threw = true;
			}
			RAVEN_CHECK(threw);
			const auto result = writer.Finish();
			RAVEN_CHECK(result && result->Error.empty() && result->Bytes == before.size());
			RAVEN_CHECK(!writer.IsBusy() && !writer.Take());
			RAVEN_CHECK(seen == before);

			Raven::ECS::Registry reopened;
			reopened.Register<Raven::ECS::TransformComponent>();
			reopened.Register<Raven::ECS::ParentComponent>();
			const auto file = Raven::SceneFile::Decode(Raven::Files::ReadBinary(path));
			Raven::Scene world(reopened);
			Raven::InstantiateScene(file, world);
			RAVEN_CHECK(Raven::CaptureScene(world).Encode() == before);
		}

		// A failed write is reported, and the writer takes the next one.
		SceneWriter writer(&workers);
		writer.Start(Raven::CaptureScene(scene), [](std::span<const std::byte>) { throw std::runtime_error("disk full"); });
		const auto failed = writer.Finish();
		RAVEN_CHECK(failed && failed->Error == "disk full");
		writer.Start(Raven::CaptureScene(scene), [](std::span<const std::byte>) {});
		RAVEN_CHECK(writer.Finish() && !writer.IsBusy());
	}

	void RecoveryLimits()
	{
		Folder folder;
		RecoveryStore store(folder.Path);
		const auto scene = AssetId::Generate();
		const auto other = AssetId::Generate();
		const auto start = Clock::now() - std::chrono::hours(24 * 20);
		// Seven copies at one-minute steps, five kept: the oldest two are replaced.
		for (int index = 0; index < 7; ++index)
			store.Write(scene, Bytes("copy " + std::to_string(index)), start + std::chrono::minutes(index), 5);
		auto copies = store.List(scene);
		RAVEN_CHECK(copies.size() == 5);
		RAVEN_CHECK(Raven::Files::ReadBinary(copies.front().Path) == Bytes("copy 2"));
		const auto newest = store.FindNewest(scene);
		RAVEN_CHECK(newest && Raven::Files::ReadBinary(newest->Path) == Bytes("copy 6"));
		RAVEN_CHECK(newest->Time == std::chrono::time_point_cast<std::chrono::milliseconds>(start + std::chrono::minutes(6)));

		// A copy at the same millisecond (or a clock set back) still sorts after the newest.
		store.Write(scene, Bytes("same time"), start + std::chrono::minutes(6), 5);
		RAVEN_CHECK(Raven::Files::ReadBinary(store.FindNewest(scene)->Path) == Bytes("same time"));
		RAVEN_CHECK(store.List(scene).size() == 5);
		// A copy still offered to the user is neither replaced nor counted.
		const auto offered = store.List(scene).front().Path;
		store.Write(scene, Bytes("newer"), start + std::chrono::minutes(7), 5, offered);
		RAVEN_CHECK(store.List(scene).size() == 6 && store.List(scene).front().Path == offered);
		store.Write(scene, Bytes("newest"), start + std::chrono::minutes(8), 5);
		RAVEN_CHECK(store.List(scene).size() == 5 && !std::filesystem::exists(offered));

		// Other files in a scene's folder are not copies and are left alone.
		Raven::Files::WriteAtomic(folder.Path / scene.ToString() / "notes.txt", Bytes("mine"));
		RAVEN_CHECK(store.List(scene).size() == 5);

		// The age limit removes old copies of every scene and keeps newer ones; a successful save removes the rest.
		store.Write(other, Bytes("recent"), Clock::now(), 5);
		RAVEN_CHECK(store.RemoveOlderThan(Clock::now() - std::chrono::days(14)) == 5);
		RAVEN_CHECK(store.List(scene).empty() && store.List(other).size() == 1);
		RAVEN_CHECK(std::filesystem::exists(folder.Path / scene.ToString() / "notes.txt"));
		RAVEN_CHECK(store.Remove(other) == 1);
		RAVEN_CHECK(!store.FindNewest(other) && !std::filesystem::exists(folder.Path / other.ToString()));

		// Without a folder there are no copies.
		RecoveryStore off;
		RAVEN_CHECK(!off.IsEnabled() && off.List(scene).empty() && off.RemoveOlderThan(Clock::now()) == 0);
	}
}

int main()
{
	return RavenTests::Run("EditorSavingTests", []
	{
		SaveAndReopen();
		RecoveryLimits();
	});
}
