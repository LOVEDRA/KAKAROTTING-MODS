#pragma once
#include <windows.h>
#include <xinput.h>

namespace XInputProxy {
    DWORD GetStateDirect(DWORD userIndex, XINPUT_STATE* pState);
}
