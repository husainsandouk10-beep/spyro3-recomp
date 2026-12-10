// spyro3_cli.exe - console front end for spyro3_game.exe (developers / scripts; not in the release zip).
//
// spyro3_game.exe is a Windows GUI program so players never get a console window. Shells do not wait
// for GUI programs, and PowerShell does not apply `>` / `*>` redirection to them. This small console
// program starts spyro3_game.exe from its own folder with the same arguments, shares this console or
// the redirected output, waits for it and returns its exit code, so terminal runs and scripts
// (QA sweeps, `> log.txt`, $LASTEXITCODE) behave like a normal console program.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <string>

namespace {

// Returns the raw command line without the first token (this program's own path).
std::wstring arguments_after_program_name() {
    const wchar_t* p = GetCommandLineW();
    if (*p == L'"') {
        ++p;
        while (*p && *p != L'"') ++p;
        if (*p == L'"') ++p;
    } else {
        while (*p && *p != L' ' && *p != L'\t') ++p;
    }
    return std::wstring(p); // keeps the leading space, if any
}

void make_inheritable(DWORD std_id) {
    HANDLE h = GetStdHandle(std_id);
    if (h && h != INVALID_HANDLE_VALUE) SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
}

} // namespace

int wmain() {
    wchar_t self[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, self, static_cast<DWORD>(sizeof(self) / sizeof(self[0])));
    std::wstring game(self);
    const auto slash = game.find_last_of(L"\\/");
    game = (slash == std::wstring::npos ? std::wstring() : game.substr(0, slash + 1)) + L"spyro3_game.exe";

    std::wstring cmd = L"\"" + game + L"\"" + arguments_after_program_name();

    make_inheritable(STD_INPUT_HANDLE);
    make_inheritable(STD_OUTPUT_HANDLE);
    make_inheritable(STD_ERROR_HANDLE);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    // Tells spyro3_game.exe that a console program is waiting for it (it skips its "shell did not
    // wait" hint). Ctrl+C reaches the game through the shared console; this program just waits.
    SetEnvironmentVariableW(L"SPYRO3_CLI", L"1");
    SetConsoleCtrlHandler(nullptr, TRUE);

    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(game.c_str(), cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) {
        std::fwprintf(stderr, L"spyro3_cli: could not start %ls (error %lu)\n", game.c_str(), GetLastError());
        return 1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD rc = 1;
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return static_cast<int>(rc);
}
