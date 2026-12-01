#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <iostream>
#include <string>

namespace {

void ensureProcessedInput()
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(input, &mode)) {
        SetConsoleMode(input, mode | ENABLE_PROCESSED_INPUT);
    }
}

bool readLine(std::string &line)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(input, &mode))
        return static_cast<bool>(std::getline(std::cin, line));
    std::wstring wide;
    wchar_t character = 0;
    DWORD count = 0;
    while (ReadConsoleW(input, &character, 1, &count, nullptr) && count == 1) {
        if (character == L'\n') break;
        wide.push_back(character);
    }
    if (wide.empty() && character != L'\n') return false;
    line.assign(WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), int(wide.size()), line.data(), int(line.size()), nullptr, nullptr);
    return true;
}

void writeText(const std::string &text)
{
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(output, &mode)) {
        std::cout << text << std::flush;
        return;
    }
    std::cout << std::flush;
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), wide.data(), int(wide.size()));
    DWORD written = 0;
    WriteConsoleW(output, wide.data(), DWORD(wide.size()), &written, nullptr);
}

} // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOFBF, 64 * 1024);
    if (argc > 1 && std::string(argv[1]) == "interrupt-bytes") {
        HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
        DWORD originalMode = 0;
        if (!GetConsoleMode(input, &originalMode)) return 60;
        const DWORD rawMode = (originalMode & ~(ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT))
            | ENABLE_VIRTUAL_TERMINAL_INPUT;
        if (!SetConsoleMode(input, rawMode)) return 61;
        std::cout << "\r\nspan_interrupt_bytes_ready\r\n" << std::flush;
        std::string received;
        char buffer[64];
        while (received.find(char(0x03)) == std::string::npos) {
            DWORD count = 0;
            if (!ReadFile(input, buffer, sizeof(buffer), &count, nullptr) || count == 0) return 62;
            received.append(buffer, buffer + count);
            if (received == "\x1b[200~") std::cout << "\r\nspan_paste_begin_received\r\n" << std::flush;
        }
        const char *digits = "0123456789abcdef";
        std::string hex;
        for (unsigned char byte : received) {
            hex += digits[byte >> 4];
            hex += digits[byte & 15];
        }
        SetConsoleMode(input, originalMode);
        std::cout << "\r\nspan_interrupt_bytes=" << hex << "\r\n" << std::flush;
        return 0;
    }

    ensureProcessedInput();
    DWORD outputMode = 0;
    const bool attachedToConsole = GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &outputMode);
    std::cout << "\r\nspan_child_ready\r\nspan_child_console=" << (attachedToConsole ? "1" : "0") << "\r\n"
              << std::flush;

    std::string line;
    while (readLine(line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "size") {
            CONSOLE_SCREEN_BUFFER_INFO info{};
            if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) {
                const int columns = info.srWindow.Right - info.srWindow.Left + 1;
                const int rows = info.srWindow.Bottom - info.srWindow.Top + 1;
                std::cout << "span_child_size=" << columns << "x" << rows << "\r\n" << std::flush;
            } else {
                std::cout << "span_child_size=error\r\n" << std::flush;
            }
            continue;
        }
        writeText("span_child_echo=" + line + "\r\n");
        if (line == "exit") return 7;
    }
    return 8;
}
