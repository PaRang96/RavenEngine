// Guards the editor's one recorded path for changes (docs/EditorDesign.md, section 3.2, T14), which M10's panels and
// every later editing tool build on: for each command kind, do, undo and redo give byte-identical captures; undo after
// a destroy restores the same IDs and references; grouped steps, drags, cancel, the unsaved mark, the memory limit and
// the list of values typed during play.

#include "Editor/EditHistory.hpp"

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/Scene.hpp"
#include "Raven/Scene/SceneFile.hpp"
#include "Support/Check.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace RavenTests
{
	struct Tracker : Raven::ECS::Component
	{
		Raven::ECS::EntityRef Target;
		std::uint32_t Count = 0;
		float Range = 1.0f;
		RAVEN_COMPONENT(RavenTests::Tracker, Target, Count, Range);
	};

	struct Tag : Raven::ECS::Component
	{
		std::uint32_t Value = 0;
		RAVEN_COMPONENT(RavenTests::Tag, Value);
	};
}

namespace
{
	using Raven::EditCommand;
	using Raven::EditHistory;
	using Raven::Scene;
	using Raven::ECS::EntityRef;
	using Raven::ECS::ParentComponent;
	using Raven::ECS::Registry;
	using Raven::ECS::TransformComponent;
	using RavenTests::Tag;
	using RavenTests::Tracker;

	Tag MakeTag(std::uint32_t value)
	{
		Tag tag;
		tag.Value = value;
		return tag;
	}

	Tracker MakeTracker(EntityRef target, std::uint32_t count)
	{
		Tracker tracker;
		tracker.Target = target;
		tracker.Count = count;
		return tracker;
	}

	struct World
	{
		Registry Entities;
		Scene Edited{ Entities };
		EditHistory History;
		EntityRef Root, Child, Watcher;

		explicit World(std::size_t memoryLimit = EditHistory::DefaultMemoryLimit) : History(memoryLimit)
		{
			Entities.Register<TransformComponent>();
			Entities.Register<ParentComponent>();
			Entities.Register<Tracker>();
			Entities.Register<Tag>();
			const auto root = Edited.CreateEntity("Root");
			const auto child = Edited.CreateEntity("Child");
			const auto watcher = Edited.CreateEntity("Watcher");
			TransformComponent transform;
			transform.Position = { 1.0f, 2.0f, 3.0f };
			Entities.Add(root, transform);
			transform.Scale = { 2.0f, 2.0f, 2.0f };
			Entities.Add(child, transform);
			Entities.Add(child, MakeTag(5));
			Edited.SetParent(child, root);
			Root = Edited.GetRef(root);
			Child = Edited.GetRef(child);
			Watcher = Edited.GetRef(watcher);
			Entities.Add(watcher, MakeTracker(Child, 3));
			History.Reset(Edited, Entities);
		}

		std::vector<std::byte> Bytes() const { return Raven::CaptureScene(Edited).Encode(); }
	};

	TransformComponent Moved(float x)
	{
		TransformComponent transform;
		transform.Position = { x, 0.5f, -1.0f };
		return transform;
	}

	// Applies one command as its own step; then undo and redo must give back each capture exactly.
	void RoundTrip(World& world, const EditCommand& command)
	{
		const auto before = world.Bytes();
		world.History.Apply(command);
		const auto after = world.Bytes();
		RAVEN_CHECK(after != before);
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == before);
		RAVEN_CHECK(world.History.Redo());
		RAVEN_CHECK(world.Bytes() == after);
	}

	void EveryKind()
	{
		World world;
		RoundTrip(world, EditCommand::Set(world.Root, Moved(4.0f)));
		RoundTrip(world, EditCommand::Add(world.Root, MakeTag(9)));
		RoundTrip(world, EditCommand::Remove<Tag>(world.Child));
		RoundTrip(world, EditCommand::CreateEntity(world.Edited.NewRef(), "Lantern", world.Root));
		RoundTrip(world, EditCommand::Reparent(world.Child, {}));
		RoundTrip(world, EditCommand::Reparent(world.Watcher, world.Root));
		RoundTrip(world, EditCommand::Rename(world.Root, "Base"));
		RoundTrip(world, EditCommand::Destroy({ world.Root }));
		RAVEN_CHECK(world.History.GetUndoCount() == 8);
	}

	void DestroyKeepsIdsAndReferences()
	{
		World world;
		const auto before = world.Bytes();
		world.History.Apply(EditCommand::Destroy({ world.Root, world.Child }));
		RAVEN_CHECK(world.Edited.Resolve(world.Root).IsNull() && world.Edited.Resolve(world.Child).IsNull());
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == before);
		const auto root = world.Edited.Resolve(world.Root);
		const auto child = world.Edited.Resolve(world.Child);
		RAVEN_CHECK(!root.IsNull() && !child.IsNull());
		RAVEN_CHECK(world.Edited.GetParent(child) == root);
		RAVEN_CHECK(world.Edited.FindEntity("Child") == child);
		const auto* tracker = world.Edited.FindComponent<Tracker>(world.Edited.Resolve(world.Watcher));
		RAVEN_CHECK(tracker && world.Edited.Resolve(tracker->Target) == child);
	}

	void StepsDragsAndCancel()
	{
		World world;
		const auto start = world.Bytes();
		// One step for two changes.
		world.History.Begin({ "Move {0}", { "Root" } });
		world.History.Apply(EditCommand::Set(world.Root, Moved(1.0f)));
		world.History.Apply(EditCommand::Set(world.Child, Moved(2.0f)));
		world.History.Commit();
		RAVEN_CHECK(world.History.GetUndoCount() == 1 && world.History.GetUndoLabel()->Args.front() == "Root");
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == start);
		RAVEN_CHECK(world.History.Redo());
		const auto grouped = world.Bytes();

		// A drag of two entities: repeated values replace each other, and one undo gives back the start.
		world.History.Begin({ "Move" });
		for (int frame = 0; frame < 20; ++frame)
		{
			world.History.Apply(EditCommand::Set(world.Root, Moved(static_cast<float>(frame))));
			world.History.Apply(EditCommand::Set(world.Child, Moved(-static_cast<float>(frame))));
		}
		world.History.Commit();
		RAVEN_CHECK(world.History.GetUndoCount() == 2);
		const auto dragged = world.Bytes();
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == grouped);
		RAVEN_CHECK(world.History.Redo());
		RAVEN_CHECK(world.Bytes() == dragged);

		// Esc during a drag, and undo while a step is open, revert only the open step.
		world.History.Begin({ "Move" });
		world.History.Apply(EditCommand::Set(world.Root, Moved(50.0f)));
		world.History.Cancel();
		RAVEN_CHECK(world.Bytes() == dragged && world.History.GetUndoCount() == 2);
		world.History.Begin({ "Move" });
		world.History.Apply(EditCommand::Set(world.Root, Moved(60.0f)));
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == dragged && !world.History.IsOpen() && world.History.GetUndoCount() == 2);

		// Commands that cannot apply throw and change nothing.
		RAVEN_CHECK_THROWS(world.History.Apply(EditCommand::Rename(world.Child, "Root")));
		RAVEN_CHECK_THROWS(world.History.Apply(EditCommand::CreateEntity(world.Root)));
		RAVEN_CHECK_THROWS(world.History.Apply(EditCommand::Add(world.Child, Tag{})));
		RAVEN_CHECK_THROWS(world.History.Apply(EditCommand::Set(world.Child, ParentComponent{})));
		RAVEN_CHECK(world.Bytes() == dragged && world.History.GetUndoCount() == 2 && world.History.GetRedoCount() == 0);
	}

	void UnsavedMark()
	{
		World world;
		RAVEN_CHECK(!world.History.IsDirty());
		world.History.Apply(EditCommand::Set(world.Root, Moved(1.0f)));
		RAVEN_CHECK(world.History.IsDirty());
		world.History.Undo();
		RAVEN_CHECK(!world.History.IsDirty());
		world.History.Redo();
		world.History.MarkSaved();
		RAVEN_CHECK(!world.History.IsDirty());
		world.History.Undo();
		RAVEN_CHECK(world.History.IsDirty());
		// A new step drops the redo branch holding the saved state: nothing returns to it.
		world.History.Apply(EditCommand::Rename(world.Root, "Base"));
		RAVEN_CHECK(world.History.IsDirty());
		world.History.Undo();
		RAVEN_CHECK(world.History.IsDirty());

		// A save that finishes later marks the point its capture reflected (docs/EditorDesign.md, F8): an edit made
		// while it wrote stays unsaved, and undoing that edit returns to the saved state.
		World later;
		const auto captured = later.History.GetSavePoint();
		later.History.Apply(EditCommand::Set(later.Root, Moved(2.0f)));
		later.History.MarkSaved(captured);
		RAVEN_CHECK(later.History.IsDirty());
		later.History.Undo();
		RAVEN_CHECK(!later.History.IsDirty());
		// A recovered copy differs from the file at every position until a save.
		later.History.MarkUnsaved();
		RAVEN_CHECK(later.History.IsDirty());
		later.History.Redo();
		later.History.Undo();
		RAVEN_CHECK(later.History.IsDirty());
		later.History.MarkSaved();
		RAVEN_CHECK(!later.History.IsDirty());
	}

	// Exit item 2 (docs/EditorDesign.md, section 8): one hundred mixed steps undo and redo to byte-identical captures.
	// The steps come from a fixed seed, over entities created and destroyed along the way.
	void HundredMixedSteps()
	{
		World world;
		std::vector<EntityRef> refs{ world.Root, world.Child, world.Watcher };
		std::uint32_t seed = 0x5eed1234u;
		const auto next = [&](std::uint32_t count)
		{
			seed = seed * 1664525u + 1013904223u;
			return (seed >> 8) % count;
		};
		std::vector<std::vector<std::byte>> captures{ world.Bytes() };
		std::uint32_t kinds[6]{};
		for (std::uint32_t step = 0; step < 100; ++step)
		{
			// Destroying a parent destroys its children: only references that still resolve are used.
			std::erase_if(refs, [&](EntityRef ref) { return world.Edited.Resolve(ref).IsNull(); });
			const auto pick = refs[next(static_cast<std::uint32_t>(refs.size()))];
			const auto entity = world.Edited.Resolve(pick);
			const auto kind = next(refs.size() > 3 ? 6 : 5);
			++kinds[kind];
			switch (kind)
			{
			case 0:
				if (world.Edited.FindComponent<TransformComponent>(entity))
					world.History.Apply(EditCommand::Set(pick, Moved(static_cast<float>(step))));
				else
					world.History.Apply(EditCommand::Add(pick, Moved(static_cast<float>(step))));
				break;
			case 1:
				if (world.Edited.FindComponent<Tag>(entity))
					world.History.Apply(next(2) == 0 ? EditCommand::Set(pick, MakeTag(step)) : EditCommand::Remove<Tag>(pick));
				else
					world.History.Apply(EditCommand::Add(pick, MakeTag(step)));
				break;
			case 2:
			{
				const auto created = world.Edited.NewRef();
				world.History.Apply(EditCommand::CreateEntity(created, "Made" + std::to_string(step),
					next(2) == 0 ? pick : EntityRef{}));
				refs.push_back(created);
				break;
			}
			case 3:
			{
				// A parent that is not the entity or one of its descendants, or none.
				auto parent = refs[next(static_cast<std::uint32_t>(refs.size()))];
				for (auto walk = world.Edited.Resolve(parent); !walk.IsNull(); walk = world.Edited.GetParent(walk))
					if (walk == entity)
					{
						parent = {};
						break;
					}
				world.History.Apply(EditCommand::Reparent(pick, parent));
				break;
			}
			case 4:
				world.History.Apply(EditCommand::Rename(pick, "Named" + std::to_string(step)));
				break;
			default:
				world.History.Apply(EditCommand::Destroy({ pick }));
				break;
			}
			captures.push_back(world.Bytes());
		}
		RAVEN_CHECK(world.History.GetUndoCount() == 100);
		// The seed reaches every kind, destroys included.
		for (const auto count : kinds)
			RAVEN_CHECK(count > 0);
		for (std::size_t index = captures.size() - 1; index > 0; --index)
		{
			RAVEN_CHECK(world.History.Undo());
			RAVEN_CHECK(world.Bytes() == captures[index - 1]);
		}
		for (std::size_t index = 1; index < captures.size(); ++index)
		{
			RAVEN_CHECK(world.History.Redo());
			RAVEN_CHECK(world.Bytes() == captures[index]);
		}
	}

	void MemoryLimit()
	{
		World world(4096);
		for (int step = 0; step < 100; ++step)
			world.History.Apply(EditCommand::Set(world.Root, Moved(static_cast<float>(step))));
		RAVEN_CHECK(world.History.GetMemory() <= 4096);
		RAVEN_CHECK(world.History.GetUndoCount() > 1 && world.History.GetUndoCount() < 100);
		while (world.History.Undo())
		{
		}
		// The oldest steps were dropped: the start is out of reach and the scene stays unsaved.
		const auto* transform = world.Edited.FindComponent<TransformComponent>(world.Edited.Resolve(world.Root));
		RAVEN_CHECK(transform && transform->Position.Y == 0.5f && world.History.IsDirty());
	}

	void PlayEdits()
	{
		World world;
		const auto start = world.Bytes();
		const auto* schema = world.Entities.FindSchema(Raven::ECS::ComponentTraits<TransformComponent>::Info.Id);
		RAVEN_CHECK(schema != nullptr);
		if (!schema)
			return;
		// Typed during play: the newest value of a field wins; nothing enters the history.
		auto typed = Moved(7.0f);
		world.History.RecordPlayEdit(world.Child, *schema, "Position", &typed);
		typed.Position.X = 8.0f;
		typed.Scale = { 3.0f, 3.0f, 3.0f };
		world.History.RecordPlayEdit(world.Child, *schema, "Position", &typed);
		world.History.RecordPlayEdit(world.Child, *schema, "Scale", &typed);
		RAVEN_CHECK(world.History.GetPlayEdits().size() == 2 && world.History.GetUndoCount() == 0);
		RAVEN_CHECK_THROWS(world.History.RecordPlayEdit(world.Child, *schema, "Missing", &typed));

		// Keeping them is one step on the edited world, and only the typed fields change.
		RAVEN_CHECK(world.History.KeepPlayEdits({ "Keep values from play" }));
		RAVEN_CHECK(world.History.GetPlayEdits().empty() && world.History.GetUndoCount() == 1);
		const auto* transform = world.Edited.FindComponent<TransformComponent>(world.Edited.Resolve(world.Child));
		RAVEN_CHECK(transform && transform->Position.X == 8.0f && transform->Scale.Y == 3.0f &&
			transform->Rotation.X == 0.0f);
		RAVEN_CHECK(world.History.Undo());
		RAVEN_CHECK(world.Bytes() == start);
	}
}

int main()
{
	return RavenTests::Run("EditHistoryTests", []
	{
		EveryKind();
		DestroyKeepsIdsAndReferences();
		StepsDragsAndCancel();
		UnsavedMark();
		HundredMixedSteps();
		MemoryLimit();
		PlayEdits();
	});
}
