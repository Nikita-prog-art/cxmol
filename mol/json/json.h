#pragma once

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    enum class JsonKind : u8 {
        Null = 0,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    struct JsonValue;

    struct JsonMember {
        stl::StringView key;
        JsonValue* value = nullptr;
    };

    struct JsonValue {
        JsonKind kind = JsonKind::Null;
        bool boolean = false;
        double number = 0.0;
        stl::StringView string{};
        stl::Vector<JsonValue*> items;
        stl::Vector<JsonMember*> members;
    };

    // Parses one complete JSON value. The caller owns `pool`: every node and
    // every decoded string lives there, so dropping the pool drops the document.
    // Returns null on malformed input; the parser is deliberately small because
    // the IDE only reads settings/session files and LSP reply payloads.
    JsonValue* jsonParse(stl::ObjPool* pool, stl::StringView text) noexcept;

    JsonValue const* jsonMember(JsonValue const* object, stl::StringView key) noexcept;
    JsonValue const* jsonAt(JsonValue const* value, size_t index) noexcept;
    bool jsonGetString(JsonValue const* value, stl::StringView& out) noexcept;
    bool jsonGetBool(JsonValue const* value, bool& out) noexcept;
    bool jsonGetNumber(JsonValue const* value, double& out) noexcept;

    void jsonWriteString(stl::Buffer& out, stl::StringView text);
    void jsonWriteKey(stl::Buffer& out, stl::StringView key);
    void jsonWriteValue(stl::Buffer& out, JsonValue const* value);
}
