#include "Editor/EditHistory.hpp"

#include "Raven/Components/TransformComponent.hpp"
#include "Raven/Core/Log.hpp"
#include "Raven/Scene/Scene.hpp"
#include "ECS/FieldMatching.hpp"
#include "Scene/SceneCapture.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace Raven
{
	namespace
	{
		ECS::ComponentInfo InfoOf(const ECS::ComponentSchema& schema) noexcept
		{
			return { schema.Id, schema.Name, schema.Size, schema.Alignment, schema.LayoutHash };
		}

		// Copies every stored field that matches a registered one by name, old name and type over `value`, leaving the
		// other fields as they are: an undo restores what its step changed and nothing else. Entity handles are never
		// stored (records hold zeros for them), so the live ones stay.
		template<typename Report>
		void Overlay(const SceneFile::Component& record, const ECS::ComponentSchema& schema, std::byte* value,
			const Report& report)
		{
			const auto source = ECS::MatchSources(std::span<const SceneFile::Field>(record.Fields), schema,
				[](const SceneFile::Field& field) -> const std::string& { return field.Name; });
			std::vector<bool> used(record.Fields.size(), false);
			for (std::size_t index = 0; index < source.size(); ++index)
			{
				if (source[index] < 0)
					continue;
				const auto stored = static_cast<std::size_t>(source[index]);
				const auto& field = schema.Fields[index];
				used[stored] = true;
				if (!ECS::SameFieldType(record.Fields[stored], field))
				{
					report(record.Type + "::" + field.Name + " changed type; the step leaves it as it is");
					continue;
				}
				if (field.Kind != ECS::FieldKind::Entity)
					std::memcpy(value + field.Offset, record.Values.data() + record.FieldOffset(stored), field.Size);
			}
			for (std::size_t index = 0; index < record.Fields.size(); ++index)
				if (!used[index])
					report(record.Type + "::" + record.Fields[index].Name + " is no longer a field; the step skips it");
		}

		std::size_t MeasureRecord(const SceneFile::Component& record) noexcept
		{
			auto size = sizeof(record) + record.Type.size() + record.Values.size() + record.Entities.size() * sizeof(std::uint64_t);
			for (const auto& field : record.Fields)
				size += sizeof(field) + field.Name.size();
			return size;
		}

		EditLabel DefaultLabel(EditKind kind)
		{
			switch (kind)
			{
			case EditKind::SetComponent: return { "Change value" };
			case EditKind::AddComponent: return { "Add component" };
			case EditKind::RemoveComponent: return { "Remove component" };
			case EditKind::CreateEntities: return { "Create" };
			case EditKind::DestroyEntities: return { "Delete" };
			case EditKind::SetParent: return { "Change parent" };
			case EditKind::Rename: return { "Rename" };
			}
			return { "Edit" };
		}
	}

	EditCommand EditCommand::WithValue(EditKind kind, ECS::EntityRef entity, std::string_view component, const void* value,
		std::size_t size)
	{
		EditCommand command{ kind, { entity } };
		command.Component = component;
		const auto* bytes = static_cast<const std::byte*>(value);
		command.Value.assign(bytes, bytes + size);
		return command;
	}

	EditCommand EditCommand::Create(SceneFile subtree)
	{
		EditCommand command{ EditKind::CreateEntities };
		command.Subtree = std::make_shared<const SceneFile>(std::move(subtree));
		return command;
	}

	EditCommand EditCommand::CreateEntity(ECS::EntityRef entity, std::string label, ECS::EntityRef parent)
	{
		SceneFile subtree;
		subtree.Entities.push_back({ entity.Id, std::move(label) });
		if (!parent.IsNull())
		{
			ECS::ParentComponent link;
			link.Parent = parent;
			const ECS::ParentComponent defaults{};
			const auto schema = ECS::MakeComponentSchema(ECS::ComponentTraits<ECS::ParentComponent>::Info,
				std::as_bytes(std::span(&defaults, 1)));
			subtree.Components.push_back(CaptureRecord(schema, &link, entity.Id));
		}
		return Create(std::move(subtree));
	}

	EditCommand EditCommand::Destroy(std::vector<ECS::EntityRef> entities)
	{
		return { EditKind::DestroyEntities, std::move(entities) };
	}

	EditCommand EditCommand::Reparent(ECS::EntityRef entity, ECS::EntityRef parent)
	{
		EditCommand command{ EditKind::SetParent, { entity } };
		command.Parent = parent;
		return command;
	}

	EditCommand EditCommand::Rename(ECS::EntityRef entity, std::string label)
	{
		EditCommand command{ EditKind::Rename, { entity } };
		command.Label = std::move(label);
		return command;
	}

	EditHistory::EditHistory(std::size_t memoryLimit) : m_MemoryLimit(memoryLimit)
	{
	}

	EditHistory::~EditHistory() = default;

	void EditHistory::Reset(Scene& scene, ECS::Registry& registry)
	{
		Detach();
		m_Scene = &scene;
		m_Registry = &registry;
	}

	void EditHistory::Detach() noexcept
	{
		m_Scene = nullptr;
		m_Registry = nullptr;
		m_Steps.clear();
		m_Open.reset();
		m_Position = 0;
		m_Memory = 0;
		m_Base = 0;
		m_Saved = 0;
		m_Reported.clear();
	}

	Scene& EditHistory::RequireScene() const
	{
		if (!m_Scene)
			throw std::logic_error("The edit history has no scene");
		if (m_Registry->IsIterating())
			throw std::logic_error("The edited world cannot change while a view iterates");
		return *m_Scene;
	}

	const ECS::ComponentSchema* EditHistory::FindSchema(std::string_view type) const noexcept
	{
		for (const auto* schema : m_Registry->GetSchemas())
			if (MatchesSchema(type, *schema))
				return schema;
		return nullptr;
	}

	const ECS::ComponentSchema& EditHistory::RequireSchema(std::string_view type) const
	{
		const auto* schema = FindSchema(type);
		if (!schema)
			throw std::invalid_argument("Component " + std::string(type) + " is not registered");
		if (schema->Flags & ECS::ComponentIsTransient)
			throw std::invalid_argument("Component " + schema->Name + " is computed, not edited");
		if (schema->Flags & ECS::ComponentIsHostOwned)
			throw std::invalid_argument("Component " + schema->Name + " is written only by the host; use SetParent");
		return *schema;
	}

	void EditHistory::Report(const std::string& message)
	{
		if (m_Reported.insert(message).second)
			Log(LogLevel::Warning, "Edit history: " + message);
	}

	EditHistory::Change EditHistory::Record(const EditCommand& command)
	{
		auto& scene = RequireScene();
		Change change;
		change.Kind = command.Kind;
		const auto require = [&scene](ECS::EntityRef reference)
		{
			const auto entity = scene.Resolve(reference);
			if (entity.IsNull())
				throw std::invalid_argument("The edited scene has no entity with this ID");
			return entity;
		};
		const auto single = [&]
		{
			if (command.Entities.size() != 1)
				throw std::invalid_argument("This edit command names exactly one entity");
			change.Entity = command.Entities.front().Id;
			return require(command.Entities.front());
		};
		switch (command.Kind)
		{
		case EditKind::SetComponent:
		case EditKind::AddComponent:
		case EditKind::RemoveComponent:
		{
			const auto entity = single();
			const auto& schema = RequireSchema(command.Component);
			const auto* live = static_cast<const std::byte*>(std::as_const(*m_Registry).TryGetComponent(entity, InfoOf(schema)));
			if (command.Kind != EditKind::RemoveComponent && command.Value.size() != schema.Size)
				throw std::invalid_argument("The value's size does not match " + schema.Name);
			if ((command.Kind == EditKind::AddComponent) != (live == nullptr))
				throw std::invalid_argument(command.Kind == EditKind::AddComponent ?
					"The entity already has " + schema.Name : "The entity has no " + schema.Name);
			if (live)
				change.Before = std::make_shared<const SceneFile::Component>(CaptureRecord(schema, live, change.Entity));
			if (command.Kind != EditKind::RemoveComponent)
				change.After = std::make_shared<const SceneFile::Component>(
					CaptureRecord(schema, command.Value.data(), change.Entity));
			break;
		}
		case EditKind::CreateEntities:
		{
			if (!command.Subtree || command.Subtree->Entities.empty())
				throw std::invalid_argument("A create command needs entities");
			std::unordered_set<std::uint64_t> ids;
			for (const auto& entity : command.Subtree->Entities)
			{
				if (entity.Id == 0 || !ids.insert(entity.Id).second || !scene.Resolve({ entity.Id }).IsNull())
					throw std::invalid_argument("A created entity's ID is null, repeated or already in the scene");
				if (!entity.Label.empty() && !scene.FindEntity(entity.Label).IsNull())
					throw std::invalid_argument("Label " + entity.Label + " is already used");
				change.Roots.push_back(entity.Id);
			}
			change.Subtree = command.Subtree;
			break;
		}
		case EditKind::DestroyEntities:
		{
			if (command.Entities.empty())
				throw std::invalid_argument("A destroy command needs entities");
			std::vector<ECS::Entity> entities;
			for (const auto reference : command.Entities)
			{
				entities.push_back(require(reference));
				change.Roots.push_back(reference.Id);
			}
			change.Subtree = std::make_shared<const SceneFile>(CaptureEntities(scene, entities));
			break;
		}
		case EditKind::SetParent:
		{
			const auto entity = single();
			if (!command.Parent.IsNull())
				require(command.Parent);
			change.OldParent = scene.GetRef(scene.GetParent(entity)).Id;
			change.NewParent = command.Parent.Id;
			break;
		}
		case EditKind::Rename:
		{
			const auto entity = single();
			const auto holder = command.Label.empty() ? ECS::Entity{} : scene.FindEntity(command.Label);
			if (!holder.IsNull() && holder != entity)
				throw std::invalid_argument("Label " + command.Label + " is already used");
			change.OldLabel = scene.GetLabel(entity);
			change.NewLabel = command.Label;
			break;
		}
		}
		return change;
	}

	void EditHistory::WriteRecord(std::uint64_t id, const SceneFile::Component& record, bool add)
	{
		const auto* schema = FindSchema(record.Type);
		if (!schema)
		{
			Report(record.Type + " is no longer registered; the step skips it");
			return;
		}
		const auto entity = m_Scene->Resolve({ id });
		if (entity.IsNull())
		{
			Report("a step names an entity the scene no longer has; it is skipped");
			return;
		}
		const auto info = InfoOf(*schema);
		std::vector<std::byte> value = schema->Defaults;
		if (!add && !m_Registry->ReadComponent(entity, info, value.data()))
		{
			Report("a step changes " + schema->Name + " of an entity that no longer has it; it is skipped");
			return;
		}
		Overlay(record, *schema, value.data(), [this](const std::string& message) { Report(message); });
		if (add ? !m_Registry->AddComponent(entity, info, value.data()) : !m_Registry->WriteComponent(entity, info, value.data()))
			Report(schema->Name + " could not be " + (add ? "added" : "written") + "; the step skips it");
	}

	void EditHistory::RemoveComponent(std::uint64_t id, const std::string& type)
	{
		const auto* schema = FindSchema(type);
		const auto entity = m_Scene->Resolve({ id });
		if (schema && !entity.IsNull())
			m_Registry->RemoveComponent(entity, InfoOf(*schema));
	}

	void EditHistory::CreateSubtree(const SceneFile& subtree)
	{
		try
		{
			InstantiateScene(subtree, *m_Scene);
		}
		catch (const std::invalid_argument& error)
		{
			Report(std::string("entities could not be created again (") + error.what() + ")");
		}
	}

	void EditHistory::DestroyRoots(const std::vector<std::uint64_t>& roots)
	{
		// A root under another root is already gone when its turn comes.
		for (const auto id : roots)
			if (const auto entity = m_Scene->Resolve({ id }); !entity.IsNull())
				m_Scene->DestroyEntity(entity);
	}

	void EditHistory::Forward(const Change& change)
	{
		switch (change.Kind)
		{
		case EditKind::SetComponent: WriteRecord(change.Entity, *change.After, false); break;
		case EditKind::AddComponent: WriteRecord(change.Entity, *change.After, true); break;
		case EditKind::RemoveComponent: RemoveComponent(change.Entity, change.Before->Type); break;
		case EditKind::CreateEntities: CreateSubtree(*change.Subtree); break;
		case EditKind::DestroyEntities: DestroyRoots(change.Roots); break;
		case EditKind::SetParent:
		case EditKind::Rename:
		{
			const auto entity = m_Scene->Resolve({ change.Entity });
			if (entity.IsNull())
			{
				Report("a step names an entity the scene no longer has; it is skipped");
				break;
			}
			if (change.Kind == EditKind::Rename)
				m_Scene->SetLabel(entity, change.NewLabel);
			else
				m_Scene->SetParent(entity, m_Scene->Resolve({ change.NewParent }));
			break;
		}
		}
	}

	void EditHistory::Backward(const Change& change)
	{
		switch (change.Kind)
		{
		case EditKind::SetComponent: WriteRecord(change.Entity, *change.Before, false); break;
		case EditKind::AddComponent: RemoveComponent(change.Entity, change.After->Type); break;
		case EditKind::RemoveComponent: WriteRecord(change.Entity, *change.Before, true); break;
		case EditKind::CreateEntities: DestroyRoots(change.Roots); break;
		case EditKind::DestroyEntities: CreateSubtree(*change.Subtree); break;
		case EditKind::SetParent:
		case EditKind::Rename:
		{
			const auto entity = m_Scene->Resolve({ change.Entity });
			if (entity.IsNull())
			{
				Report("a step names an entity the scene no longer has; it is skipped");
				break;
			}
			if (change.Kind == EditKind::Rename)
				m_Scene->SetLabel(entity, change.OldLabel);
			else
				m_Scene->SetParent(entity, m_Scene->Resolve({ change.OldParent }));
			break;
		}
		}
	}

	void EditHistory::Begin(EditLabel label)
	{
		if (m_Open)
			throw std::logic_error("An edit step is already open");
		RequireScene();
		// Assigned rather than emplaced: Clang judges a nested struct with member defaults not default-constructible
		// inside its enclosing class, which rejects optional::emplace().
		m_Open = Step{};
		m_Open->Label = std::move(label);
	}

	void EditHistory::Apply(const EditCommand& command)
	{
		if (!m_Open)
		{
			Apply(command, DefaultLabel(command.Kind));
			return;
		}
		auto change = Record(command);
		Forward(change);
		auto& changes = m_Open->Changes;
		// A drag: the step keeps the first value before it and the newest after it. The search stops at any other
		// change of the same entity and at any create or destroy, so the order of changes stays right.
		if (change.Kind == EditKind::SetComponent)
			for (auto earlier = changes.rbegin(); earlier != changes.rend(); ++earlier)
			{
				if (earlier->Kind == EditKind::CreateEntities || earlier->Kind == EditKind::DestroyEntities)
					break;
				if (earlier->Entity != change.Entity)
					continue;
				if (earlier->Kind == EditKind::SetComponent && earlier->After->Type == change.After->Type)
				{
					earlier->After = std::move(change.After);
					return;
				}
				if (earlier->Kind != EditKind::SetComponent)
					break;
			}
		changes.push_back(std::move(change));
	}

	void EditHistory::Apply(const EditCommand& command, EditLabel label)
	{
		if (m_Open)
		{
			Apply(command);
			return;
		}
		Begin(std::move(label));
		try
		{
			Apply(command);
		}
		catch (...)
		{
			m_Open.reset();
			throw;
		}
		Commit();
	}

	void EditHistory::Commit()
	{
		if (!m_Open)
			return;
		auto step = std::move(*m_Open);
		m_Open.reset();
		if (!step.Changes.empty())
			Push(std::move(step));
	}

	void EditHistory::Cancel()
	{
		if (!m_Open)
			return;
		RequireScene();
		auto step = std::move(*m_Open);
		m_Open.reset();
		for (auto change = step.Changes.rbegin(); change != step.Changes.rend(); ++change)
			Backward(*change);
	}

	bool EditHistory::Undo()
	{
		if (m_Open)
		{
			const bool changed = !m_Open->Changes.empty();
			Cancel();
			return changed;
		}
		if (m_Position == 0)
			return false;
		RequireScene();
		const auto& step = m_Steps[m_Position - 1];
		for (auto change = step.Changes.rbegin(); change != step.Changes.rend(); ++change)
			Backward(*change);
		--m_Position;
		return true;
	}

	bool EditHistory::Redo()
	{
		if (m_Open || m_Position == m_Steps.size())
			return false;
		RequireScene();
		for (const auto& change : m_Steps[m_Position].Changes)
			Forward(change);
		++m_Position;
		return true;
	}

	const EditLabel* EditHistory::GetUndoLabel() const noexcept
	{
		return m_Position == 0 ? nullptr : &m_Steps[m_Position - 1].Label;
	}

	const EditLabel* EditHistory::GetRedoLabel() const noexcept
	{
		return m_Position == m_Steps.size() ? nullptr : &m_Steps[m_Position].Label;
	}

	bool EditHistory::IsDirty() const noexcept
	{
		if (m_Open && !m_Open->Changes.empty())
			return true;
		return (m_Position == 0 ? m_Base : m_Steps[m_Position - 1].Serial) != m_Saved;
	}

	std::uint64_t EditHistory::GetSavePoint() const noexcept
	{
		return m_Position == 0 ? m_Base : m_Steps[m_Position - 1].Serial;
	}

	void EditHistory::MarkSaved() noexcept
	{
		m_Saved = GetSavePoint();
	}

	void EditHistory::MarkSaved(std::uint64_t point) noexcept
	{
		m_Saved = point;
	}

	void EditHistory::MarkUnsaved() noexcept
	{
		// Serials count up from 1 and never reach this.
		m_Saved = ~std::uint64_t{ 0 };
	}

	std::size_t EditHistory::MeasureChange(const Change& change) noexcept
	{
		auto size = sizeof(change) + change.OldLabel.size() + change.NewLabel.size() +
			change.Roots.size() * sizeof(std::uint64_t);
		if (change.Before)
			size += MeasureRecord(*change.Before);
		if (change.After)
			size += MeasureRecord(*change.After);
		if (change.Subtree)
		{
			size += sizeof(SceneFile);
			for (const auto& entity : change.Subtree->Entities)
				size += sizeof(entity) + entity.Label.size();
			for (const auto& component : change.Subtree->Components)
				size += MeasureRecord(component);
		}
		return size;
	}

	void EditHistory::Push(Step step)
	{
		// A new step ends the redo branch.
		for (auto index = m_Position; index < m_Steps.size(); ++index)
			m_Memory -= m_Steps[index].Memory;
		m_Steps.erase(m_Steps.begin() + static_cast<std::ptrdiff_t>(m_Position), m_Steps.end());
		step.Serial = m_NextSerial++;
		step.Memory = sizeof(Step);
		for (const auto& change : step.Changes)
			step.Memory += MeasureChange(change);
		m_Memory += step.Memory;
		m_Steps.push_back(std::move(step));
		m_Position = m_Steps.size();
		while (m_Memory > m_MemoryLimit && m_Steps.size() > 1)
		{
			m_Memory -= m_Steps.front().Memory;
			m_Base = m_Steps.front().Serial;
			m_Steps.pop_front();
			--m_Position;
		}
	}

	void EditHistory::RecordPlayEdit(ECS::EntityRef entity, const ECS::ComponentSchema& schema, std::string_view field,
		const void* value)
	{
		const auto found = std::find_if(schema.Fields.begin(), schema.Fields.end(),
			[field](const ECS::FieldSchema& candidate) { return candidate.Name == field; });
		if (found == schema.Fields.end() || found->Kind == ECS::FieldKind::Entity)
			throw std::invalid_argument(schema.Name + " has no editable field " + std::string(field));
		PlayEdit edit{ entity };
		edit.Field.Type = schema.Name;
		edit.Field.LayoutHash = schema.LayoutHash;
		edit.Field.Fields.push_back({ found->Name, found->Kind, found->Flags, found->Extent, found->Tag, found->Size });
		edit.Field.Entities.push_back(entity.Id);
		const auto* bytes = static_cast<const std::byte*>(value) + found->Offset;
		edit.Field.Values.assign(bytes, bytes + found->Size);
		const auto same = std::find_if(m_PlayEdits.begin(), m_PlayEdits.end(), [&edit](const PlayEdit& listed)
		{
			return listed.Entity.Id == edit.Entity.Id && listed.Field.Type == edit.Field.Type &&
				listed.Field.Fields.front().Name == edit.Field.Fields.front().Name;
		});
		if (same != m_PlayEdits.end())
			*same = std::move(edit);
		else
			m_PlayEdits.push_back(std::move(edit));
	}

	bool EditHistory::KeepPlayEdits(EditLabel label)
	{
		auto edits = std::move(m_PlayEdits);
		m_PlayEdits.clear();
		if (edits.empty())
			return false;
		auto& scene = RequireScene();
		const bool joined = m_Open.has_value();
		if (!joined)
			Begin(std::move(label));
		bool applied = false;
		for (const auto& edit : edits)
		{
			const auto* schema = FindSchema(edit.Field.Type);
			const auto entity = scene.Resolve(edit.Entity);
			std::vector<std::byte> value(schema ? schema->Size : 0);
			if (!schema || entity.IsNull() || !m_Registry->ReadComponent(entity, InfoOf(*schema), value.data()))
			{
				Log(LogLevel::Warning, "Edit history: a value typed during play for " + edit.Field.Type + "::" +
					edit.Field.Fields.front().Name + " has no component in the edited scene; it is not kept");
				continue;
			}
			Overlay(edit.Field, *schema, value.data(), [this](const std::string& message) { Report(message); });
			Apply(EditCommand::WithValue(EditKind::SetComponent, edit.Entity, schema->Name, value.data(), value.size()));
			applied = true;
		}
		if (!joined)
			Commit();
		return applied;
	}
}
