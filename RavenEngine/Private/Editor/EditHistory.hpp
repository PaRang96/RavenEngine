#pragma once

#include "Raven/Core/Api.hpp"
#include "Raven/ECS/Component.hpp"
#include "Raven/ECS/Entity.hpp"
#include "Raven/ECS/Registry.hpp"
#include "Raven/Scene/SceneFile.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Raven
{
	class Scene;

	// What one editor command changes (docs/EditorDesign.md, section 3.2).
	enum class EditKind : std::uint8_t
	{
		SetComponent,     // a new value for a component the entity has
		AddComponent,
		RemoveComponent,
		CreateEntities,   // a captured subtree, with its IDs
		DestroyEntities,  // entities and their descendants; the history captures them
		SetParent,        // a new parent, or none
		Rename,           // a new label, or none
	};

	// One change, as the editor asks for it. Entities are named by EntityRef, never by Entity handles, so a command
	// still applies after its entity was destroyed and recreated by an undo. Component values are the component's bytes
	// in the running layout; the history turns them into scene-file records.
	struct EditCommand
	{
		EditKind Kind = EditKind::SetComponent;
		// The target; for DestroyEntities, every entity to destroy with its descendants.
		std::vector<ECS::EntityRef> Entities;
		// The component's type name, for the component kinds.
		std::string Component;
		// The new value (the component's size), for SetComponent and AddComponent.
		std::vector<std::byte> Value;
		// SetParent: the new parent; null detaches to the scene root.
		ECS::EntityRef Parent;
		// Rename: the new label; empty removes it.
		std::string Label;
		// CreateEntities: the entities to create with their IDs and components; parents are ParentComponent rows,
		// which may name an entity outside the subtree.
		std::shared_ptr<const SceneFile> Subtree;

		template<ECS::ComponentType T>
		static EditCommand Set(ECS::EntityRef entity, const T& value)
		{
			return WithValue(EditKind::SetComponent, entity, ECS::ComponentTraits<T>::Info.Name, &value, sizeof(T));
		}
		template<ECS::ComponentType T>
		static EditCommand Add(ECS::EntityRef entity, const T& value)
		{
			return WithValue(EditKind::AddComponent, entity, ECS::ComponentTraits<T>::Info.Name, &value, sizeof(T));
		}
		template<ECS::ComponentType T>
		static EditCommand Remove(ECS::EntityRef entity)
		{
			EditCommand command{ EditKind::RemoveComponent, { entity } };
			command.Component = ECS::ComponentTraits<T>::Info.Name;
			return command;
		}
		RAVEN_API static EditCommand Create(SceneFile subtree);
		// One entity without components under `parent` (or at the root); NewRef gives a fresh ID.
		RAVEN_API static EditCommand CreateEntity(ECS::EntityRef entity, std::string label = {}, ECS::EntityRef parent = {});
		RAVEN_API static EditCommand Destroy(std::vector<ECS::EntityRef> entities);
		RAVEN_API static EditCommand Reparent(ECS::EntityRef entity, ECS::EntityRef parent);
		RAVEN_API static EditCommand Rename(ECS::EntityRef entity, std::string label);
		RAVEN_API static EditCommand WithValue(EditKind kind, ECS::EntityRef entity, std::string_view component,
			const void* value, std::size_t size);
	};

	// A step's name for menus and notices: a string-table key and its arguments ("Move {0}", "Lantern_01"). Owned
	// strings, since the history outlives the frame that named the step.
	struct EditLabel
	{
		std::string Key;
		std::vector<std::string> Args;
	};

	// The one path for editor changes to the edited world (docs/EditorDesign.md, section 3.2): undo and redo, the
	// unsaved mark, and the list of values typed during play. Nothing else writes to the edited world.
	//
	// - Values are stored as scene-file records matched by field name, so an undo still applies after a game reload
	//   changed a layout: a field that vanished is skipped and logged once, a new field keeps its live value.
	// - A destroyed subtree is captured once and shared by its undo and redo; recreating it uses the same IDs, so
	//   references to it resolve again.
	// - Host-owned components (the parent link) change only through SetParent; transient ones are not edited.
	// - Oldest steps are dropped past the memory limit (64 MB); the newest step is always kept.
	//
	// Apply throws std::invalid_argument for a command that cannot apply (an entity the scene does not have, an
	// unregistered or host-owned component, a label in use), and nothing changes. Not callable while a view iterates.
	class EditHistory
	{
	public:
		static constexpr std::size_t DefaultMemoryLimit = 64u << 20;

		RAVEN_API explicit EditHistory(std::size_t memoryLimit = DefaultMemoryLimit);
		RAVEN_API ~EditHistory();
		EditHistory(const EditHistory&) = delete;
		EditHistory& operator=(const EditHistory&) = delete;

		// Edits `scene`, whose registry is `registry`, from now on, with an empty history; counts it as saved.
		RAVEN_API void Reset(Scene& scene, ECS::Registry& registry);
		// Forgets the scene and the history (the scene is about to be destroyed).
		RAVEN_API void Detach() noexcept;
		Scene* GetScene() const noexcept { return m_Scene; }

		// One undo step: a drag opens it on press and commits on release. Repeated SetComponent commands on the same
		// component inside an open step replace each other. A step left empty is discarded.
		RAVEN_API void Begin(EditLabel label);
		// Applies the command to the scene now. Outside an open step it is a step of its own, named by `label`.
		RAVEN_API void Apply(const EditCommand& command);
		RAVEN_API void Apply(const EditCommand& command, EditLabel label);
		RAVEN_API void Commit();
		// Reverts the open step (Esc during a drag).
		RAVEN_API void Cancel();
		bool IsOpen() const noexcept { return m_Open.has_value(); }

		// False when there is nothing to undo or redo. Undo with an open step cancels it.
		RAVEN_API bool Undo();
		RAVEN_API bool Redo();
		RAVEN_API const EditLabel* GetUndoLabel() const noexcept;
		RAVEN_API const EditLabel* GetRedoLabel() const noexcept;
		std::size_t GetUndoCount() const noexcept { return m_Position; }
		std::size_t GetRedoCount() const noexcept { return m_Steps.size() - m_Position; }
		std::size_t GetMemory() const noexcept { return m_Memory; }

		// The unsaved mark: the scene differs from the last save (or Reset) by the steps between them.
		RAVEN_API bool IsDirty() const noexcept;
		// The history position a capture taken now reflects (an open step excluded): a save that finishes later marks
		// this point, so edits made while it wrote stay unsaved.
		RAVEN_API std::uint64_t GetSavePoint() const noexcept;
		RAVEN_API void MarkSaved() noexcept;
		RAVEN_API void MarkSaved(std::uint64_t point) noexcept;
		// The scene differs from its file at every position, until a save (a recovered copy).
		RAVEN_API void MarkUnsaved() noexcept;

		// A value typed by hand during play (decision 5b): the inspector writes it to the play world itself and lists
		// it here, never in the history. A later value for the same field replaces the earlier one.
		struct PlayEdit
		{
			ECS::EntityRef Entity;
			// A single-row record holding only the typed field.
			SceneFile::Component Field;
		};
		RAVEN_API void RecordPlayEdit(ECS::EntityRef entity, const ECS::ComponentSchema& schema, std::string_view field,
			const void* value);
		const std::vector<PlayEdit>& GetPlayEdits() const noexcept { return m_PlayEdits; }
		// Applies every listed value to the edited world as one step and clears the list. Values for entities or
		// components the edited world does not have are skipped and logged. False when nothing applied.
		RAVEN_API bool KeepPlayEdits(EditLabel label);
		void DiscardPlayEdits() noexcept { m_PlayEdits.clear(); }

	private:
		struct Change
		{
			EditKind Kind = EditKind::SetComponent;
			std::uint64_t Entity = 0;
			// The component kinds: the value before and after (Add has no Before, Remove no After).
			std::shared_ptr<const SceneFile::Component> Before;
			std::shared_ptr<const SceneFile::Component> After;
			std::uint64_t OldParent = 0;
			std::uint64_t NewParent = 0;
			std::string OldLabel;
			std::string NewLabel;
			// Create and Destroy: the subtree and its roots (entities whose parent is outside it).
			std::shared_ptr<const SceneFile> Subtree;
			std::vector<std::uint64_t> Roots;
		};
		struct Step
		{
			EditLabel Label;
			std::vector<Change> Changes;
			std::uint64_t Serial = 0;
			std::size_t Memory = 0;
		};

		Scene& RequireScene() const;
		const ECS::ComponentSchema& RequireSchema(std::string_view type) const;
		const ECS::ComponentSchema* FindSchema(std::string_view type) const noexcept;
		Change Record(const EditCommand& command);
		void Forward(const Change& change);
		void Backward(const Change& change);
		void WriteRecord(std::uint64_t entity, const SceneFile::Component& record, bool add);
		void RemoveComponent(std::uint64_t entity, const std::string& type);
		void CreateSubtree(const SceneFile& subtree);
		void DestroyRoots(const std::vector<std::uint64_t>& roots);
		void Report(const std::string& message);
		void Push(Step step);
		static std::size_t MeasureChange(const Change& change) noexcept;

		Scene* m_Scene = nullptr;
		ECS::Registry* m_Registry = nullptr;
		std::size_t m_MemoryLimit;
		std::size_t m_Memory = 0;
		std::deque<Step> m_Steps;
		// Steps before this index are done; the rest can be redone.
		std::size_t m_Position = 0;
		std::optional<Step> m_Open;
		std::uint64_t m_NextSerial = 1;
		// The serial of the newest done step, or of the newest dropped one when every kept step is undone.
		std::uint64_t m_Base = 0;
		std::uint64_t m_Saved = 0;
		std::vector<PlayEdit> m_PlayEdits;
		std::set<std::string> m_Reported;
	};
}
