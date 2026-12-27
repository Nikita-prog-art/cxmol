#pragma once

#include <std/lib/buffer.h>
#include <std/lib/vector.h>
#include <std/mem/obj_pool.h>
#include <std/str/view.h>
#include <std/sys/types.h>

namespace cx {
    using stl::Buffer;
    using stl::StringView;

    // A small owning argv list. The strings live in an arena owned by this
    // object, so a Process/runProcess call can borrow StringViews without the
    // caller having to keep temporary Buffers alive.
    class ProcessArgs {
    public:
        ProcessArgs() noexcept;
        ~ProcessArgs() noexcept;

        ProcessArgs(ProcessArgs const&) = delete;
        ProcessArgs& operator=(ProcessArgs const&) = delete;

        void add(StringView argument);
        stl::Vector<Buffer*> const& list() const noexcept;
        size_t size() const noexcept;

    private:
        stl::ObjPool::Ref pool_;
        stl::Vector<Buffer*> args_;
    };

    // Cross-platform child process with a bidirectional stdio channel. POSIX
    // uses fork/exec and non-blocking pipe descriptors; Windows uses
    // CreateProcessW with anonymous pipes and PeekNamedPipe for polling. The
    // same type backs clangd, gdb, remote transports and git.
    class Process {
    public:
        static constexpr int ReadWouldBlock = -1;
        static constexpr int ReadError = -2;

        Process() noexcept;
        ~Process() noexcept;

        Process(Process const&) = delete;
        Process& operator=(Process const&) = delete;

        bool start(ProcessArgs const& arguments, StringView workingDirectory, Buffer& error, bool captureStderr = false) noexcept;

        // Non-blocking stdout/stderr read. Returns >0 bytes read, 0 on EOF,
        // ReadWouldBlock when no byte is ready, ReadError on a pipe error.
        int readStdout(u8* out, size_t capacity) noexcept;
        int readStderr(u8* out, size_t capacity) noexcept;

        bool writeStdin(StringView bytes) noexcept;
        void closeStdin() noexcept;
        void closeOutputs() noexcept;

        // Reaps an exited child when possible. alive() is a convenience wrapper
        // for code that only needs the boolean; it also updates exitCode().
        bool pollExited() noexcept;
        bool alive() noexcept;
        bool started() const noexcept;
        bool exited() const noexcept;
        i32 exitCode() const noexcept;
        i64 processId() const noexcept;

        // Closes stdin, asks the child to exit, waits briefly, then kills it.
        // Safe to call repeatedly and from the destructor.
        void stop() noexcept;

    private:
#if defined(_WIN32)
        void* processHandle_ = nullptr;
        void* readHandle_ = nullptr;
        void* writeHandle_ = nullptr;
        void* errorHandle_ = nullptr;
#else
        int readFd_ = -1;
        int writeFd_ = -1;
        int errorFd_ = -1;
#endif
        i64 processId_ = 0;
        i32 exitCode_ = 0;
        bool captureStderr_ = false;
        bool exited_ = false;
    };

    // Runs a child to completion, optionally writing stdin, and captures
    // stdout/stderr. This is a synchronous helper for short-lived commands
    // (filesystem operations, git, remote transport probes); interactive
    // services use Process's non-blocking methods instead.
    bool runProcess(
        ProcessArgs const& arguments,
        StringView workingDirectory,
        StringView input,
        Buffer& output,
        Buffer& errorOutput,
        Buffer& error,
        i32& exitCode,
        u32 timeoutMs = 0u
    ) noexcept;

    i64 currentProcessId() noexcept;
}
