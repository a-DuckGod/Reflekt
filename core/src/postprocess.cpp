#include "postprocess.h"

#include "context.h"
#include "store.h"
#include "util.h"

#ifdef _WIN32
#include <windows.h>
#endif

#include <chrono>
#include <format>
#include <nlohmann/json.hpp>

namespace rk {

namespace {

std::filesystem::path trust_file(const std::filesystem::path& store) { return store / "trusted-commands.json"; }

json load_trust(const std::filesystem::path& store) {
    auto txt = read_text_file(trust_file(store));
    if (!txt) return json{{"commands", json::array()}};
    try {
        json j = json::parse(*txt);
        if (j.is_object() && j.contains("commands") && j["commands"].is_array()) return j;
    } catch (...) {
    }
    return json{{"commands", json::array()}};
}

bool same(const json& e, const std::string& command, const std::string& wd) {
    return e.value("command", "") == command && e.value("workingDir", "") == wd;
}

[[maybe_unused]] std::string last_lines(const std::string& s, size_t max_lines) {  // unused off Windows
    size_t pos = s.size(), lines = 0;
    while (pos > 0 && lines <= max_lines) {
        pos = s.rfind('\n', pos - 1);
        if (pos == std::string::npos) return s;
        ++lines;
    }
    return s.substr(pos + 1);
}

}  // namespace

bool is_command_trusted(const std::filesystem::path& store, const std::string& command, const std::string& working_dir) {
    const json trust = load_trust(store);  // keep alive: a range-for over a temporary's member would dangle
    for (auto& e : trust["commands"])
        if (same(e, command, working_dir)) return true;
    return false;
}

bool set_command_trusted(const std::filesystem::path& store, const std::string& command, const std::string& working_dir,
                         bool trusted, std::string& err) {
    json j = load_trust(store);
    auto& arr = j["commands"];
    for (auto it = arr.begin(); it != arr.end();) {
        if (same(*it, command, working_dir)) it = arr.erase(it);
        else ++it;
    }
    if (trusted)
        arr.push_back({{"command", command},
                       {"workingDir", working_dir},
                       {"approvedAt", std::format("{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()))}});
    return write_file_atomic(trust_file(store), j.dump(2), err);
}

void run_postprocess(rk_context* ctx, const Node& node, const TokenContext& tc) {
    const std::string command = node.str("command");
    const std::string wd = node.str("workingDir");
    if (command.empty()) return;
    if (!is_command_trusted(ctx->store_dir, command, wd)) {
        ctx->log.log(RK_LOG_WARN, "{}: command not approved on this PC, so it was not run. Open the scene in Reflekt Studio to approve it: {}",
                     node.label, command);
        return;
    }
    std::string cmdline = expand_command_tokens(command, tc);
    std::string dir = expand_tokens(wd, tc);
#ifndef _WIN32
    // The token quoting follows Windows' command-line rules; a POSIX shell reads quotes, $ and
    // backticks differently, so commands don't run off Windows (the POSIX build is for tests).
    ctx->log.log(RK_LOG_WARN, "{}: post-processing commands run on Windows only; not run: {}", node.label, cmdline);
    return;
#else
    ctx->log.log(RK_LOG_INFO, "{}: running {}", node.label, cmdline);

    // Capture stdout + stderr through one pipe so the output reaches the log.
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    const bool wait = node.data.value("waitForExit", true);
    if (wait && CreatePipe(&rd, &wr, &sa, 0)) SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESHOWWINDOW | (wr ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = si.hStdError = wr;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::wstring wcmd = widen(cmdline);
    std::wstring wdir = widen(dir);
    BOOL ok = CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, wr ? TRUE : FALSE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             nullptr, wdir.empty() ? nullptr : wdir.c_str(), &si, &pi);
    if (wr) CloseHandle(wr);
    if (!ok) {
        DWORD e = GetLastError();
        if (rd) CloseHandle(rd);
        ctx->log.log(RK_LOG_WARN, "{}: could not start the command (Windows error {}). Quote paths that contain spaces.", node.label, e);
        return;
    }
    CloseHandle(pi.hThread);
    if (!wait) {
        CloseHandle(pi.hProcess);
        ctx->log.log(RK_LOG_INFO, "{}: started (not waiting for it)", node.label);
        return;
    }
    const int timeout_s = int_or(node.data, "timeoutSeconds", 600);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeout_s);
    std::string out;
    bool timed_out = false;
    while (true) {
        DWORD avail = 0;
        if (rd && PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
            char buf[4096];
            DWORD n = 0;
            if (ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) && n) {
                out.append(buf, n);
                if (out.size() > 256 * 1024) out.erase(0, out.size() - 128 * 1024);  // keep the tail
            }
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
            // Read anything left after exit.
            while (rd && PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail) {
                char buf[4096];
                DWORD n = 0;
                if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) || !n) break;
                out.append(buf, n);
            }
            break;
        }
        if (std::chrono::steady_clock::now() > deadline) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    if (rd) CloseHandle(rd);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    if (!out.empty()) ctx->log.log(RK_LOG_INFO, "{} output:\n{}", node.label, last_lines(out, 40));
    if (timed_out)
        ctx->log.log(RK_LOG_WARN, "{}: still running after {} s; stopped", node.label, timeout_s);
    else
        ctx->log.log(code == 0 ? RK_LOG_INFO : RK_LOG_WARN, "{}: finished with exit code {}", node.label, (int)code);
#endif
}

}  // namespace rk
