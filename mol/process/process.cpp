#include <mol/process/process.h>

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <errno.h>
    #include <fcntl.h>
    #include <signal.h>
    #include <sys/wait.h>
    #include <time.h>
    #include <unistd.h>
#endif

namespace cx {
    namespace {
        void setError(Buffer& error, char const* text) {
            error = Buffer(StringView(reinterpret_cast<u8 const*>(text), strlen(text)));
        }

#if defined(_WIN32)
        bool utf8ToWide(StringView text, Buffer& out) noexcept {
            if (text.empty()) {
                out.zero(sizeof(wchar_t));
                *static_cast<wchar_t*>(out.mutData()) = L'\0';
                return true;
            }

            const int needed = MultiByteToWideChar(
                CP_UTF8, MB_ERR_INVALID_CHARS,
                reinterpret_cast<char const*>(text.data()), static_cast<int>(text.length()),
                nullptr, 0
            );

            if (needed <= 0) {
                return false;
            }

            out.zero(static_cast<size_t>(needed + 1) * sizeof(wchar_t));
            wchar_t* wide = static_cast<wchar_t*>(out.mutData());
            const int written = MultiByteToWideChar(
                CP_UTF8, MB_ERR_INVALID_CHARS,
                reinterpret_cast<char const*>(text.data()), static_cast<int>(text.length()),
                wide, needed
            );

            if (written <= 0) {
                return false;
            }

            wide[written] = L'\0';
            return true;
        }

        void appendWide(Buffer& out, wchar_t const* data, size_t count) {
            out.append(data, count * sizeof(wchar_t));
        }

        void appendWideChar(Buffer& out, wchar_t ch) {
            out.append(&ch, sizeof(wchar_t));
        }

        void appendQuotedWide(Buffer& out, StringView argument, bool first) {
            if (!first) {
                appendWideChar(out, L' ');
            }

            Buffer wideArgument;
            if (!utf8ToWide(argument, wideArgument)) {
                // An unrepresentable argument still becomes an empty quoted
                // token; CreateProcess reports the real failure.
                appendWide(out, L"\"\"", 2);
                return;
            }

            const wchar_t* text = static_cast<wchar_t const*>(wideArgument.data());
            // utf8ToWide reserves space for and writes a terminator; that
            // terminator is not part of the argument. Including it here puts a
            // NUL after every argument, so CreateProcess sees only argv[0].
            const size_t length = wideArgument.length() / sizeof(wchar_t) - 1u;
            bool quote = length == 0;

            for (size_t i = 0; i < length; ++i) {
                if (text[i] == L' ' || text[i] == L'\t' || text[i] == L'"') {
                    quote = true;
                    break;
                }
            }

            if (!quote) {
                appendWide(out, text, length);
                return;
            }

            appendWideChar(out, L'"');
            size_t backslashes = 0;

            for (size_t i = 0; i < length; ++i) {
                const wchar_t ch = text[i];

                if (ch == L'\\') {
                    ++backslashes;
                    continue;
                }

                if (ch == L'"') {
                    for (size_t j = 0; j < backslashes * 2u + 1u; ++j) {
                        appendWideChar(out, L'\\');
                    }
                    appendWideChar(out, L'"');
                    backslashes = 0;
                    continue;
                }

                for (size_t j = 0; j < backslashes; ++j) {
                    appendWideChar(out, L'\\');
                }
                backslashes = 0;
                appendWideChar(out, ch);
            }

            for (size_t j = 0; j < backslashes * 2u; ++j) {
                appendWideChar(out, L'\\');
            }
            appendWideChar(out, L'"');
        }

        void closeHandle(void*& handle) noexcept {
            if (handle != nullptr) {
                CloseHandle(static_cast<HANDLE>(handle));
                handle = nullptr;
            }
        }

        bool makePipe(void*& readHandle, void*& writeHandle) noexcept {
            SECURITY_ATTRIBUTES attributes{};
            attributes.nLength = sizeof(attributes);
            attributes.bInheritHandle = TRUE;
            HANDLE readEnd = nullptr;
            HANDLE writeEnd = nullptr;

            if (!CreatePipe(&readEnd, &writeEnd, &attributes, 0)) {
                return false;
            }

            // The child ends must stay inheritable until CreateProcessW;
            // only the parent ends are marked non-inheritable below. Clearing
            // both here leaves the child with invalid stdio handles.
            readHandle = readEnd;
            writeHandle = writeEnd;
            return true;
        }

        int readHandleNonBlocking(void*& handle, u8* out, size_t capacity, bool processExited) noexcept {
            if (handle == nullptr) {
                return 0;
            }

            DWORD available = 0;
            if (!PeekNamedPipe(static_cast<HANDLE>(handle), nullptr, 0, nullptr, &available, nullptr)) {
                const DWORD code = GetLastError();
                if (code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED) {
                    closeHandle(handle);
                    return 0;
                }
                return Process::ReadError;
            }

            if (available == 0) {
                if (processExited) {
                    closeHandle(handle);
                    return 0;
                }
                return Process::ReadWouldBlock;
            }

            DWORD got = 0;
            const DWORD wanted = static_cast<DWORD>(capacity < available ? capacity : available);
            if (!ReadFile(static_cast<HANDLE>(handle), out, wanted, &got, nullptr)) {
                const DWORD code = GetLastError();
                if (code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED) {
                    closeHandle(handle);
                    return 0;
                }
                return Process::ReadError;
            }

            if (got == 0) {
                closeHandle(handle);
                return 0;
            }

            return static_cast<int>(got);
        }

        u64 monotonicMs() noexcept {
            return static_cast<u64>(GetTickCount64());
        }
#else
        int readFdNonBlocking(int& fd, u8* out, size_t capacity) noexcept {
            if (fd < 0) {
                return 0;
            }

            for (;;) {
                const ssize_t got = read(fd, out, capacity);
                if (got > 0) {
                    return static_cast<int>(got);
                }
                if (got == 0) {
                    close(fd);
                    fd = -1;
                    return 0;
                }
                if (errno == EINTR) {
                    continue;
                }
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return Process::ReadWouldBlock;
                }
                return Process::ReadError;
            }
        }

        u64 monotonicMs() noexcept {
            struct timespec now {};
            clock_gettime(CLOCK_MONOTONIC, &now);
            return static_cast<u64>(now.tv_sec) * 1000u + static_cast<u64>(now.tv_nsec) / 1000000u;
        }

        void sleepOneMs() noexcept {
            usleep(1000u);
        }
#endif

    }

    ProcessArgs::ProcessArgs() noexcept
        : pool_(stl::ObjPool::fromMemory())
    {
    }

    ProcessArgs::~ProcessArgs() noexcept = default;

    void ProcessArgs::add(StringView argument) {
        Buffer* value = pool_.mutPtr()->make<Buffer>(argument);
        args_.pushBack(value);
    }

    stl::Vector<Buffer*> const& ProcessArgs::list() const noexcept {
        return args_;
    }

    size_t ProcessArgs::size() const noexcept {
        return args_.length();
    }

    Process::Process() noexcept = default;

    Process::~Process() noexcept {
        stop();
    }

    bool Process::start(ProcessArgs const& arguments, StringView workingDirectory, Buffer& error, bool captureStderr) noexcept {
        stop();
        captureStderr_ = captureStderr;

        if (arguments.size() == 0u) {
            setError(error, "empty command line");
            return false;
        }

#if defined(_WIN32)
        Buffer commandLine;
        for (size_t i = 0; i < arguments.list().length(); ++i) {
            appendQuotedWide(commandLine, StringView(*arguments.list()[i]), i == 0u);
        }

        Buffer wideCwd;
        wchar_t const* cwdText = nullptr;
        if (!workingDirectory.empty()) {
            if (!utf8ToWide(workingDirectory, wideCwd)) {
                setError(error, "cannot encode working directory as UTF-16");
                return false;
            }
            wchar_t* wideCwdText = static_cast<wchar_t*>(wideCwd.mutData());
            for (size_t i = 0; i < wideCwd.length() / sizeof(wchar_t); ++i) {
                if (wideCwdText[i] == L'/') {
                    wideCwdText[i] = L'\\';
                }
            }
            cwdText = static_cast<wchar_t const*>(wideCwd.data());
        }

        void* inputRead = nullptr;
        void* inputWrite = nullptr;
        void* outputRead = nullptr;
        void* outputWrite = nullptr;
        void* errorRead = nullptr;
        void* errorWrite = nullptr;

        if (!makePipe(inputRead, inputWrite) || !makePipe(outputRead, outputWrite)) {
            closeHandle(inputRead);
            closeHandle(inputWrite);
            closeHandle(outputRead);
            closeHandle(outputWrite);
            setError(error, "cannot create process pipes");
            return false;
        }

        if (captureStderr) {
            if (!makePipe(errorRead, errorWrite)) {
                closeHandle(inputRead);
                closeHandle(inputWrite);
                closeHandle(outputRead);
                closeHandle(outputWrite);
                setError(error, "cannot create stderr pipe");
                return false;
            }
        } else {
            SECURITY_ATTRIBUTES attributes{};
            attributes.nLength = sizeof(attributes);
            attributes.bInheritHandle = TRUE;
            errorWrite = CreateFileW(
                L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                &attributes, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
            );
            if (errorWrite == INVALID_HANDLE_VALUE) {
                errorWrite = nullptr;
                closeHandle(inputRead);
                closeHandle(inputWrite);
                closeHandle(outputRead);
                closeHandle(outputWrite);
                setError(error, "cannot open NUL for child stderr");
                return false;
            }
        }

        // Keep the parent ends out of the child (otherwise EOF never arrives),
        // while inputRead/outputWrite/errorWrite remain inheritable.
        if (inputWrite != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(inputWrite), HANDLE_FLAG_INHERIT, 0);
        }
        if (outputRead != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(outputRead), HANDLE_FLAG_INHERIT, 0);
        }
        if (errorRead != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(errorRead), HANDLE_FLAG_INHERIT, 0);
        }

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = static_cast<HANDLE>(inputRead);
        startup.hStdOutput = static_cast<HANDLE>(outputWrite);
        startup.hStdError = static_cast<HANDLE>(errorWrite);

        PROCESS_INFORMATION info{};
        wchar_t commandTerminator = L'\0';
        commandLine.append(&commandTerminator, sizeof(commandTerminator));
        Buffer mutableCommand(commandLine);
        wchar_t* commandText = static_cast<wchar_t*>(mutableCommand.mutData());
        const BOOL created = CreateProcessW(
            nullptr, commandText, nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
            nullptr, cwdText, &startup, &info
        );

        closeHandle(inputRead);
        closeHandle(outputWrite);
        closeHandle(errorWrite);

        if (!created) {
            closeHandle(inputWrite);
            closeHandle(outputRead);
            closeHandle(errorRead);
            char text[128];
            snprintf(text, sizeof(text), "cannot create process (Win32 error %lu)", static_cast<unsigned long>(GetLastError()));
            setError(error, text);
            return false;
        }

        processHandle_ = info.hProcess;
        if (info.hThread != nullptr) {
            CloseHandle(info.hThread);
        }
        processId_ = static_cast<i64>(info.dwProcessId);
        writeHandle_ = inputWrite;
        readHandle_ = outputRead;
        errorHandle_ = errorRead;
        // The parent ends are not inherited by later children.
        if (writeHandle_ != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(writeHandle_), HANDLE_FLAG_INHERIT, 0);
        }
        if (readHandle_ != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(readHandle_), HANDLE_FLAG_INHERIT, 0);
        }
        if (errorHandle_ != nullptr) {
            SetHandleInformation(static_cast<HANDLE>(errorHandle_), HANDLE_FLAG_INHERIT, 0);
        }
        exited_ = false;
        exitCode_ = 0;
        return true;
#else
        int input[2] = {-1, -1};
        int output[2] = {-1, -1};
        int errorPipe[2] = {-1, -1};

        if (pipe(input) != 0 || pipe(output) != 0 || (captureStderr && pipe(errorPipe) != 0)) {
            if (input[0] >= 0) {
                close(input[0]);
            }
            if (input[1] >= 0) {
                close(input[1]);
            }
            if (output[0] >= 0) {
                close(output[0]);
            }
            if (output[1] >= 0) {
                close(output[1]);
            }
            if (errorPipe[0] >= 0) {
                close(errorPipe[0]);
            }
            if (errorPipe[1] >= 0) {
                close(errorPipe[1]);
            }
            setError(error, "cannot create process pipes");
            return false;
        }

        stl::Vector<char*> argv;
        argv.growDelta(arguments.list().length() + 1u);

        for (Buffer* value : arguments.list()) {
            argv.pushBack(value->cStr());
        }
        argv.pushBack(nullptr);

        Buffer cwd(workingDirectory);
        char* cwdText = workingDirectory.empty() ? nullptr : cwd.cStr();
        const pid_t pid = fork();

        if (pid < 0) {
            close(input[0]);
            close(input[1]);
            close(output[0]);
            close(output[1]);
            if (errorPipe[0] >= 0) {
                close(errorPipe[0]);
            }
            if (errorPipe[1] >= 0) {
                close(errorPipe[1]);
            }
            setError(error, "cannot fork process");
            return false;
        }

        if (pid == 0) {
            dup2(input[0], STDIN_FILENO);
            dup2(output[1], STDOUT_FILENO);
            if (captureStderr) {
                dup2(errorPipe[1], STDERR_FILENO);
            } else {
                int nullFd = open("/dev/null", O_WRONLY);
                if (nullFd >= 0) {
                    dup2(nullFd, STDERR_FILENO);
                    close(nullFd);
                }
            }

            close(input[0]);
            close(input[1]);
            close(output[0]);
            close(output[1]);
            if (captureStderr) {
                close(errorPipe[0]);
                close(errorPipe[1]);
            }

            if (cwdText != nullptr && chdir(cwdText) != 0) {
                _exit(127);
            }

            execvp(argv[0], argv.data());
            _exit(127);
        }

        close(input[0]);
        close(output[1]);
        if (captureStderr) {
            close(errorPipe[1]);
        }

        writeFd_ = input[1];
        readFd_ = output[0];
        errorFd_ = captureStderr ? errorPipe[0] : -1;
        processId_ = static_cast<i64>(pid);

        const int flags = fcntl(readFd_, F_GETFL, 0);
        if (flags >= 0) {
            fcntl(readFd_, F_SETFL, flags | O_NONBLOCK);
        }
        if (errorFd_ >= 0) {
            const int errorFlags = fcntl(errorFd_, F_GETFL, 0);
            if (errorFlags >= 0) {
                fcntl(errorFd_, F_SETFL, errorFlags | O_NONBLOCK);
            }
        }

        exited_ = false;
        exitCode_ = 0;
        return true;
#endif
    }

    int Process::readStdout(u8* out, size_t capacity) noexcept {
#if defined(_WIN32)
        return readHandleNonBlocking(readHandle_, out, capacity, pollExited());
#else
        return readFdNonBlocking(readFd_, out, capacity);
#endif
    }

    int Process::readStderr(u8* out, size_t capacity) noexcept {
#if defined(_WIN32)
        return readHandleNonBlocking(errorHandle_, out, capacity, pollExited());
#else
        return readFdNonBlocking(errorFd_, out, capacity);
#endif
    }

    bool Process::writeStdin(StringView bytes) noexcept {
        if (bytes.empty()) {
            return true;
        }

#if defined(_WIN32)
        if (writeHandle_ == nullptr) {
            return false;
        }

        size_t offset = 0;
        while (offset < bytes.length()) {
            DWORD written = 0;
            const DWORD remaining = static_cast<DWORD>(bytes.length() - offset);
            if (!WriteFile(static_cast<HANDLE>(writeHandle_), bytes.data() + offset, remaining, &written, nullptr)) {
                return false;
            }
            if (written == 0) {
                return false;
            }
            offset += written;
        }
        return true;
#else
        if (writeFd_ < 0) {
            return false;
        }

        size_t offset = 0;
        while (offset < bytes.length()) {
            const ssize_t written = write(writeFd_, bytes.data() + offset, bytes.length() - offset);
            if (written > 0) {
                offset += static_cast<size_t>(written);
                continue;
            }
            if (written < 0 && errno == EINTR) {
                continue;
            }
            return false;
        }
        return true;
#endif
    }

    void Process::closeStdin() noexcept {
#if defined(_WIN32)
        closeHandle(writeHandle_);
#else
        if (writeFd_ >= 0) {
            close(writeFd_);
            writeFd_ = -1;
        }
#endif
    }

    void Process::closeOutputs() noexcept {
#if defined(_WIN32)
        closeHandle(readHandle_);
        closeHandle(errorHandle_);
#else
        if (readFd_ >= 0) {
            close(readFd_);
            readFd_ = -1;
        }
        if (errorFd_ >= 0) {
            close(errorFd_);
            errorFd_ = -1;
        }
#endif
    }

    bool Process::pollExited() noexcept {
        if (exited_) {
            return true;
        }

#if defined(_WIN32)
        if (processHandle_ == nullptr) {
            exited_ = true;
            return true;
        }

        if (WaitForSingleObject(static_cast<HANDLE>(processHandle_), 0) != WAIT_OBJECT_0) {
            return false;
        }

        DWORD code = 0;
        if (GetExitCodeProcess(static_cast<HANDLE>(processHandle_), &code)) {
            exitCode_ = static_cast<i32>(code);
        }
        exited_ = true;
        return true;
#else
        if (processId_ <= 0) {
            exited_ = true;
            return true;
        }

        int status = 0;
        const pid_t done = waitpid(static_cast<pid_t>(processId_), &status, WNOHANG);
        if (done == static_cast<pid_t>(processId_)) {
            if (WIFEXITED(status)) {
                exitCode_ = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                exitCode_ = 128 + WTERMSIG(status);
            } else {
                exitCode_ = 1;
            }
            processId_ = 0;
            exited_ = true;
            return true;
        }
        if (done < 0) {
            processId_ = 0;
            exited_ = true;
            return true;
        }
        return false;
#endif
    }

    bool Process::alive() noexcept {
        return !pollExited();
    }

    bool Process::started() const noexcept {
#if defined(_WIN32)
        return processHandle_ != nullptr || processId_ > 0;
#else
        return processId_ > 0;
#endif
    }

    bool Process::exited() const noexcept {
        return exited_;
    }

    i32 Process::exitCode() const noexcept {
        return exitCode_;
    }

    i64 Process::processId() const noexcept {
        return processId_;
    }

    void Process::stop() noexcept {
        closeStdin();
        closeOutputs();

        if (!started()) {
            return;
        }

#if defined(_WIN32)
        if (processHandle_ != nullptr) {
            if (!pollExited()) {
                TerminateProcess(static_cast<HANDLE>(processHandle_), 1);
                WaitForSingleObject(static_cast<HANDLE>(processHandle_), 200);
            }
            closeHandle(processHandle_);
        }
        processId_ = 0;
        exited_ = true;
#else
        if (!pollExited()) {
            kill(static_cast<pid_t>(processId_), SIGTERM);

            for (int i = 0; i < 20; ++i) {
                if (pollExited()) {
                    break;
                }
                usleep(5000u);
            }

            if (!pollExited()) {
                kill(static_cast<pid_t>(processId_), SIGKILL);
                int status = 0;
                waitpid(static_cast<pid_t>(processId_), &status, 0);
                processId_ = 0;
                exited_ = true;
            }
        }
        processId_ = 0;
#endif
    }

    bool runProcess(
        ProcessArgs const& arguments,
        StringView workingDirectory,
        StringView input,
        Buffer& output,
        Buffer& errorOutput,
        Buffer& error,
        i32& exitCode,
        u32 timeoutMs
    ) noexcept {
        Process process;
        if (!process.start(arguments, workingDirectory, error, true)) {
            return false;
        }

        if (!input.empty() && !process.writeStdin(input)) {
            setError(error, "cannot write process input");
            process.stop();
            return false;
        }
        process.closeStdin();

        const u64 startedAt = monotonicMs();
        bool outEof = false;
        bool errEof = false;
        u8 chunk[16384];

        for (;;) {
            bool readAnything = false;

            if (!outEof) {
                const int got = process.readStdout(chunk, sizeof(chunk));
                if (got > 0) {
                    output.append(chunk, static_cast<size_t>(got));
                    readAnything = true;
                } else if (got == 0) {
                    outEof = true;
                } else if (got == Process::ReadError) {
                    setError(error, "cannot read process output");
                    process.stop();
                    return false;
                }
            }

            if (!errEof) {
                const int got = process.readStderr(chunk, sizeof(chunk));
                if (got > 0) {
                    errorOutput.append(chunk, static_cast<size_t>(got));
                    readAnything = true;
                } else if (got == 0) {
                    errEof = true;
                } else if (got == Process::ReadError) {
                    errEof = true;
                }
            }

            if (outEof && errEof && process.pollExited()) {
                break;
            }

            if (timeoutMs != 0u && monotonicMs() - startedAt >= timeoutMs) {
                setError(error, "process timed out");
                process.stop();
                return false;
            }

            if (!readAnything) {
#if defined(_WIN32)
                Sleep(1);
#else
                sleepOneMs();
#endif
            }
        }

        exitCode = process.exitCode();
        return true;
    }

    i64 currentProcessId() noexcept {
#if defined(_WIN32)
        return static_cast<i64>(GetCurrentProcessId());
#else
        return static_cast<i64>(getpid());
#endif
    }
}
