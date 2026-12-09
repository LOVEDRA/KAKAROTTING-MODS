#include "boot_log.h"
#include <windows.h>
#include <fstream>
#include <mutex>

static std::mutex g_logMtx;
static bool g_cleared = false;

namespace BootLog {

void Write(const std::string& msg) {
    std::lock_guard<std::mutex> lk(g_logMtx);
    std::ios::openmode mode = g_cleared ? std::ios::app : std::ios::trunc;
    g_cleared = true;
    std::ofstream out("KakarotModMenu_boot.log", mode);
    if (out) {
        out << "[" << GetTickCount64() << "] " << msg << "\n";
        out.flush();
    }
}

} // namespace BootLog
