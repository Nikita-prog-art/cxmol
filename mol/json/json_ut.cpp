#include <mol/json/json.h>

#include <std/lib/buffer.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

using namespace stl;
using namespace cx;

namespace {
    StringView viewOf(Buffer const& buffer) noexcept {
        return StringView(static_cast<u8 const*>(buffer.data()), buffer.length());
    }
}

STD_TEST_SUITE(MolJson) {

    STD_TEST(JsonParsesEscapesArraysAndNumbers) {
        ObjPool::Ref arena = ObjPool::fromMemory();
        cx::JsonValue* root = jsonParse(arena.mutPtr(), StringView(u8"{\"a\":1,\"b\":[true,\"x\\n\\u0416\"],\"c\":-1.5e2}"));
        STD_INSIST(root != nullptr);
        STD_INSIST(root->kind == cx::JsonKind::Object);
        double number = 0.0;
        STD_INSIST(jsonGetNumber(jsonMember(root, StringView(u8"a")), number));
        STD_INSIST(number == 1.0);
        STD_INSIST(jsonGetNumber(jsonMember(root, StringView(u8"c")), number));
        STD_INSIST(number == -150.0);
        const cx::JsonValue* list = jsonMember(root, StringView(u8"b"));
        STD_INSIST(list != nullptr && list->kind == cx::JsonKind::Array);
        bool flag = false;
        STD_INSIST(jsonGetBool(jsonAt(list, 0u), flag));
        STD_INSIST(flag);
        StringView decoded;
        STD_INSIST(jsonGetString(jsonAt(list, 1u), decoded));
        STD_INSIST(decoded == StringView(u8"x\n\xD0\x96"));

        STD_INSIST(jsonParse(arena.mutPtr(), StringView(u8"{broken")) == nullptr);
        STD_INSIST(jsonParse(arena.mutPtr(), StringView(u8"1 2")) == nullptr);

        Buffer written;
        jsonWriteKey(written, StringView(u8"key"));
        jsonWriteString(written, StringView(u8"a\"b\\c\n"));
        STD_INSIST(viewOf(written) == StringView(u8"\"key\":\"a\\\"b\\\\c\\n\""));
    }

}
