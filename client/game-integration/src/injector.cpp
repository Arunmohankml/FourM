#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>

namespace {

std::set<DWORD> FindAllProcessesByName(const wchar_t* exeName) {
    std::set<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, exeName) == 0) {
                pids.insert(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

bool InjectDllIntoProcess(HANDLE hProcess, const std::wstring& dllPath) {
    size_t bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    LPVOID remoteMem = VirtualAllocEx(hProcess, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) return false;

    if (!WriteProcessMemory(hProcess, remoteMem, dllPath.c_str(), bytes, nullptr)) {
        VirtualFreeEx(hProcess, remoteMem, 0, MEM_RELEASE);
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    HANDLE hThread = CreateRemoteThread(hProcess, nullptr, 0, loadLib, remoteMem, 0, nullptr);
    if (!hThread) {
        VirtualFreeEx(hProcess, remoteMem, 0, MEM_RELEASE);
        return false;
    }

    WaitForSingleObject(hThread, 10000);
    CloseHandle(hThread);
    VirtualFreeEx(hProcess, remoteMem, 0, MEM_RELEASE);
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool hidden = false;
    std::wstring positional[4];
    int posCount = 0;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--hidden") {
            hidden = true;
        } else if (posCount < 4) {
            positional[posCount++] = a;
        }
    }
    if (posCount < 2) {
        std::wcerr << L"Usage: FourMInjector.exe <GTAIV.exe path> <FourMClient.dll path> [workingDir] [--hidden]\n";
        return 1;
    }

    std::wstring exePath = positional[0];
    std::wstring dllPath = positional[1];
    std::wstring workDir = (posCount >= 3) ? positional[2] : std::filesystem::path(exePath).parent_path().wstring();

    if (!std::filesystem::exists(exePath) || !std::filesystem::exists(dllPath)) {
        std::wcerr << L"Executable or DLL not found.\n";
        return 2;
    }

    std::wstring extraArgs = L"-windowed -width 1920 -height 1080 -nopause -nomemrestrict -norestrictions -novblank";
    {
        std::filesystem::path cmdTxt = std::filesystem::path(workDir) / L"commandline.txt";
        if (std::filesystem::exists(cmdTxt)) {
            std::ifstream cf(cmdTxt);
            std::string line, all;
            while (std::getline(cf, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (!line.empty()) {
                    if (!all.empty()) all += " ";
                    all += line;
                }
            }
            if (!all.empty()) {
                extraArgs.assign(all.begin(), all.end());
            }
        }
    }

    std::filesystem::path launchGta = std::filesystem::path(workDir) / L"LaunchGTAIV.exe";
    if (std::filesystem::exists(launchGta)) {
        std::set<DWORD> existingPids = FindAllProcessesByName(L"GTAIV.exe");

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        if (hidden) {
            si.dwFlags |= STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
        }
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + launchGta.wstring() + L"\" " + extraArgs;
        // Start LaunchGTAIV.exe suspended and inject FourMClient.dll into it as a LaunchHelper.
        // Inside LaunchGTAIV.exe, FourMClient.dll hooks CreateProcessA/W so GTAIV.exe is created
        // CREATE_SUSPENDED and receives FourMClient.dll BEFORE instruction #0 runs (essential for
        // virtual common/data/images.txt, vehicles.ide, handling.dat, and pool expansion patches).
        if (!CreateProcessW(launchGta.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi)) {
            std::wcerr << L"Failed to start LaunchGTAIV.exe: " << GetLastError() << L"\n";
            return 3;
        }
        InjectDllIntoProcess(pi.hProcess, dllPath);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        DWORD gtaPid = 0;
        for (int i = 0; i < 600; ++i) { // wait up to 30s for LaunchGTAIV.exe to spawn a NEW GTAIV.exe
            for (DWORD pid : FindAllProcessesByName(L"GTAIV.exe")) {
                if (existingPids.find(pid) == existingPids.end()) {
                    gtaPid = pid;
                    break;
                }
            }
            if (gtaPid != 0) break;
            Sleep(50);
        }
        if (gtaPid == 0) {
            std::wcerr << L"Timed out waiting for GTAIV.exe from LaunchGTAIV.exe.\n";
            return 7;
        }

        // Ensure FourMClient.dll is present in case LaunchGTAIV skipped our CreateProcess hook.
        HANDLE hGta = OpenProcess(PROCESS_ALL_ACCESS, FALSE, gtaPid);
        if (!hGta) {
            std::wcerr << L"OpenProcess(GTAIV.exe) failed: " << GetLastError() << L"\n";
            return 8;
        }
        bool alreadyInjected = false;
        std::wstring wantName = std::filesystem::path(dllPath).filename().wstring();
        HANDLE modSnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, gtaPid);
        if (modSnap != INVALID_HANDLE_VALUE) {
            MODULEENTRY32W me{};
            me.dwSize = sizeof(me);
            if (Module32FirstW(modSnap, &me)) {
                do {
                    if (_wcsicmp(me.szModule, wantName.c_str()) == 0) {
                        alreadyInjected = true;
                        break;
                    }
                } while (Module32NextW(modSnap, &me));
            }
            CloseHandle(modSnap);
        }
        bool ok = alreadyInjected ? true : InjectDllIntoProcess(hGta, dllPath);
        CloseHandle(hGta);
        return ok ? 0 : 6;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring exeCmd = L"\"" + exePath + L"\" " + extraArgs;

    if (!CreateProcessW(exePath.c_str(), exeCmd.data(), nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, workDir.c_str(), &si, &pi)) {
        std::wcerr << L"CreateProcessW failed: " << GetLastError() << L"\n";
        return 3;
    }

    bool ok = InjectDllIntoProcess(pi.hProcess, dllPath);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    return ok ? 0 : 6;
}
