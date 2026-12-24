// MHW Quest Autostart
// Stracker's Loader plugin for Monster Hunter: World (Steam build 421810 / 15.23).
//
// When the local player is the quest host, the mod watches the game's own
// uGUIQuestPrepare state. Once the host and every current party member are
// ready and pass the game's own per-member check, it calls the game's own
// quest-departure routine. If the game's departure confirmation dialog is
// open instead, it presses the dialog's confirm handler and asks the game UI
// to close the dialog window. It does not require a full 4-player party.
//
// No external dependencies: no CRT, only KERNEL32.dll.
// The plugin does not write any files or logs.

// Prototypes needed by MinGW's intrinsic headers when building without CRT.
extern "C" {
void* malloc(__SIZE_TYPE__);
void free(void*);
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>

extern "C" {

void* memcpy(void* dst, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    while (n--) *d++ = *s++;
    return dst;
}

void* memset(void* dst, int value, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    while (n--) *d++ = (unsigned char)value;
    return dst;
}

} // extern "C"

namespace {

// RVAs in MonsterHunterWorld.exe (Steam 15.23, build 66D13CB6).
const uint64_t RVA_UPDATE = 0x113e830; // uGUIQuestPrepare per-frame update body
const uint64_t RVA_DEPART = 0x113c280; // starts quest departure
const uint64_t RVA_DIALOG_OK = 0x1138850; // departure dialog confirm handler
const uint64_t RVA_DIALOG_CLOSE = 0x1ae2eb0; // UI manager: asks the dialog window to close
const uint64_t RVA_DLG_MGR = 0x51c4640; // UI/dialog manager pointer
const uint64_t RVA_VTABLE = 0x3224d18; // uGUIQuestPrepare vtable
const uint64_t RVA_VTABLE_FIRST = 0x11382d0;
const uint64_t RVA_GLOBAL_MGR = 0x51c46b8; // global quest/network manager pointer
const uint64_t RVA_HELPER_MGR = 0x500ed30; // manager pointer used by the member check
const uint64_t RVA_IS_ONLINE = 0x1b02720;  // bool fn(void* mgr, int)
const uint64_t RVA_LOCAL_INDEX = 0x1b007f0; // int fn(void* mgr, int)
const uint64_t RVA_CHECK_1B599A0 = 0x1b599a0; // bool fn(void* helper_mgr, int slot)

// Offsets inside uGUIQuestPrepare.
const size_t OFF_MODE = 0x28f0;          // current UI mode (2 = waiting, 4 = dialog, 5 = ready)
const size_t OFF_ROW_COUNT = 0x2914;     // number of active/current member rows
const size_t OFF_ROW_MAP = 0x2918;       // int[4], row -> member slot
const size_t OFF_STATUS = 0x2928;        // int[4] per-member status (3 = ready)
const size_t OFF_DEPART_STARTED = 0x2b40; // departure already requested
const size_t OFF_IS_HOST = 0x2ba5;       // local player is quest host
const size_t OFF_LOCAL_READY = 0x2ba7;   // host ready flag used by mode 2

// Offset inside the manager used by 0x1b599a0.
const size_t OFF_MEMBER_IDS = 0x29500;   // uint32_t[4] member IDs checked by 0x1b599a0

// Offsets of the dialog window screen owned by the UI manager.
const size_t OFF_DLG_SCREEN = 0x13d60;   // active dialog window screen pointer
const size_t OFF_SCREEN_CLASS = 0xc;     // screen kind byte (0xe mask accepted by the close executor)
const size_t OFF_SCREEN_FLAGS = 0x2298;  // screen flags (0x80000011 = active/visible)
const size_t OFF_SCREEN_SUB = 0x29a0;    // screen dialog state flags (0x20 = closing)

const DWORD kDismissWindowMs = 3000; // stop asking to close after this long
const DWORD kDismissRetryMs = 200;   // ask again at most this often

const uint8_t kExpectedUpdate[15] = {
    0x48, 0x89, 0x4c, 0x24, 0x08, 0x55, 0x53, 0x56,
    0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56
};
const uint8_t kExpectedDepart[8] = {
    0x48, 0x89, 0x5c, 0x24, 0x20, 0x55, 0x48, 0x83
};
const uint8_t kExpectedDialogOk[14] = {
    0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x49, 0x8b,
    0x18, 0x48, 0x85, 0xdb, 0x74, 0x1c
};
const uint8_t kExpectedDialogClose[16] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74,
    0x24, 0x10, 0x48, 0x89, 0x7c, 0x24, 0x18, 0x55
};
const uint8_t kExpectedCheck1B599A0[16] = {
    0x48, 0x83, 0xec, 0x28, 0x48, 0x63, 0xc2, 0x8b,
    0x94, 0x81, 0x00, 0x95, 0x02, 0x00, 0x48, 0x8b
};

uint8_t* g_base = nullptr;
void* g_trampoline = nullptr;
void (*g_depart)(void*, int) = nullptr;
void (*g_dialogOk)(void*, void*, void**) = nullptr;
void (*g_dialogClose)(void*, int) = nullptr;
int g_fired = 0;
DWORD g_dismissUntil = 0;
DWORD g_dismissNextSend = 0;
const uint8_t* g_dismissScreen = nullptr; // dialog screen being closed

void CopyBytes(void* dst, const void* src, size_t n) {
    unsigned char* d = (unsigned char*)dst;
    const unsigned char* s = (const unsigned char*)src;
    while (n--) *d++ = *s++;
}

bool BytesEqual(const uint8_t* a, const uint8_t* b, size_t n) {
    while (n--) {
        if (*a++ != *b++) return false;
    }
    return true;
}

bool IsReadable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if ((mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
    uintptr_t end = (uintptr_t)p + n;
    uintptr_t regionEnd = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return end <= regionEnd;
}

bool TargetReady(uint8_t* base) {
    if (!IsReadable(base + RVA_UPDATE, sizeof(kExpectedUpdate))) return false;
    if (!IsReadable(base + RVA_DEPART, sizeof(kExpectedDepart))) return false;
    if (!IsReadable(base + RVA_DIALOG_OK, sizeof(kExpectedDialogOk))) return false;
    if (!IsReadable(base + RVA_DIALOG_CLOSE, sizeof(kExpectedDialogClose))) return false;
    if (!IsReadable(base + RVA_DLG_MGR, sizeof(uint64_t))) return false;
    if (!IsReadable(base + RVA_VTABLE, sizeof(uint64_t))) return false;
    if (!IsReadable(base + RVA_CHECK_1B599A0, sizeof(kExpectedCheck1B599A0))) return false;
    if (!IsReadable(base + RVA_HELPER_MGR, sizeof(uint64_t))) return false;
    if (!BytesEqual(base + RVA_UPDATE, kExpectedUpdate, sizeof(kExpectedUpdate))) return false;
    if (!BytesEqual(base + RVA_DEPART, kExpectedDepart, sizeof(kExpectedDepart))) return false;
    if (!BytesEqual(base + RVA_DIALOG_OK, kExpectedDialogOk, sizeof(kExpectedDialogOk))) return false;
    if (!BytesEqual(base + RVA_DIALOG_CLOSE, kExpectedDialogClose, sizeof(kExpectedDialogClose))) return false;
    if (!BytesEqual(base + RVA_CHECK_1B599A0, kExpectedCheck1B599A0, sizeof(kExpectedCheck1B599A0))) return false;
    uint64_t first = 0;
    CopyBytes(&first, base + RVA_VTABLE, sizeof(first));
    return first == (uint64_t)(base + RVA_VTABLE_FIRST);
}

void DetourUpdate(void* self);

bool InstallHook(uint8_t* base) {
    uint8_t* target = base + RVA_UPDATE;

    uint8_t* tramp = (uint8_t*)VirtualAlloc(nullptr, 64,
                                            MEM_COMMIT | MEM_RESERVE,
                                            PAGE_READWRITE);
    if (!tramp) return false;

    // Copy the 15-byte prologue that the jump overwrites.
    CopyBytes(tramp, target, sizeof(kExpectedUpdate));

    // Trampoline tail: jump back to target + 15.
    uint8_t* p = tramp + sizeof(kExpectedUpdate);
    *p++ = 0x48;
    *p++ = 0xB8;
    uint64_t resume = (uint64_t)(target + sizeof(kExpectedUpdate));
    CopyBytes(p, &resume, sizeof(resume));
    p += sizeof(resume);
    *p++ = 0xFF;
    *p++ = 0xE0;

    DWORD oldProtect = 0;
    if (!VirtualProtect(tramp, 64, PAGE_EXECUTE_READ, &oldProtect)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), tramp, 64);

    // Detour: mov rax, DetourUpdate; jmp rax; nop; nop; nop
    uint8_t patch[15];
    patch[0] = 0x48;
    patch[1] = 0xB8;
    uint64_t detour = (uint64_t)&DetourUpdate;
    CopyBytes(patch + 2, &detour, sizeof(detour));
    patch[10] = 0xFF;
    patch[11] = 0xE0;
    patch[12] = 0x90;
    patch[13] = 0x90;
    patch[14] = 0x90;

    g_trampoline = tramp;

    if (!VirtualProtect(target, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        VirtualFree(tramp, 0, MEM_RELEASE);
        g_trampoline = nullptr;
        return false;
    }
    CopyBytes(target, patch, sizeof(patch));
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(patch));
    VirtualProtect(target, sizeof(patch), oldProtect, &oldProtect);
    return true;
}

// Ask the UI manager to close the departure dialog window. The game sends
// the same request (0x1ae2eb0) when the dialog is answered through its own
// button handler. The mod calls the confirm handler directly, so it sends
// this request itself while the dialog window is still active.
// Returns 1 when a request was sent, 2 when the latched dialog screen is
// gone, 3 when the close was applied, 0 while waiting.
int DismissDialog(DWORD now) {
    if (!g_dialogClose) return 0;
    void* dlgMgr = nullptr;
    if (!IsReadable(g_base + RVA_DLG_MGR, sizeof(dlgMgr))) return 0;
    CopyBytes(&dlgMgr, g_base + RVA_DLG_MGR, sizeof(dlgMgr));
    if (!dlgMgr) return 0;
    if (!IsReadable((const uint8_t*)dlgMgr + OFF_DLG_SCREEN, sizeof(void*))) return 0;
    const uint8_t* screen = nullptr;
    CopyBytes(&screen, (const uint8_t*)dlgMgr + OFF_DLG_SCREEN, sizeof(screen));

    if (g_dismissScreen) {
        // Keep the first dialog screen that was asked to close. Stop when it
        // goes away or when the game applied the close to it.
        if (screen != g_dismissScreen) return 2;
        if (!IsReadable(screen + OFF_SCREEN_FLAGS, 4)) return 0;
        uint32_t flags = 0;
        CopyBytes(&flags, screen + OFF_SCREEN_FLAGS, 4);
        if ((flags & 0xA0u) != 0) return 3;
    } else {
        if (!screen) return 0;
        if (!IsReadable(screen + OFF_SCREEN_CLASS, 1)) return 0;
        if (!IsReadable(screen + OFF_SCREEN_FLAGS, 4)) return 0;
        if (!IsReadable(screen + OFF_SCREEN_SUB, 4)) return 0;
        uint8_t screenClass = 0;
        uint32_t flags = 0;
        uint32_t sub = 0;
        CopyBytes(&screenClass, screen + OFF_SCREEN_CLASS, 1);
        CopyBytes(&flags, screen + OFF_SCREEN_FLAGS, 4);
        CopyBytes(&sub, screen + OFF_SCREEN_SUB, 4);
        // Same checks as the game's close executor (0x141ad4cb0): only an
        // active/visible dialog window of an accepted kind that is not
        // already closing is asked to close.
        if ((screenClass & 0x0eu) == 0) return 0;
        if ((flags & 0x80000011u) == 0) return 0;
        if ((sub & 0x20u) != 0) return 0;
        g_dismissScreen = screen;
        g_dismissNextSend = now;
    }

    if ((int32_t)(now - g_dismissNextSend) < 0) return 0;
    g_dismissNextSend = now + kDismissRetryMs;
    g_dialogClose(dlgMgr, 0);
    return 1;
}

typedef void (*UpdateFn)(void*);
typedef bool (*IsOnlineFn)(void*, int);
typedef int (*GetLocalIndexFn)(void*, int);
typedef bool (*SlotCheckFn)(void*, int);

void DetourUpdate(void* self) {
    UpdateFn original = (UpdateFn)g_trampoline;
    if (!original) return;

    // Let the game finish its per-frame state update first, so the
    // member list and readiness flags are current.
    original(self);

    if (!self || !g_base) return;
    const uint8_t* obj = (const uint8_t*)self;

    uint64_t vtable = 0;
    CopyBytes(&vtable, obj, sizeof(vtable));
    if (vtable != (uint64_t)(g_base + RVA_VTABLE)) return;

    int mode = 0;
    CopyBytes(&mode, obj + OFF_MODE, sizeof(mode));

    // After the dialog's confirm handler was called, keep asking the UI
    // manager to close the dialog window until the close is applied or the
    // window is gone. This runs while the departure/loading modes (6, 8, 9)
    // are active as well.
    if (g_dismissUntil != 0) {
        DWORD now = GetTickCount();
        if ((int32_t)(now - g_dismissUntil) >= 0) {
            g_dismissUntil = 0;
            g_dismissScreen = nullptr;
        } else {
            int result = DismissDialog(now);
            if (result >= 2) {
                g_dismissUntil = 0;
                g_dismissScreen = nullptr;
            }
        }
    }

    if (mode < 2 || mode > 5) {
        g_fired = 0;
        return;
    }
    if (g_fired) return;
    if (obj[OFF_DEPART_STARTED] != 0) return;

    // Only the quest host may start the departure.
    if (obj[OFF_IS_HOST] == 0) return;

    // Find which row belongs to the local player, the same way the game's
    // update does. Offline, the game treats row 0 as local.
    int localIndex = 0;
    void* mgr = nullptr;
    CopyBytes(&mgr, g_base + RVA_GLOBAL_MGR, sizeof(mgr));
    if (mgr) {
        IsOnlineFn isOnline = (IsOnlineFn)(g_base + RVA_IS_ONLINE);
        if (isOnline(mgr, 0)) {
            GetLocalIndexFn getLocal = (GetLocalIndexFn)(g_base + RVA_LOCAL_INDEX);
            localIndex = getLocal(mgr, 0);
        }
    }

    // Mode 5 = local player pressed Ready to Depart.
    // Mode 2 = host waiting-ready path; +0x2ba7 is its local-ready flag.
    // Mode 4 = departure confirmation dialog; the host row shows status 3.
    bool localReady = false;
    if (mode == 5) {
        localReady = true;
    } else if (mode == 2) {
        localReady = (obj[OFF_LOCAL_READY] != 0);
    } else if (mode == 4) {
        if (localIndex >= 0 && localIndex <= 3) {
            int localStatus = 0;
            CopyBytes(&localStatus, obj + OFF_STATUS + (size_t)localIndex * sizeof(int), sizeof(localStatus));
            localReady = (localStatus == 3);
        }
    }
    if (!localReady) return;

    int rowCount = 0;
    CopyBytes(&rowCount, obj + OFF_ROW_COUNT, sizeof(rowCount));
    if (rowCount < 1 || rowCount > 4) return;

    int rows[4] = {0, 0, 0, 0};
    CopyBytes(rows, obj + OFF_ROW_MAP, sizeof(rows));

    // Every current (active) member other than the local player must be
    // ready (status 3) and pass the game's own per-member check. Empty/open
    // slots are not in the active row list, so partial parties are accepted.
    for (int i = 0; i < rowCount; ++i) {
        int slot = rows[i];
        if (slot < 0 || slot > 3) return;
        if (slot == localIndex) continue;
        int status = 0;
        CopyBytes(&status, obj + OFF_STATUS + (size_t)slot * sizeof(int), sizeof(status));
        if (status != 3) return;

        // The game's own all-ready check also calls 0x1b599a0 for every
        // active non-local member. Status 3 alone can come from the ready-up
        // flag even when the game's own check is false, so require this too.
        void* helperMgr = nullptr;
        CopyBytes(&helperMgr, g_base + RVA_HELPER_MGR, sizeof(helperMgr));
        if (!helperMgr) return;
        if (!IsReadable((const uint8_t*)helperMgr + OFF_MEMBER_IDS, 16)) return;
        SlotCheckFn checkMember = (SlotCheckFn)(g_base + RVA_CHECK_1B599A0);
        if (!checkMember(helperMgr, slot)) return;
    }

    g_fired = 1;
    if (mode == 4) {
        // Press the game's own confirm button for the open departure dialog.
        // The handler calls the same depart function and marks the dialog
        // as answered.
        if (g_dialogOk) {
            void* selfPtr = self;
            g_dialogOk(nullptr, nullptr, &selfPtr);
            DWORD now = GetTickCount();
            g_dismissUntil = now + kDismissWindowMs;
            g_dismissNextSend = now;
            g_dismissScreen = nullptr;
            DismissDialog(now);
        }
    } else if (g_depart) {
        g_depart(self, 0);
    }
}

DWORD WINAPI WorkerThread(LPVOID) {
    for (;;) {
        HMODULE exe = GetModuleHandleW(nullptr);
        uint8_t* base = (uint8_t*)exe;
        if (base && TargetReady(base)) {
            g_base = base;
            g_depart = (void (*)(void*, int))(base + RVA_DEPART);
            g_dialogOk = (void (*)(void*, void*, void**))(base + RVA_DIALOG_OK);
            g_dialogClose = (void (*)(void*, int))(base + RVA_DIALOG_CLOSE);
            InstallHook(base);
            return 0;
        }
        Sleep(250);
    }
}

} // namespace

extern "C" BOOL WINAPI DllMainCRTStartup(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        HANDLE thread = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}
