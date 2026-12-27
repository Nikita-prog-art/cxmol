#include <mol/process/process.h>

#include <std/lib/buffer.h>
#include <std/str/view.h>
#include <std/tst/ut.h>

#include <stdlib.h>
#include <string.h>

using namespace stl;

namespace {
    StringView viewOf(Buffer const& buffer) noexcept {
        return StringView(static_cast<u8 const*>(buffer.data()), buffer.length());
    }

    StringView trimSpace(StringView text) noexcept {
        size_t begin = 0u;
        size_t end = text.length();
        while (begin < end) {
            const u8 ch = text[begin];
            if (ch != u8' ' && ch != u8'\t' && ch != u8'\r' && ch != u8'\n') {
                break;
            }
            ++begin;
        }
        while (end > begin) {
            const u8 ch = text[end - 1u];
            if (ch != u8' ' && ch != u8'\t' && ch != u8'\r' && ch != u8'\n') {
                break;
            }
            --end;
        }
        return StringView(text.data() + begin, end - begin);
    }
}

STD_TEST_SUITE(MolProcess) {

    STD_TEST(ProcessPipesForwardStdinStdoutAndStderr) {
        cx::ProcessArgs arguments;
#if defined(_WIN32)
        arguments.add(StringView(u8"cmd.exe"));
        arguments.add(StringView(u8"/c"));
        arguments.add(StringView(u8"echo err 1>&2 & findstr .*"));
        // The test executable may inherit a UNC working directory from WSL
        // interop; cmd.exe refuses that and would inject its warning into the
        // captured output. Run this check from the Windows directory.
        const char* systemRoot = getenv("SystemRoot");
        StringView workingDirectory = systemRoot != nullptr
            ? StringView(reinterpret_cast<u8 const*>(systemRoot), strlen(systemRoot))
            : StringView(u8"C:\\Windows");
#else
        arguments.add(StringView(u8"/bin/sh"));
        arguments.add(StringView(u8"-c"));
        arguments.add(StringView(u8"cat; echo err 1>&2"));
        StringView workingDirectory;
#endif
        Buffer output;
        Buffer errorOutput;
        Buffer error;
        i32 exitCode = 1;
#if defined(_WIN32)
        const StringView input(u8"hello\r\n");
#else
        const StringView input(u8"hello\n");
#endif
        STD_INSIST(cx::runProcess(arguments, workingDirectory, input, output, errorOutput, error, exitCode));
        STD_INSIST(exitCode == 0);
        STD_INSIST(trimSpace(viewOf(output)) == StringView(u8"hello"));
        STD_INSIST(trimSpace(viewOf(errorOutput)) == StringView(u8"err"));
    }

}
