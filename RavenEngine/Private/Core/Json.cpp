#include "Raven/Core/Json.hpp"

#include "Raven/Core/PathText.hpp"
#include "Core/DataText.hpp"

#include <yyjson.h>

#include <cmath>
#include <cstdlib>
#include <memory>

namespace Raven::Json
{
	namespace
	{
		struct DocumentDeleter
		{
			void operator()(yyjson_doc* document) const noexcept { yyjson_doc_free(document); }
			void operator()(yyjson_mut_doc* document) const noexcept { yyjson_mut_doc_free(document); }
		};

		struct TextDeleter
		{
			void operator()(char* text) const noexcept { std::free(text); }
		};

		// Where a value sits in the tree. Frames live on the conversion's stack, and the text form is
		// built only for an error, so large files pay nothing for it.
		struct PathFrame
		{
			const PathFrame* Parent = nullptr;
			std::string_view Key;
			std::size_t Index = 0;
			bool IsIndex = false;
		};

		// A JSON Pointer (RFC 6901), such as /items/3/cost; "/" for the root.
		std::string DisplayPath(const PathFrame* frame)
		{
			std::string path;
			for (; frame && frame->Parent; frame = frame->Parent)
			{
				std::string segment = "/";
				if (frame->IsIndex)
					segment += std::to_string(frame->Index);
				else
					for (const char character : frame->Key)
					{
						if (character == '~') segment += "~0";
						else if (character == '/') segment += "~1";
						else segment += character;
					}
				path.insert(0, segment);
			}
			return path.empty() ? std::string("/") : path;
		}

		class Reader
		{
		public:
			explicit Reader(std::string_view source) : m_Source(source) {}

			DataValue Convert(yyjson_val* value, const PathFrame& path, std::size_t depth) const
			{
				if (depth > DataText::MaxDepth)
					Fail(path, "is nested deeper than " + std::to_string(DataText::MaxDepth) + " levels");
				switch (yyjson_get_type(value))
				{
				case YYJSON_TYPE_NULL: return DataValue();
				case YYJSON_TYPE_BOOL: return DataValue(yyjson_get_bool(value));
				case YYJSON_TYPE_NUM:
					switch (yyjson_get_subtype(value))
					{
					case YYJSON_SUBTYPE_UINT: return DataValue(yyjson_get_uint(value));
					case YYJSON_SUBTYPE_SINT: return DataValue(yyjson_get_sint(value));
					default: return DataValue(yyjson_get_real(value));
					}
				case YYJSON_TYPE_RAW:
					// YYJSON_READ_BIGNUM_AS_RAW: a whole number outside 64 bits.
					Fail(path, "holds a number too large to keep exactly: " + std::string(yyjson_get_raw(value)));
				case YYJSON_TYPE_STR: return DataValue(std::string_view(yyjson_get_str(value), yyjson_get_len(value)));
				case YYJSON_TYPE_ARR:
				{
					DataValue::Array array;
					array.reserve(yyjson_arr_size(value));
					PathFrame child{ &path, {}, 0, true };
					yyjson_val* item = nullptr;
					yyjson_arr_iter items = yyjson_arr_iter_with(value);
					while ((item = yyjson_arr_iter_next(&items)))
					{
						array.push_back(Convert(item, child, depth + 1));
						++child.Index;
					}
					return DataValue(std::move(array));
				}
				case YYJSON_TYPE_OBJ:
				{
					DataObject object;
					object.Reserve(yyjson_obj_size(value));
					yyjson_val* key = nullptr;
					yyjson_obj_iter members = yyjson_obj_iter_with(value);
					while ((key = yyjson_obj_iter_next(&members)))
					{
						const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
						const PathFrame child{ &path, name };
						const auto size = object.Size();
						object.Set(std::string(name), Convert(yyjson_obj_iter_get_val(key), child, depth + 1));
						if (object.Size() == size)
							Fail(child, "is a duplicate key; a reader could keep either value");
					}
					return DataValue(std::move(object));
				}
				default:
					Fail(path, "holds a value JSON does not define");
				}
			}

		private:
			[[noreturn]] void Fail(const PathFrame& path, const std::string& message) const
			{
				throw DataFileError(m_Source, 0, 0, "JSON value " + DisplayPath(&path) + " " + message);
			}

			std::string_view m_Source;
		};

		class Writer
		{
		public:
			explicit Writer(yyjson_mut_doc* document) : m_Document(document) {}

			yyjson_mut_val* Convert(const DataValue& value, const PathFrame& path, std::size_t depth) const
			{
				if (depth > DataText::MaxDepth)
					throw DataError("JSON value " + DisplayPath(&path) + " is nested deeper than " +
						std::to_string(DataText::MaxDepth) + " levels");
				yyjson_mut_val* result = nullptr;
				switch (value.Kind())
				{
				case DataKind::Null: result = yyjson_mut_null(m_Document); break;
				case DataKind::Bool: result = yyjson_mut_bool(m_Document, *value.TryBool()); break;
				case DataKind::Int: result = yyjson_mut_sint(m_Document, *value.TryInt()); break;
				case DataKind::UInt: result = yyjson_mut_uint(m_Document, *value.TryUInt()); break;
				case DataKind::Double:
				{
					const double number = *value.TryDouble();
					if (!std::isfinite(number))
						throw DataError("JSON value " + DisplayPath(&path) + " is not a finite number; JSON cannot hold it");
					result = yyjson_mut_real(m_Document, number);
					break;
				}
				case DataKind::String:
				{
					// Borrowed, not copied: the tree outlives the document.
					const auto& text = *value.TryString();
					result = yyjson_mut_strn(m_Document, text.data(), text.size());
					break;
				}
				case DataKind::Array:
				{
					result = yyjson_mut_arr(m_Document);
					PathFrame child{ &path, {}, 0, true };
					for (const auto& item : *value.TryArray())
					{
						if (result && !yyjson_mut_arr_append(result, Convert(item, child, depth + 1)))
							result = nullptr;
						++child.Index;
					}
					break;
				}
				case DataKind::Object:
				{
					result = yyjson_mut_obj(m_Document);
					for (const auto& [key, member] : *value.TryObject())
						if (result && !yyjson_mut_obj_add(result, yyjson_mut_strn(m_Document, key.data(), key.size()),
							Convert(member, PathFrame{ &path, key }, depth + 1)))
							result = nullptr;
					break;
				}
				}
				if (!result)
					throw std::bad_alloc();
				return result;
			}

		private:
			yyjson_mut_doc* m_Document;
		};
	}

	DataValue Parse(std::string_view text, std::string_view source)
	{
		const yyjson_read_flag flags = YYJSON_READ_ALLOW_BOM | YYJSON_READ_BIGNUM_AS_RAW;
		yyjson_read_err error{};
		// Without YYJSON_READ_INSITU the reader copies the text and never writes through this pointer.
		const std::unique_ptr<yyjson_doc, DocumentDeleter> document(
			yyjson_read_opts(const_cast<char*>(text.data()), text.size(), flags, nullptr, &error));
		if (!document)
		{
			if (error.code == YYJSON_READ_ERROR_MEMORY_ALLOCATION)
				throw std::bad_alloc();
			const auto position = DataText::Locate(text, error.pos);
			throw DataFileError(source, position.Line, position.Column, std::string("JSON: ") + error.msg);
		}
		return Reader(source).Convert(yyjson_doc_get_root(document.get()), PathFrame{}, 0);
	}

	DataValue ReadFile(const std::filesystem::path& path)
	{
		return Parse(DataText::ReadFile(path), PathToUtf8(path));
	}

	std::string Write(const DataValue& value)
	{
		const std::unique_ptr<yyjson_mut_doc, DocumentDeleter> document(yyjson_mut_doc_new(nullptr));
		if (!document)
			throw std::bad_alloc();
		yyjson_mut_doc_set_root(document.get(), Writer(document.get()).Convert(value, PathFrame{}, 0));
		const yyjson_write_flag flags = YYJSON_WRITE_PRETTY | YYJSON_WRITE_NEWLINE_AT_END;
		yyjson_write_err error{};
		std::size_t length = 0;
		const std::unique_ptr<char, TextDeleter> text(
			yyjson_mut_write_opts(document.get(), flags, nullptr, &length, &error));
		if (!text)
		{
			if (error.code == YYJSON_WRITE_ERROR_MEMORY_ALLOCATION)
				throw std::bad_alloc();
			throw DataError(std::string("JSON write: ") + error.msg);
		}
		return std::string(text.get(), length);
	}

	void WriteFile(const std::filesystem::path& path, const DataValue& value)
	{
		DataText::WriteFile(path, Write(value));
	}
}
