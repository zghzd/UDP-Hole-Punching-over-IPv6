#include <iostream>
#include <windows.h>
#include <stdint.h>
#include <fstream>
#include <string>
#include <chrono>
#include <thread>
#include <atomic>
#include "cjava_uhp6.hpp"

#define DEFAULT_PORT 32000
#define DEFAULT_LISTEN 32001

LONG WINAPI GlobalCrashHandler(EXCEPTION_POINTERS * pExceptionInfo) {
    DWORD exceptionCode = pExceptionInfo->ExceptionRecord->ExceptionCode;
    void* exceptionAddress = pExceptionInfo->ExceptionRecord->ExceptionAddress;

    HANDLE hFile = CreateFileA(
        "err_crash.log",
        GENERIC_WRITE,
        FILE_SHARE_READ,
        NULL,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (hFile != INVALID_HANDLE_VALUE) {
        static char buffer[256];
        int len = sprintf_s(buffer,
            "[FATAL] Crash at 0x%p, Code: 0x%08X (Time: %lld)\n",
            exceptionAddress,
            exceptionCode,
            __int64(time(nullptr))
        );
        DWORD bytesWritten;
        WriteFile(hFile, buffer, len, &bytesWritten, NULL);
        CloseHandle(hFile);
    }

    HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hConsole != INVALID_HANDLE_VALUE && hConsole != NULL) {
        const char* msg = "[FATAL] Crash occurred! See err_crash.log\n";
        DWORD written;
        WriteFile(hConsole, msg, (DWORD)strlen(msg), &written, NULL);
    }

    return EXCEPTION_EXECUTE_HANDLER;
}

static std::string Trim(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\n\r");
    return str.substr(first, last - first + 1);
}
static bool ReadConfig(const std::string& configPath, int& outPort, int& outListen, std::string& outKey) {
    std::ifstream file(configPath);
    if (!file.is_open()) return false;

    outPort = DEFAULT_PORT;
    outListen = DEFAULT_LISTEN;
    outKey = "a0";

    std::string line;
    while (std::getline(file, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Trim(line.substr(0, eq));
        std::string value = Trim(line.substr(eq + 1));
        if (key == "port") {
            outPort = std::stoi(value);
        }
        else if (key == "listen") {
            outListen = std::stoi(value);
        }
        else if (key == "key") {
            outKey = value;
        }
    }
    return true;
}

int main(int argc, char* argv[]) {
    std::cout << "UDP-Hole-Punching-over-IPv6\n"
        << "by 翊\n"
        << "version 0.1-beta\n";

    SetUnhandledExceptionFilter(GlobalCrashHandler);

    if (argc < 2) {
        std::cerr << "Usage: uhp6 <remote_ip> [remote_port]" << std::endl;
        return -1;
    }

    std::string remoteIp = argv[1];
    uint16_t remotePort = DEFAULT_PORT;
    if (argc >= 3) {
        try {
            remotePort = static_cast<uint16_t>(std::stoi(argv[2]));
        }
        catch (...) {
            std::cerr << "Invalid port number, using default " << DEFAULT_PORT << std::endl;
        }
    }

    int localPort, listenPort;
    std::string key;
    if (!ReadConfig("uhp6.config", localPort, listenPort, key)) {
        std::cerr << "Failed to read uhp6.config, using defaults (port=32000, listen=32001, key=a0)" << std::endl;
        localPort = DEFAULT_PORT;
        listenPort = DEFAULT_LISTEN;
        key = "a0";
    }

    if (localPort == listenPort) {
        std::cerr << "ERROR: port and listen cannot be the same value!" << std::endl;
        return -1;
    }

    std::cout << "Local port: " << localPort << ", Listen port: " << listenPort << std::endl;
    std::cout << "Remote: [" << remoteIp << "]:" << remotePort << std::endl;

    auto& bridge = CJavaUhp6::GetInstance();
    std::chrono::steady_clock::time_point lastSignalTime = std::chrono::steady_clock::now();

    bridge.setSignalHandler([&](const std::string& data) -> bool {
        lastSignalTime = std::chrono::steady_clock::now();
        if (data == key) {
            return true;
        }
        return false;
        });

    if (!bridge.Initialize(".", "uhp6.config", remoteIp, remotePort)) {
        std::cerr << "JVM initialization failed!" << std::endl;
        return -1;
    }
    bool hp_suc = false;
    for (int i = 0; i < 2; ++i) {
        if (!bridge.sendSignal(key)) {
            std::cerr << "Failed to send signal." << std::endl;
        }
        if (bridge.getLastSignalResult()) {
            hp_suc = true;
            break;
        }
    }
    if (!hp_suc) {
        std::cerr << "Failed to punching! Now try 5ms." << std::endl;
        for (int i = 0; i < 5; ++i) {
            if (!bridge.sendSignal(key)) {
                std::cerr << "Failed to send signal." << std::endl;
            }
            if (bridge.getLastSignalResult()) {
                hp_suc = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    if (!hp_suc) {
        std::cerr << "Failed to punching! Now try 3s." << std::endl;
        for (int i = 0; i < 20; ++i) {
            if (!bridge.sendSignal(key)) {
                std::cerr << "Failed to send signal." << std::endl;
            }
            if (bridge.getLastSignalResult()) {
                hp_suc = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::seconds(3));
        }
    }
    if (!hp_suc) {
        std::cerr << "Failed to punching!" << std::endl;
        bridge.Shutdown();
        return -1;
    }

    if (!bridge.startForwarding()) {
        std::cerr << "Failed to start forwarding!" << std::endl;
        bridge.Shutdown();
        return -1;
    }
    int fail_cout = 0;
    while (true) {
        if (!bridge.getLastSignalResult()) {
            ++fail_cout;
        }
        if (bridge.getLastSignalResult()) {
            fail_cout = 0;
        }
        if (fail_cout == 5) {
            std::cerr << "Failed! Signal time out!" << std::endl;
            break;
        }
        bridge.sendSignal(key);
        auto now = std::chrono::steady_clock::now();
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(now - lastSignalTime).count();
        if (elapsed > 30) {
            std::cerr << "Heartbeat timeout! No signal received for " << elapsed << " seconds." << std::endl;
            break;
        }
        std::this_thread::sleep_for(std::chrono::seconds(5));//5s一次心跳
    }

    bridge.Shutdown();
    return 0;
}