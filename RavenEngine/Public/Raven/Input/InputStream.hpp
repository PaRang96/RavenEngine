#pragma once

#include "Raven/ECS/Component.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace Raven
{
	// The simulation's only door for player input (docs/GameServicesDesign.md, FD-47). Controllers
	// (Control or Update systems) emit records; fixed-step systems read the records of their tick.
	// Mapped actions travel the same way: SystemContext::Actions in a fixed step is the action
	// snapshot of that tick, the stream's default record.
	//
	// Records are values of component types and follow component rules. They name entities only by
	// EntityRef, never by Entity handles, so a record means the same thing in another run or on
	// another machine. A record emitted in a frame reaches that frame's first fixed step, or the next
	// one when the frame has none. Records still waiting when the game module is replaced are
	// dropped (at most one tick of input). AI does not emit records: it acts inside the fixed step.
	// Continuous intent (steering, aim) must therefore be latched in a component by the fixed step,
	// or read from Actions: a frame's later catch-up steps see no record (Arena's CraftInputComponent).
	class InputStream
	{
	public:
		struct Record
		{
			std::uint64_t Type = 0;
			std::uint64_t LayoutHash = 0;
			std::uint8_t Player = 0;
			const std::byte* Data = nullptr;
		};

		template<ECS::ComponentType T>
		void Emit(const T& record, std::uint8_t player = 0)
		{
			static_assert(!NamesEntityHandles<T>(), "Input records name entities by EntityRef, not Entity");
			Push(ECS::ComponentTraits<T>::Info, &record, player);
		}

		// Calls `visit(const T&, player)` for each record of type T in this tick, in emission order.
		template<ECS::ComponentType T, typename Visit>
		void ForEach(Visit&& visit) const
		{
			const auto& info = ECS::ComponentTraits<T>::Info;
			for (const auto& record : GetRecords(info.Id))
			{
				if (record.LayoutHash != info.LayoutHash)
					continue;
				T value;
				std::memcpy(static_cast<void*>(&value), record.Data, sizeof(T));
				visit(static_cast<const T&>(value), record.Player);
			}
		}

		// The fixed tick being simulated, counted from the start of the scene; the next tick in
		// other phases.
		virtual std::uint64_t GetTick() const noexcept = 0;

	protected:
		~InputStream() = default;
		virtual void Push(const ECS::ComponentInfo& info, const void* record, std::uint8_t player) = 0;
		// The tick's records of one type, in emission order.
		virtual std::span<const Record> GetRecords(std::uint64_t type) const noexcept = 0;

	private:
		template<ECS::ComponentType T>
		static consteval bool NamesEntityHandles()
		{
			for (const auto& field : ECS::ComponentTraits<T>::FieldTable)
				if (field.Kind == ECS::FieldKind::Entity)
					return true;
			return false;
		}
	};
}
