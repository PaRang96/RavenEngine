#pragma once

#include "Raven/Core/DataError.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Raven
{
	class DataValue;

	enum class DataKind : std::uint8_t
	{
		Null,
		Bool,
		// A whole number in the int64 range.
		Int,
		// A whole number above the int64 range; smaller non-negative numbers are always Int.
		UInt,
		Double,
		String,
		Array,
		Object,
	};

	// The name of a kind in error messages ("a number", "an object").
	inline std::string_view DescribeDataKind(DataKind kind) noexcept;

	// An object of a data tree (docs/DataFormats.md, section 5): keys are unique and keep their order,
	// so a file reads and writes back in the same order. Small objects search their entries; larger
	// ones keep an index.
	class DataObject
	{
	public:
		using Entry = std::pair<std::string, DataValue>;

		DataObject() = default;
		DataObject(const DataObject& other);
		DataObject(DataObject&& other) noexcept = default;
		DataObject& operator=(const DataObject& other);
		DataObject& operator=(DataObject&& other) noexcept = default;
		~DataObject() = default;

		std::size_t Size() const noexcept;
		bool Empty() const noexcept;
		void Reserve(std::size_t count);
		const DataValue* Find(std::string_view key) const;
		DataValue* Find(std::string_view key);
		// Replaces the value of an existing key in place, or adds the key last.
		DataValue& Set(std::string key, DataValue value);
		// Removes `key`, keeping the order of the others. False when it was absent.
		bool Remove(std::string_view key);
		std::span<const Entry> Entries() const noexcept;
		std::vector<Entry>::const_iterator begin() const noexcept;
		std::vector<Entry>::const_iterator end() const noexcept;
		// Equal keys and values in the same order.
		bool operator==(const DataObject& other) const;

	private:
		struct KeyHash
		{
			using is_transparent = void;
			std::size_t operator()(std::string_view key) const noexcept { return std::hash<std::string_view>{}(key); }
		};
		using Index = std::unordered_map<std::string, std::size_t, KeyHash, std::equal_to<>>;

		// Past this many entries a key search costs more than keeping an index of the keys.
		static constexpr std::size_t IndexThreshold = 16;

		std::size_t IndexOf(std::string_view key) const;
		void RebuildIndex();

		std::vector<Entry> m_Entries;
		// Only past IndexThreshold: an empty map still allocates on some standard libraries, and most
		// objects in a table are small.
		std::unique_ptr<Index> m_Index;
	};

	// One value of a tree-shaped data file (JSON now; XML later; docs/DataFormats.md, section 5).
	// Reads come in two forms: Try* returns nothing when the value has another kind, and As* throws a
	// DataError naming both kinds. Whole numbers are never read from a Double, so 1.5 in a count is a
	// mistake rather than a silent 1; Double reads accept whole numbers.
	class DataValue
	{
	public:
		using Array = std::vector<DataValue>;

		DataValue() = default;
		DataValue(std::nullptr_t) {}
		DataValue(bool value) : m_Value(value) {}
		template<std::integral T>
			requires(!std::same_as<T, bool> && !std::same_as<T, char>)
		DataValue(T value)
		{
			if constexpr (std::is_signed_v<T>)
				m_Value = static_cast<std::int64_t>(value);
			else if (static_cast<std::uint64_t>(value) <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
				m_Value = static_cast<std::int64_t>(value);
			else
				m_Value = static_cast<std::uint64_t>(value);
		}
		DataValue(double value) : m_Value(value) {}
		DataValue(std::string value) : m_Value(std::move(value)) {}
		DataValue(std::string_view value) : m_Value(std::string(value)) {}
		DataValue(const char* value) : m_Value(std::string(value)) {}
		DataValue(Array value) : m_Value(std::move(value)) {}
		DataValue(DataObject value) : m_Value(std::move(value)) {}

		DataKind Kind() const noexcept { return static_cast<DataKind>(m_Value.index()); }
		bool IsNull() const noexcept { return Kind() == DataKind::Null; }

		std::optional<bool> TryBool() const noexcept
		{
			if (const auto* value = std::get_if<bool>(&m_Value)) return *value;
			return std::nullopt;
		}

		std::optional<std::int64_t> TryInt() const noexcept
		{
			if (const auto* value = std::get_if<std::int64_t>(&m_Value)) return *value;
			return std::nullopt;
		}

		std::optional<std::uint64_t> TryUInt() const noexcept
		{
			if (const auto* value = std::get_if<std::int64_t>(&m_Value); value && *value >= 0)
				return static_cast<std::uint64_t>(*value);
			if (const auto* value = std::get_if<std::uint64_t>(&m_Value)) return *value;
			return std::nullopt;
		}

		std::optional<double> TryDouble() const noexcept
		{
			if (const auto* value = std::get_if<double>(&m_Value)) return *value;
			if (const auto* value = std::get_if<std::int64_t>(&m_Value)) return static_cast<double>(*value);
			if (const auto* value = std::get_if<std::uint64_t>(&m_Value)) return static_cast<double>(*value);
			return std::nullopt;
		}

		const std::string* TryString() const noexcept { return std::get_if<std::string>(&m_Value); }
		const Array* TryArray() const noexcept { return std::get_if<Array>(&m_Value); }
		Array* TryArray() noexcept { return std::get_if<Array>(&m_Value); }
		const DataObject* TryObject() const noexcept { return std::get_if<DataObject>(&m_Value); }
		DataObject* TryObject() noexcept { return std::get_if<DataObject>(&m_Value); }

		bool AsBool() const { return Expect(TryBool(), "true or false"); }
		std::int64_t AsInt() const { return Expect(TryInt(), "a whole number"); }
		std::uint64_t AsUInt() const { return Expect(TryUInt(), "a whole number of zero or more"); }
		double AsDouble() const { return Expect(TryDouble(), "a number"); }
		const std::string& AsString() const { return *Expect(TryString(), "a string"); }
		const Array& AsArray() const { return *Expect(TryArray(), "an array"); }
		const DataObject& AsObject() const { return *Expect(TryObject(), "an object"); }

		// A member of an object; nothing when this is not an object or lacks the key.
		const DataValue* Find(std::string_view key) const
		{
			const auto* object = TryObject();
			return object ? object->Find(key) : nullptr;
		}

		bool operator==(const DataValue& other) const = default;

	private:
		template<typename T>
		T Expect(T value, std::string_view expected) const
		{
			if (!value)
				throw DataError("Expected " + std::string(expected) + ", found " +
					std::string(DescribeDataKind(Kind())));
			return value;
		}

		template<typename T>
		T Expect(std::optional<T> value, std::string_view expected) const
		{
			if (!value)
				throw DataError("Expected " + std::string(expected) + ", found " +
					std::string(DescribeDataKind(Kind())));
			return *value;
		}

		// Order matches DataKind.
		std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double, std::string, Array, DataObject> m_Value;
	};

	inline std::string_view DescribeDataKind(DataKind kind) noexcept
	{
		switch (kind)
		{
		case DataKind::Null: return "null";
		case DataKind::Bool: return "true or false";
		case DataKind::Int:
		case DataKind::UInt: return "a whole number";
		case DataKind::Double: return "a number";
		case DataKind::String: return "a string";
		case DataKind::Array: return "an array";
		case DataKind::Object: return "an object";
		}
		return "an unknown value";
	}

	inline std::size_t DataObject::Size() const noexcept { return m_Entries.size(); }
	inline bool DataObject::Empty() const noexcept { return m_Entries.empty(); }
	// Defined after DataValue: reserving needs the complete entry type.
	inline void DataObject::Reserve(std::size_t count) { m_Entries.reserve(count); }
	inline std::span<const DataObject::Entry> DataObject::Entries() const noexcept { return m_Entries; }
	inline std::vector<DataObject::Entry>::const_iterator DataObject::begin() const noexcept { return m_Entries.begin(); }
	inline std::vector<DataObject::Entry>::const_iterator DataObject::end() const noexcept { return m_Entries.end(); }

	inline DataObject::DataObject(const DataObject& other) : m_Entries(other.m_Entries)
	{
		RebuildIndex();
	}

	inline DataObject& DataObject::operator=(const DataObject& other)
	{
		if (this != &other)
		{
			m_Entries = other.m_Entries;
			RebuildIndex();
		}
		return *this;
	}

	inline std::size_t DataObject::IndexOf(std::string_view key) const
	{
		if (m_Index)
		{
			const auto found = m_Index->find(key);
			return found == m_Index->end() ? m_Entries.size() : found->second;
		}
		for (std::size_t index = 0; index < m_Entries.size(); ++index)
			if (m_Entries[index].first == key)
				return index;
		return m_Entries.size();
	}

	inline void DataObject::RebuildIndex()
	{
		m_Index.reset();
		if (m_Entries.size() <= IndexThreshold)
			return;
		m_Index = std::make_unique<Index>();
		m_Index->reserve(m_Entries.size());
		for (std::size_t index = 0; index < m_Entries.size(); ++index)
			m_Index->emplace(m_Entries[index].first, index);
	}

	inline const DataValue* DataObject::Find(std::string_view key) const
	{
		const auto index = IndexOf(key);
		return index < m_Entries.size() ? &m_Entries[index].second : nullptr;
	}

	inline DataValue* DataObject::Find(std::string_view key)
	{
		const auto index = IndexOf(key);
		return index < m_Entries.size() ? &m_Entries[index].second : nullptr;
	}

	inline DataValue& DataObject::Set(std::string key, DataValue value)
	{
		if (auto* existing = Find(key))
			return *existing = std::move(value);
		m_Entries.emplace_back(std::move(key), std::move(value));
		if (m_Index)
			m_Index->emplace(m_Entries.back().first, m_Entries.size() - 1);
		else if (m_Entries.size() > IndexThreshold)
			RebuildIndex();
		return m_Entries.back().second;
	}

	inline bool DataObject::Remove(std::string_view key)
	{
		const auto index = IndexOf(key);
		if (index == m_Entries.size())
			return false;
		m_Entries.erase(m_Entries.begin() + static_cast<std::ptrdiff_t>(index));
		RebuildIndex();
		return true;
	}

	inline bool DataObject::operator==(const DataObject& other) const
	{
		return m_Entries == other.m_Entries;
	}
}
