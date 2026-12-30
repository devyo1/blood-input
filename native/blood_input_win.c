// Windows backend: SendInput to send, low-level hooks to listen, RegisterHotKey for hotkeys.
//
// Hooks and hotkeys need a thread that pumps messages. Each gets its own thread here, which only
// copies events into a fixed queue. Blood code reads the queue and never runs inside a hook.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "blood_input.h"

static int32_t last_error(void) {
    DWORD code = GetLastError();
    // Windows does not always say why it refused input; the usual cause is a protected window.
    if (code == 0 || code == ERROR_ACCESS_DENIED) return BLOOD_INPUT_BLOCKED;
    return code <= INT32_MAX ? (int32_t)code : BLOOD_INPUT_BLOCKED;
}

// Coordinates are physical pixels, whatever DPI mode the calling program runs in.
static DPI_AWARENESS_CONTEXT enter_pixels(void) {
    return SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

static void leave_pixels(DPI_AWARENESS_CONTEXT previous) {
    if (previous != NULL) SetThreadDpiAwarenessContext(previous);
}

// ---- Sending ----------------------------------------------------------------------------------

static int32_t send_all(INPUT *inputs, UINT count) {
    SetLastError(0);
    return SendInput(count, inputs, sizeof(INPUT)) == count ? BLOOD_INPUT_OK : last_error();
}

static bool is_extended(uint32_t code) {
    if (code & BLOOD_INPUT_KEY_EXTENDED) return true;
    switch (code) {
    case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME:
    case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
    case VK_INSERT: case VK_DELETE: case VK_SNAPSHOT:
    case VK_LWIN: case VK_RWIN: case VK_APPS: case VK_SLEEP:
    case VK_DIVIDE: case VK_NUMLOCK: case VK_RCONTROL: case VK_RMENU:
        return true;
    default:
        return code >= VK_BROWSER_BACK && code <= VK_LAUNCH_APP2;
    }
}

static bool is_key(uint32_t code) {
    if (code == (VK_RETURN | BLOOD_INPUT_KEY_EXTENDED)) return true;
    // 1 to 6 are mouse buttons except 3 (Cancel); 0xE7 is the marker used for Unicode text.
    return code == VK_CANCEL || (code > VK_XBUTTON2 && code < 0xFF && code != VK_PACKET);
}

static INPUT key_input(uint32_t code, bool down) {
    INPUT input;
    memset(&input, 0, sizeof input);
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = (WORD)(code & 0xFFu);
    input.ki.wScan = (WORD)(MapVirtualKeyW(code & 0xFFu, MAPVK_VK_TO_VSC) & 0xFFu);
    input.ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (is_extended(code) ? KEYEVENTF_EXTENDEDKEY : 0);
    return input;
}

int32_t blood_input_key(uint32_t code, uint32_t down) {
    if (!is_key(code)) return BLOOD_INPUT_INVALID;
    INPUT input = key_input(code, down != 0);
    return send_all(&input, 1);
}

int32_t blood_input_text(const uint8_t *text, size_t len) {
    if (len == 0) return BLOOD_INPUT_OK;
    if (text == NULL || len > 1u << 20) return BLOOD_INPUT_INVALID;
    int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, NULL, 0);
    if (units <= 0) return BLOOD_INPUT_INVALID;
    wchar_t *wide = malloc((size_t)units * sizeof *wide);
    INPUT *inputs = calloc((size_t)units * 2, sizeof *inputs);
    int32_t status = BLOOD_INPUT_NO_MEMORY;
    if (wide != NULL && inputs != NULL) {
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, wide, units);
        UINT count = 0;
        for (int i = 0; i < units; i++) {
            wchar_t unit = wide[i];
            if (unit == L'\r' && i + 1 < units && wide[i + 1] == L'\n') continue;
            if (unit == L'\n' || unit == L'\r' || unit == L'\t') {
                uint32_t code = unit == L'\t' ? VK_TAB : VK_RETURN;
                inputs[count++] = key_input(code, true);
                inputs[count++] = key_input(code, false);
                continue;
            }
            for (int up = 0; up < 2; up++) {
                INPUT *input = &inputs[count++];
                input->type = INPUT_KEYBOARD;
                input->ki.wScan = (WORD)unit;
                input->ki.dwFlags = KEYEVENTF_UNICODE | (up ? KEYEVENTF_KEYUP : 0);
            }
        }
        status = send_all(inputs, count);
    }
    free(inputs);
    free(wide);
    return status;
}

int32_t blood_input_screen(BloodInputRect *out) {
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    out->x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    out->y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    out->width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    out->height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    leave_pixels(previous);
    return out->width > 0 && out->height > 0 ? BLOOD_INPUT_OK : BLOOD_INPUT_BLOCKED;
}

// SendInput wants 0..65535 across the whole desktop. Rounding up makes Windows, which rounds
// down, land on the exact pixel.
static LONG normalize(int32_t value, int32_t origin, int32_t size) {
    int64_t offset = (int64_t)value - origin;
    if (offset < 0) offset = 0;
    if (offset > size - 1) offset = size - 1;
    return (LONG)((offset * 65536 + size - 1) / size);
}

int32_t blood_input_mouse_move_to(int32_t x, int32_t y) {
    BloodInputRect screen;
    int32_t status = blood_input_screen(&screen);
    if (status != BLOOD_INPUT_OK) return status;
    INPUT input;
    memset(&input, 0, sizeof input);
    input.type = INPUT_MOUSE;
    input.mi.dx = normalize(x, screen.x, screen.width);
    input.mi.dy = normalize(y, screen.y, screen.height);
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    status = send_all(&input, 1);
    // Windows can apply the move a moment later, and a `move_by` would then start from the old
    // place. Wait for it, but not for long: the user or a confined pointer may keep it elsewhere.
    ULONGLONG deadline = GetTickCount64() + 20;
    BloodInputRect at;
    while (status == BLOOD_INPUT_OK && blood_input_mouse_position(&at) == BLOOD_INPUT_OK
        && (at.x != x || at.y != y) && GetTickCount64() < deadline) {
        Sleep(1);
    }
    return status;
}

int32_t blood_input_mouse_move_by(int32_t dx, int32_t dy) {
    // A relative SendInput is changed by the user's pointer speed, so move to an exact pixel.
    BloodInputRect at;
    int32_t status = blood_input_mouse_position(&at);
    if (status != BLOOD_INPUT_OK) return status;
    int64_t x = (int64_t)at.x + dx, y = (int64_t)at.y + dy;
    if (x > INT32_MAX) x = INT32_MAX;
    if (x < INT32_MIN) x = INT32_MIN;
    if (y > INT32_MAX) y = INT32_MAX;
    if (y < INT32_MIN) y = INT32_MIN;
    return blood_input_mouse_move_to((int32_t)x, (int32_t)y);
}

int32_t blood_input_mouse_button(uint32_t button, uint32_t down) {
    static const DWORD flags[5][2] = {
        {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_LEFTDOWN},
        {MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_RIGHTDOWN},
        {MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_MIDDLEDOWN},
        {MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN},
        {MOUSEEVENTF_XUP, MOUSEEVENTF_XDOWN},
    };
    if (button < 1 || button > 5) return BLOOD_INPUT_INVALID;
    INPUT input;
    memset(&input, 0, sizeof input);
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = flags[button - 1][down != 0];
    if (button >= 4) input.mi.mouseData = button == 4 ? XBUTTON1 : XBUTTON2;
    return send_all(&input, 1);
}

int32_t blood_input_mouse_scroll(int32_t delta_x, int32_t delta_y) {
    INPUT inputs[2];
    UINT count = 0;
    memset(inputs, 0, sizeof inputs);
    if (delta_y != 0) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
        inputs[count++].mi.mouseData = (DWORD)delta_y;
    }
    if (delta_x != 0) {
        inputs[count].type = INPUT_MOUSE;
        inputs[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
        inputs[count++].mi.mouseData = (DWORD)delta_x;
    }
    return count == 0 ? BLOOD_INPUT_OK : send_all(inputs, count);
}

int32_t blood_input_mouse_position(BloodInputRect *out) {
    POINT point;
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    SetLastError(0);
    BOOL ok = GetCursorPos(&point);
    int32_t status = ok ? BLOOD_INPUT_OK : last_error();
    leave_pixels(previous);
    memset(out, 0, sizeof *out);
    if (ok) {
        out->x = point.x;
        out->y = point.y;
    }
    return status;
}

// ---- Waiting ----------------------------------------------------------------------------------

// Sleeps until `ready` is signalled. False once `deadline` passes; UINT32_MAX waits forever.
static bool sleep_until(CONDITION_VARIABLE *ready, SRWLOCK *lock, uint32_t timeout_ms, ULONGLONG deadline) {
    DWORD wait = INFINITE;
    if (timeout_ms != UINT32_MAX) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        wait = (DWORD)(deadline - now);
    }
    // A timeout here loops back so the queue is checked once more before giving up.
    SleepConditionVariableSRW(ready, lock, wait, 0);
    return true;
}

// ---- Listening --------------------------------------------------------------------------------

#define EVENT_CAP 4096u

static SRWLOCK listen_life = SRWLOCK_INIT;   // held while starting or stopping
static HANDLE listen_thread;
static DWORD listen_thread_id;

static SRWLOCK listen_lock = SRWLOCK_INIT;   // guards everything below
static CONDITION_VARIABLE listen_ready = CONDITION_VARIABLE_INIT;
static bool listen_running;
static BloodInputEvent events[EVENT_CAP];
static uint32_t event_head, event_count;
static uint64_t event_dropped;

static bool key_held[512];                   // only touched by the hook thread

static void push_event(const BloodInputEvent *event) {
    AcquireSRWLockExclusive(&listen_lock);
    if (event->kind == BLOOD_INPUT_MOVE && event_count > EVENT_CAP / 2) {
        // A slow reader loses intermediate positions first, never keys or clicks.
        BloodInputEvent *tail = &events[(event_head + event_count - 1) % EVENT_CAP];
        if (tail->kind == BLOOD_INPUT_MOVE && tail->flags == event->flags) {
            *tail = *event;
            ReleaseSRWLockExclusive(&listen_lock);
            return;
        }
    }
    if (event_count == EVENT_CAP) {
        event_dropped++;
    } else {
        events[(event_head + event_count) % EVENT_CAP] = *event;
        event_count++;
    }
    ReleaseSRWLockExclusive(&listen_lock);
    WakeConditionVariable(&listen_ready);
}

static LRESULT CALLBACK keyboard_hook(int action, WPARAM message, LPARAM param) {
    if (action == HC_ACTION) {
        const KBDLLHOOKSTRUCT *info = (const KBDLLHOOKSTRUCT *)param;
        BloodInputEvent event = {0};
        bool up = (info->flags & LLKHF_UP) != 0;
        event.kind = up ? BLOOD_INPUT_KEY_UP : BLOOD_INPUT_KEY_DOWN;
        event.code = info->vkCode & 0xFFu;
        if (event.code == VK_RETURN && (info->flags & LLKHF_EXTENDED)) event.code |= BLOOD_INPUT_KEY_EXTENDED;
        if (info->flags & LLKHF_INJECTED) event.flags |= BLOOD_INPUT_FLAG_INJECTED;
        // Typed Unicode text all shares one code, so "held" means nothing for it.
        if (event.code != VK_PACKET) {
            if (!up && key_held[event.code]) event.flags |= BLOOD_INPUT_FLAG_REPEAT;
            key_held[event.code] = !up;
        }
        event.time_ms = info->time;
        push_event(&event);
    }
    return CallNextHookEx(NULL, action, message, param);
}

static LRESULT CALLBACK mouse_hook(int action, WPARAM message, LPARAM param) {
    if (action == HC_ACTION) {
        const MSLLHOOKSTRUCT *info = (const MSLLHOOKSTRUCT *)param;
        BloodInputEvent event = {0};
        uint32_t extra = HIWORD(info->mouseData) == XBUTTON2 ? 5 : 4;
        switch (message) {
        case WM_MOUSEMOVE: event.kind = BLOOD_INPUT_MOVE; break;
        case WM_LBUTTONDOWN: event.kind = BLOOD_INPUT_BUTTON_DOWN; event.code = 1; break;
        case WM_LBUTTONUP: event.kind = BLOOD_INPUT_BUTTON_UP; event.code = 1; break;
        case WM_RBUTTONDOWN: event.kind = BLOOD_INPUT_BUTTON_DOWN; event.code = 2; break;
        case WM_RBUTTONUP: event.kind = BLOOD_INPUT_BUTTON_UP; event.code = 2; break;
        case WM_MBUTTONDOWN: event.kind = BLOOD_INPUT_BUTTON_DOWN; event.code = 3; break;
        case WM_MBUTTONUP: event.kind = BLOOD_INPUT_BUTTON_UP; event.code = 3; break;
        case WM_XBUTTONDOWN: event.kind = BLOOD_INPUT_BUTTON_DOWN; event.code = extra; break;
        case WM_XBUTTONUP: event.kind = BLOOD_INPUT_BUTTON_UP; event.code = extra; break;
        case WM_MOUSEWHEEL: event.kind = BLOOD_INPUT_WHEEL; event.delta = (SHORT)HIWORD(info->mouseData); break;
        case WM_MOUSEHWHEEL: event.kind = BLOOD_INPUT_HWHEEL; event.delta = (SHORT)HIWORD(info->mouseData); break;
        default: break;
        }
        if (event.kind != 0) {
            event.x = info->pt.x;
            event.y = info->pt.y;
            if (info->flags & LLMHF_INJECTED) event.flags |= BLOOD_INPUT_FLAG_INJECTED;
            event.time_ms = info->time;
            push_event(&event);
        }
    }
    return CallNextHookEx(NULL, action, message, param);
}

typedef struct ListenStart {
    uint32_t watch;
    int32_t status;
    HANDLE ready;
} ListenStart;

static void set_listening(bool on) {
    AcquireSRWLockExclusive(&listen_lock);
    listen_running = on;
    if (on) {
        event_head = event_count = 0;
        event_dropped = 0;
    }
    ReleaseSRWLockExclusive(&listen_lock);
    WakeAllConditionVariable(&listen_ready);
}

static DWORD WINAPI listen_main(LPVOID param) {
    ListenStart *start = param;
    MSG message;
    HHOOK keyboard = NULL, mouse = NULL;
    HINSTANCE module = GetModuleHandleW(NULL);
    enter_pixels();
    PeekMessageW(&message, NULL, WM_USER, WM_USER, PM_NOREMOVE); // creates the message queue
    memset(key_held, 0, sizeof key_held);
    set_listening(true);
    start->status = BLOOD_INPUT_OK;
    SetLastError(0);
    if (start->watch & BLOOD_INPUT_WATCH_KEYBOARD) {
        keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_hook, module, 0);
        if (keyboard == NULL) start->status = last_error();
    }
    if (start->status == BLOOD_INPUT_OK && (start->watch & BLOOD_INPUT_WATCH_MOUSE)) {
        mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_hook, module, 0);
        if (mouse == NULL) start->status = last_error();
    }
    bool ok = start->status == BLOOD_INPUT_OK;
    SetEvent(start->ready); // `start` is gone after this
    while (ok && GetMessageW(&message, NULL, 0, 0) > 0) {
    }
    if (keyboard != NULL) UnhookWindowsHookEx(keyboard);
    if (mouse != NULL) UnhookWindowsHookEx(mouse);
    set_listening(false);
    return 0;
}

int32_t blood_input_key_is_down(uint32_t code) {
    if (!is_key(code)) return BLOOD_INPUT_INVALID;
    return (GetAsyncKeyState((int)(code & 0xFFu)) & 0x8000) != 0;
}

int32_t blood_input_listen_start(uint32_t watch) {
    if (watch == 0 || watch > (BLOOD_INPUT_WATCH_KEYBOARD | BLOOD_INPUT_WATCH_MOUSE)) return BLOOD_INPUT_INVALID;
    AcquireSRWLockExclusive(&listen_life);
    int32_t status = BLOOD_INPUT_ALREADY_RUNNING;
    if (listen_thread == NULL) {
        ListenStart start = {watch, BLOOD_INPUT_OK, CreateEventW(NULL, TRUE, FALSE, NULL)};
        if (start.ready == NULL) {
            status = last_error();
        } else {
            HANDLE thread = CreateThread(NULL, 0, listen_main, &start, 0, &listen_thread_id);
            if (thread == NULL) {
                status = last_error();
            } else {
                WaitForSingleObject(start.ready, INFINITE);
                status = start.status;
                if (status == BLOOD_INPUT_OK) {
                    listen_thread = thread;
                } else {
                    WaitForSingleObject(thread, INFINITE);
                    CloseHandle(thread);
                }
            }
            CloseHandle(start.ready);
        }
    }
    ReleaseSRWLockExclusive(&listen_life);
    return status;
}

int32_t blood_input_listen_next(BloodInputEvent *out, uint32_t timeout_ms) {
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    int32_t status = BLOOD_INPUT_OK;
    memset(out, 0, sizeof *out);
    AcquireSRWLockExclusive(&listen_lock);
    while (listen_running && event_count == 0) {
        if (!sleep_until(&listen_ready, &listen_lock, timeout_ms, deadline)) break;
    }
    if (event_count > 0) {
        *out = events[event_head];
        event_head = (event_head + 1) % EVENT_CAP;
        event_count--;
    } else {
        status = listen_running ? BLOOD_INPUT_TIMEOUT : BLOOD_INPUT_NOT_RUNNING;
    }
    ReleaseSRWLockExclusive(&listen_lock);
    return status;
}

int32_t blood_input_listen_stop(void) {
    AcquireSRWLockExclusive(&listen_life);
    int32_t status = BLOOD_INPUT_NOT_RUNNING;
    if (listen_thread != NULL) {
        PostThreadMessageW(listen_thread_id, WM_QUIT, 0, 0);
        WaitForSingleObject(listen_thread, INFINITE);
        CloseHandle(listen_thread);
        listen_thread = NULL;
        // Don't leave what the user typed sitting in memory.
        AcquireSRWLockExclusive(&listen_lock);
        SecureZeroMemory(events, sizeof events);
        event_head = event_count = 0;
        ReleaseSRWLockExclusive(&listen_lock);
        status = BLOOD_INPUT_OK;
    }
    ReleaseSRWLockExclusive(&listen_life);
    return status;
}

uint64_t blood_input_listen_dropped(void) {
    AcquireSRWLockShared(&listen_lock);
    uint64_t dropped = event_dropped;
    ReleaseSRWLockShared(&listen_lock);
    return dropped;
}

// ---- Hotkeys ----------------------------------------------------------------------------------

#define HOTKEY_CAP 256u
#define WM_HOTKEY_COMMAND (WM_APP + 1)

// RegisterHotKey belongs to the thread that calls it, so callers hand that thread a command.
typedef struct HotkeyCommand {
    bool add;
    uint32_t id, modifiers, code;
    int32_t status;
    HANDLE done;
} HotkeyCommand;

static SRWLOCK hotkey_life = SRWLOCK_INIT;   // held for each add, remove and stop
static HANDLE hotkey_thread;
static DWORD hotkey_thread_id;

static SRWLOCK hotkey_lock = SRWLOCK_INIT;   // guards the queue
static CONDITION_VARIABLE hotkey_ready = CONDITION_VARIABLE_INIT;
static bool hotkey_running;
static uint32_t hotkey_queue[HOTKEY_CAP];
static uint32_t hotkey_head, hotkey_count;

static void set_hotkeys_running(bool on) {
    AcquireSRWLockExclusive(&hotkey_lock);
    hotkey_running = on;
    hotkey_head = hotkey_count = 0;
    ReleaseSRWLockExclusive(&hotkey_lock);
    WakeAllConditionVariable(&hotkey_ready);
}

static DWORD WINAPI hotkey_main(LPVOID param) {
    MSG message;
    PeekMessageW(&message, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    set_hotkeys_running(true);
    SetEvent((HANDLE)param);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        if (message.message == WM_HOTKEY) {
            AcquireSRWLockExclusive(&hotkey_lock);
            if (hotkey_count < HOTKEY_CAP) {
                hotkey_queue[(hotkey_head + hotkey_count++) % HOTKEY_CAP] = (uint32_t)message.wParam;
            }
            ReleaseSRWLockExclusive(&hotkey_lock);
            WakeConditionVariable(&hotkey_ready);
        } else if (message.message == WM_HOTKEY_COMMAND) {
            HotkeyCommand *command = (HotkeyCommand *)message.lParam;
            SetLastError(0);
            BOOL ok = command->add
                ? RegisterHotKey(NULL, (int)command->id, command->modifiers | MOD_NOREPEAT, command->code)
                : UnregisterHotKey(NULL, (int)command->id);
            if (ok) {
                command->status = BLOOD_INPUT_OK;
            } else {
                DWORD code = GetLastError();
                command->status = code == ERROR_HOTKEY_ALREADY_REGISTERED ? BLOOD_INPUT_HOTKEY_TAKEN
                    : code == ERROR_HOTKEY_NOT_REGISTERED ? BLOOD_INPUT_INVALID
                    : last_error();
            }
            SetEvent(command->done);
        }
    }
    set_hotkeys_running(false);
    return 0; // Windows drops this thread's hotkeys when it ends.
}

static int32_t start_hotkeys(void) {
    if (hotkey_thread != NULL) return BLOOD_INPUT_OK;
    HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (ready == NULL) return last_error();
    hotkey_thread = CreateThread(NULL, 0, hotkey_main, ready, 0, &hotkey_thread_id);
    int32_t status = hotkey_thread == NULL ? last_error() : BLOOD_INPUT_OK;
    if (status == BLOOD_INPUT_OK) WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    return status;
}

static int32_t run_command(HotkeyCommand *command) {
    command->done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (command->done == NULL) return last_error();
    if (PostThreadMessageW(hotkey_thread_id, WM_HOTKEY_COMMAND, 0, (LPARAM)command)) {
        WaitForSingleObject(command->done, INFINITE);
    } else {
        command->status = last_error();
    }
    CloseHandle(command->done);
    return command->status;
}

int32_t blood_input_hotkey_add(uint32_t id, uint32_t modifiers, uint32_t code) {
    // 0xBFFF is the highest id Windows gives to applications.
    if (id == 0 || id > 0xBFFF || modifiers > 15 || code > 0xFF || !is_key(code)) return BLOOD_INPUT_INVALID;
    AcquireSRWLockExclusive(&hotkey_life);
    int32_t status = start_hotkeys();
    if (status == BLOOD_INPUT_OK) {
        HotkeyCommand command = {true, id, modifiers, code, BLOOD_INPUT_OK, NULL};
        status = run_command(&command);
    }
    ReleaseSRWLockExclusive(&hotkey_life);
    return status;
}

int32_t blood_input_hotkey_remove(uint32_t id) {
    AcquireSRWLockExclusive(&hotkey_life);
    int32_t status = BLOOD_INPUT_NOT_RUNNING;
    if (hotkey_thread != NULL) {
        HotkeyCommand command = {false, id, 0, 0, BLOOD_INPUT_OK, NULL};
        status = run_command(&command);
    }
    ReleaseSRWLockExclusive(&hotkey_life);
    return status;
}

int32_t blood_input_hotkey_next(uint32_t *id, uint32_t timeout_ms) {
    ULONGLONG deadline = GetTickCount64() + timeout_ms;
    int32_t status = BLOOD_INPUT_OK;
    *id = 0;
    AcquireSRWLockExclusive(&hotkey_lock);
    while (hotkey_running && hotkey_count == 0) {
        if (!sleep_until(&hotkey_ready, &hotkey_lock, timeout_ms, deadline)) break;
    }
    if (hotkey_count > 0) {
        *id = hotkey_queue[hotkey_head];
        hotkey_head = (hotkey_head + 1) % HOTKEY_CAP;
        hotkey_count--;
    } else {
        status = hotkey_running ? BLOOD_INPUT_TIMEOUT : BLOOD_INPUT_NOT_RUNNING;
    }
    ReleaseSRWLockExclusive(&hotkey_lock);
    return status;
}

int32_t blood_input_hotkey_stop(void) {
    AcquireSRWLockExclusive(&hotkey_life);
    int32_t status = BLOOD_INPUT_NOT_RUNNING;
    if (hotkey_thread != NULL) {
        PostThreadMessageW(hotkey_thread_id, WM_QUIT, 0, 0);
        WaitForSingleObject(hotkey_thread, INFINITE);
        CloseHandle(hotkey_thread);
        hotkey_thread = NULL;
        status = BLOOD_INPUT_OK;
    }
    ReleaseSRWLockExclusive(&hotkey_life);
    return status;
}

// ---- Remapping --------------------------------------------------------------------------------

#define REMAP_NONE 0
#define REMAP_BLOCK 0xFFFF
// Marks our own replacements, so a rule never acts on another rule's output.
#define REMAP_MARK ((ULONG_PTR)0x42494E50)

static SRWLOCK remap_life = SRWLOCK_INIT;
static HANDLE remap_thread;
static DWORD remap_thread_id;
static volatile LONG remap_rules[512];       // REMAP_NONE, REMAP_BLOCK or the new key code
static LONG remap_held[512];                 // what each held key was turned into; hook thread only

static void send_replacement(LONG target, bool down) {
    if (target == REMAP_NONE || target == REMAP_BLOCK) return;
    INPUT input = key_input((uint32_t)target, down);
    input.ki.dwExtraInfo = REMAP_MARK;
    SendInput(1, &input, sizeof input);
}

static LRESULT CALLBACK remap_hook(int action, WPARAM message, LPARAM param) {
    if (action == HC_ACTION) {
        const KBDLLHOOKSTRUCT *info = (const KBDLLHOOKSTRUCT *)param;
#ifdef BLOOD_INPUT_TEST_REMAP
        bool physical = info->dwExtraInfo != REMAP_MARK; // a test can only send, never press
#else
        bool physical = (info->flags & LLKHF_INJECTED) == 0;
#endif
        if (physical) {
            uint32_t code = info->vkCode & 0xFFu;
            if (code == VK_RETURN && (info->flags & LLKHF_EXTENDED)) code |= BLOOD_INPUT_KEY_EXTENDED;
            bool up = (info->flags & LLKHF_UP) != 0;
            // A release follows what the press did, even if the rule has changed since.
            LONG target = remap_held[code];
            if (!up && target == REMAP_NONE) target = InterlockedCompareExchange(&remap_rules[code], 0, 0);
            if (target != REMAP_NONE) {
                remap_held[code] = up ? REMAP_NONE : target;
                send_replacement(target, !up);
                return 1;
            }
        }
    }
    return CallNextHookEx(NULL, action, message, param);
}

static DWORD WINAPI remap_main(LPVOID param) {
    ListenStart *start = param;
    MSG message;
    PeekMessageW(&message, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    memset(remap_held, 0, sizeof remap_held);
    SetLastError(0);
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, remap_hook, GetModuleHandleW(NULL), 0);
    start->status = hook != NULL ? BLOOD_INPUT_OK : last_error();
    SetEvent(start->ready);
    if (hook == NULL) return 0;
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
    }
    UnhookWindowsHookEx(hook);
    for (uint32_t code = 0; code < 512; code++) send_replacement(remap_held[code], false);
    return 0;
}

static int32_t start_remap(void) {
    if (remap_thread != NULL) return BLOOD_INPUT_OK;
    ListenStart start = {0, BLOOD_INPUT_OK, CreateEventW(NULL, TRUE, FALSE, NULL)};
    if (start.ready == NULL) return last_error();
    HANDLE thread = CreateThread(NULL, 0, remap_main, &start, 0, &remap_thread_id);
    if (thread == NULL) {
        start.status = last_error();
    } else {
        WaitForSingleObject(start.ready, INFINITE);
        if (start.status == BLOOD_INPUT_OK) {
            remap_thread = thread;
        } else {
            WaitForSingleObject(thread, INFINITE);
            CloseHandle(thread);
        }
    }
    CloseHandle(start.ready);
    return start.status;
}

// Hooks report which Shift, Control or Alt was pressed, so a rule for either means both.
static void write_rule(uint32_t from, LONG rule) {
    uint32_t left = from == VK_SHIFT ? VK_LSHIFT : from == VK_CONTROL ? VK_LCONTROL : from == VK_MENU ? VK_LMENU : 0;
    if (left != 0) {
        InterlockedExchange(&remap_rules[left], rule);
        InterlockedExchange(&remap_rules[left + 1], rule);
    } else {
        InterlockedExchange(&remap_rules[from], rule);
    }
}

int32_t blood_input_remap_set(uint32_t from, uint32_t to) {
    if (!is_key(from) || (to != 0 && !is_key(to))) return BLOOD_INPUT_INVALID;
    AcquireSRWLockExclusive(&remap_life);
    int32_t status = start_remap();
    if (status == BLOOD_INPUT_OK) write_rule(from, to == 0 ? REMAP_BLOCK : (LONG)to);
    ReleaseSRWLockExclusive(&remap_life);
    return status;
}

int32_t blood_input_remap_remove(uint32_t from) {
    if (!is_key(from)) return BLOOD_INPUT_INVALID;
    write_rule(from, REMAP_NONE);
    return BLOOD_INPUT_OK;
}

int32_t blood_input_remap_stop(void) {
    AcquireSRWLockExclusive(&remap_life);
    int32_t status = BLOOD_INPUT_NOT_RUNNING;
    if (remap_thread != NULL) {
        for (uint32_t code = 0; code < 512; code++) InterlockedExchange(&remap_rules[code], REMAP_NONE);
        PostThreadMessageW(remap_thread_id, WM_QUIT, 0, 0);
        WaitForSingleObject(remap_thread, INFINITE);
        CloseHandle(remap_thread);
        remap_thread = NULL;
        status = BLOOD_INPUT_OK;
    }
    ReleaseSRWLockExclusive(&remap_life);
    return status;
}
