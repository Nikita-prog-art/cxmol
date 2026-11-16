#include <std/str/view.h>

#include <stdio.h>

int main() {
    stl::StringView message(u8"hello from cxmol\n");
    fwrite(message.data(), 1, message.length(), stdout);
    return 0;
}
