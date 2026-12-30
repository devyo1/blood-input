// Windows backend: SendInput to send, low-level hooks to listen, RegisterHotKey for hotkeys.
//
// Hooks and hotkeys need a thread that pumps messages. Each gets its own thread here, which only
// copies events into a fixed queue. Blood code reads the queue and never runs inside a hook.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <dwmapi.h>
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
static bool caps_on;                         // the same

// What a key press types in the window in front, or 0. Shortcuts type nothing.
static uint32_t typed_character(const KBDLLHOOKSTRUCT *info) {
    wchar_t units[4] = {0};
    int count = 1;
    if (info->vkCode == VK_PACKET) {
        units[0] = (wchar_t)info->scanCode;
    } else {
        bool control = key_held[VK_LCONTROL] || key_held[VK_RCONTROL];
        bool alt = key_held[VK_LMENU] || key_held[VK_RMENU];
        // Control and Alt together are AltGr, which does type.
        if (control != alt || key_held[VK_LWIN] || key_held[VK_RWIN]) return 0;
        BYTE state[256] = {0};
        if (key_held[VK_LSHIFT] || key_held[VK_RSHIFT]) state[VK_SHIFT] = 0x80;
        if (control) state[VK_CONTROL] = state[VK_MENU] = 0x80;
        if (caps_on) state[VK_CAPITAL] = 1;
        HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(GetForegroundWindow(), NULL));
        // Flag 4 leaves the keyboard's own state alone, so accents the user is typing still work.
        count = ToUnicodeEx(info->vkCode, info->scanCode, state, units, 4, 4, layout);
    }
    if (count == 2 && IS_SURROGATE_PAIR(units[0], units[1])) {
        return 0x10000 + (((uint32_t)units[0] - 0xD800) << 10) + ((uint32_t)units[1] - 0xDC00);
    }
    if (count != 1 || units[0] < 0x20 || units[0] == 0x7F || IS_HIGH_SURROGATE(units[0])
        || IS_LOW_SURROGATE(units[0])) return 0;
    return units[0];
}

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
            if (!up && !key_held[event.code] && event.code == VK_CAPITAL) caps_on = !caps_on;
            key_held[event.code] = !up;
        }
        if (!up) event.character = typed_character(info);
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
    for (int code = VK_LSHIFT; code <= VK_RMENU; code++) key_held[code] = (GetAsyncKeyState(code) & 0x8000) != 0;
    caps_on = (GetKeyState(VK_CAPITAL) & 1) != 0;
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

// ---- Clipboard --------------------------------------------------------------------------------

// Another program may hold the clipboard for a moment, so keep trying briefly.
static bool open_clipboard(HWND owner) {
    for (int i = 0; i < 50; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(10);
    }
    return false;
}

// Writes UTF-16 as UTF-8. `len` is the whole length; nothing is written unless it fits.
static int32_t give_text(const wchar_t *wide, int units, uint8_t *out, size_t cap, uint64_t *len) {
    *len = 0;
    if (units == 0) return BLOOD_INPUT_OK;
    int need = WideCharToMultiByte(CP_UTF8, 0, wide, units, NULL, 0, NULL, NULL);
    if (need <= 0) return last_error();
    *len = (uint64_t)need;
    if ((size_t)need <= cap) WideCharToMultiByte(CP_UTF8, 0, wide, units, (char *)out, need, NULL, NULL);
    return BLOOD_INPUT_OK;
}

int32_t blood_input_clipboard_read(uint8_t *out, size_t cap, uint64_t *len) {
    *len = 0;
    if (!open_clipboard(NULL)) return BLOOD_INPUT_BLOCKED;
    int32_t status = BLOOD_INPUT_NOTHING;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *wide = data != NULL ? GlobalLock(data) : NULL;
    if (wide != NULL) {
        size_t most = GlobalSize(data) / sizeof *wide, units = 0;
        while (units < most && wide[units] != 0) units++;
        status = units <= INT32_MAX ? give_text(wide, (int)units, out, cap, len) : BLOOD_INPUT_NO_MEMORY;
        GlobalUnlock(data);
    }
    CloseClipboard();
    return status;
}

int32_t blood_input_clipboard_write(const uint8_t *text, size_t len) {
    if (len > 1u << 20 || (len > 0 && memchr(text, 0, len) != NULL)) return BLOOD_INPUT_INVALID;
    int units = len == 0 ? 0 : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)text, (int)len, NULL, 0);
    if (len > 0 && units <= 0) return BLOOD_INPUT_INVALID;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, ((size_t)units + 1) * sizeof(wchar_t));
    wchar_t *wide = memory != NULL ? GlobalLock(memory) : NULL;
    if (wide == NULL) return BLOOD_INPUT_NO_MEMORY;
    if (units > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, wide, units);
    wide[units] = 0;
    GlobalUnlock(memory);
    // Setting data needs an owner window; a hidden one that lives just long enough will do.
    HWND owner = CreateWindowExW(0, L"STATIC", NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, GetModuleHandleW(NULL), NULL);
    int32_t status = BLOOD_INPUT_BLOCKED;
    if (owner != NULL && open_clipboard(owner)) {
        if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != NULL) {
            memory = NULL; // Windows owns it now
            status = BLOOD_INPUT_OK;
        }
        CloseClipboard();
    }
    if (owner != NULL) DestroyWindow(owner);
    if (memory != NULL) GlobalFree(memory);
    return status;
}

// ---- Desktop ----------------------------------------------------------------------------------

static HWND window_from_id(uint64_t id) { return (HWND)(uintptr_t)id; }

int32_t blood_input_window_active(uint64_t *id) {
    *id = (uint64_t)(uintptr_t)GetForegroundWindow();
    return *id != 0 ? BLOOD_INPUT_OK : BLOOD_INPUT_NOTHING;
}

typedef struct WindowList { uint64_t *ids; size_t cap; uint64_t count; } WindowList;

static BOOL CALLBACK add_window(HWND window, LPARAM param) {
    WindowList *list = (WindowList *)param;
    DWORD cloaked = 0;
    // Skip what the user can't see, such as Store apps that are suspended in the background.
    if (!IsWindowVisible(window) || GetWindowTextLengthW(window) == 0) return TRUE;
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked != 0) return TRUE;
    if (list->count < list->cap) list->ids[list->count] = (uint64_t)(uintptr_t)window;
    list->count++;
    return TRUE;
}

int32_t blood_input_window_list(uint64_t *ids, size_t cap, uint64_t *count) {
    WindowList list = {ids, cap, 0};
    EnumWindows(add_window, (LPARAM)&list);
    *count = list.count;
    return BLOOD_INPUT_OK;
}

int32_t blood_input_window_area(uint64_t id, BloodInputRect *out) {
    RECT area;
    memset(out, 0, sizeof *out);
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    // Windows 10 and 11 count an invisible border as part of the window; people don't.
    BOOL ok = GetWindowRect(window_from_id(id), &area);
    if (ok) DwmGetWindowAttribute(window_from_id(id), DWMWA_EXTENDED_FRAME_BOUNDS, &area, sizeof area);
    leave_pixels(previous);
    if (!ok) return BLOOD_INPUT_NOTHING;
    *out = (BloodInputRect){area.left, area.top, area.right - area.left, area.bottom - area.top};
    return BLOOD_INPUT_OK;
}

int32_t blood_input_window_title(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) {
    wchar_t wide[1024];
    *len = 0;
    if (!IsWindow(window_from_id(id))) return BLOOD_INPUT_NOTHING;
    return give_text(wide, GetWindowTextW(window_from_id(id), wide, 1024), out, cap, len);
}

int32_t blood_input_window_program(uint64_t id, uint8_t *out, size_t cap, uint64_t *len) {
    wchar_t path[1024];
    DWORD pid = 0, units = 1024;
    *len = 0;
    if (GetWindowThreadProcessId(window_from_id(id), &pid) == 0) return BLOOD_INPUT_NOTHING;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == NULL) return BLOOD_INPUT_OK; // a protected program: leave its name empty
    BOOL ok = QueryFullProcessImageNameW(process, 0, path, &units);
    CloseHandle(process);
    if (!ok) return BLOOD_INPUT_OK;
    DWORD start = units;
    while (start > 0 && path[start - 1] != L'\\') start--;
    return give_text(path + start, (int)(units - start), out, cap, len);
}

// Another program's window may be stuck, so don't wait for it. Our own thread's window must change
// now, because it can't answer while we wait.
static bool show(HWND window, int how) {
    if (GetWindowThreadProcessId(window, NULL) != GetCurrentThreadId()) return ShowWindowAsync(window, how);
    ShowWindow(window, how);
    return true;
}

int32_t blood_input_window_focus(uint64_t id) {
    HWND window = window_from_id(id);
    if (!IsWindow(window)) return BLOOD_INPUT_NOTHING;
    if (IsIconic(window)) show(window, SW_RESTORE);
    if (GetForegroundWindow() == window) return BLOOD_INPUT_OK;
    // Windows only lets the program that sent the latest input change the window in front. This
    // empty mouse event does nothing else.
    INPUT nothing;
    memset(&nothing, 0, sizeof nothing);
    nothing.type = INPUT_MOUSE;
    SendInput(1, &nothing, sizeof nothing);
    SetForegroundWindow(window);
    for (int i = 0; i < 50; i++) {
        if (GetForegroundWindow() == window) return BLOOD_INPUT_OK;
        Sleep(10);
    }
    return BLOOD_INPUT_BLOCKED;
}

int32_t blood_input_pixel(int32_t x, int32_t y, uint32_t *rgb) {
    *rgb = 0;
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    HDC screen = GetDC(NULL);
    COLORREF color = screen != NULL ? GetPixel(screen, x, y) : CLR_INVALID;
    if (screen != NULL) ReleaseDC(NULL, screen);
    leave_pixels(previous);
    if (color == CLR_INVALID) return BLOOD_INPUT_INVALID;
    *rgb = (uint32_t)GetRValue(color) << 16 | (uint32_t)GetGValue(color) << 8 | GetBValue(color);
    return BLOOD_INPUT_OK;
}

int32_t blood_input_idle(uint64_t *ms) {
    LASTINPUTINFO info = {sizeof info, 0};
    *ms = 0;
    if (!GetLastInputInfo(&info)) return last_error();
    *ms = (DWORD)(GetTickCount() - info.dwTime); // 32-bit, so it stays right when the clock wraps
    return BLOOD_INPUT_OK;
}

typedef struct MonitorList { BloodInputRect *areas; size_t cap; uint64_t count; } MonitorList;

static BOOL CALLBACK add_monitor(HMONITOR monitor, HDC context, LPRECT area, LPARAM param) {
    (void)context;
    MonitorList *list = (MonitorList *)param;
    MONITORINFO info = {.cbSize = sizeof info};
    BloodInputRect rect = {area->left, area->top, area->right - area->left, area->bottom - area->top};
    if (list->count < list->cap) {
        BloodInputRect *mine = &list->areas[list->count * 2];
        mine[0] = mine[1] = rect;
        if (GetMonitorInfoW(monitor, &info)) {
            RECT work = info.rcWork;
            mine[1] = (BloodInputRect){work.left, work.top, work.right - work.left, work.bottom - work.top};
            if (info.dwFlags & MONITORINFOF_PRIMARY) {
                BloodInputRect main_one[2] = {mine[0], mine[1]};
                memcpy(mine, list->areas, sizeof main_one);
                memcpy(list->areas, main_one, sizeof main_one);
            }
        }
    }
    list->count++;
    return TRUE;
}

int32_t blood_input_monitors(BloodInputRect *areas, size_t cap, uint64_t *count) {
    MonitorList list = {areas, cap / 2, 0};
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    EnumDisplayMonitors(NULL, NULL, add_monitor, (LPARAM)&list);
    leave_pixels(previous);
    *count = list.count;
    return list.count > 0 ? BLOOD_INPUT_OK : BLOOD_INPUT_BLOCKED;
}

static bool same_rect(const BloodInputRect *a, const BloodInputRect *b) {
    return a->x == b->x && a->y == b->y && a->width == b->width && a->height == b->height;
}

int32_t blood_input_window_place(uint64_t id, int32_t x, int32_t y, int32_t width, int32_t height) {
    HWND window = window_from_id(id);
    BloodInputRect want = {x, y, width, height}, shown;
    if (width <= 0 || height <= 0 || width > 32767 || height > 32767 || x < -32768 || x > 32767 || y < -32768 || y > 32767) return BLOOD_INPUT_INVALID;
    if (!IsWindow(window)) return BLOOD_INPUT_NOTHING;
    if (IsIconic(window) || IsZoomed(window)) {
        show(window, SW_RESTORE);
        for (int i = 0; i < 50 && (IsIconic(window) || IsZoomed(window)); i++) Sleep(10);
    }
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    int32_t status = BLOOD_INPUT_OK;
    // Moving to a monitor with other scaling can resize the window, so check and try again.
    for (int i = 0; i < 25 && status == BLOOD_INPUT_OK; i++) {
        RECT outer;
        if (blood_input_window_area(id, &shown) != BLOOD_INPUT_OK || !GetWindowRect(window, &outer)) {
            status = BLOOD_INPUT_NOTHING;
        } else if (same_rect(&shown, &want)) {
            break;
        } else {
            // Add the invisible border back on.
            SetLastError(0);
            if (!SetWindowPos(window, NULL, x - (shown.x - outer.left), y - (shown.y - outer.top),
                    width + (outer.right - outer.left - shown.width), height + (outer.bottom - outer.top - shown.height),
                    SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS)) status = last_error();
            Sleep(20);
        }
    }
    leave_pixels(previous);
    return status;
}

static int32_t show_window(uint64_t id, int how) {
    HWND window = window_from_id(id);
    if (!IsWindow(window)) return BLOOD_INPUT_NOTHING;
    SetLastError(0);
    return show(window, how) ? BLOOD_INPUT_OK : last_error();
}

int32_t blood_input_window_minimize(uint64_t id) { return show_window(id, SW_MINIMIZE); }
int32_t blood_input_window_maximize(uint64_t id) { return show_window(id, SW_MAXIMIZE); }

int32_t blood_input_window_close(uint64_t id) {
    if (!IsWindow(window_from_id(id))) return BLOOD_INPUT_NOTHING;
    SetLastError(0);
    return PostMessageW(window_from_id(id), WM_CLOSE, 0, 0) ? BLOOD_INPUT_OK : last_error();
}

int32_t blood_input_capture(int32_t x, int32_t y, int32_t width, int32_t height, uint8_t *out, size_t len) {
    BloodInputRect desktop;
    int32_t status = blood_input_screen(&desktop);
    if (status != BLOOD_INPUT_OK) return status;
    if (width <= 0 || height <= 0 || x < desktop.x || y < desktop.y
        || (int64_t)x + width > (int64_t)desktop.x + desktop.width || (int64_t)y + height > (int64_t)desktop.y + desktop.height
        || len != (size_t)width * (size_t)height * 4) return BLOOD_INPUT_INVALID;
    DPI_AWARENESS_CONTEXT previous = enter_pixels();
    BITMAPINFO info;
    memset(&info, 0, sizeof info);
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height; // top row first
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HDC screen = GetDC(NULL);
    HDC memory = screen != NULL ? CreateCompatibleDC(screen) : NULL;
    HBITMAP bitmap = memory != NULL ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    status = bitmap != NULL ? BLOOD_INPUT_BLOCKED : BLOOD_INPUT_NO_MEMORY;
    if (bitmap != NULL) {
        HGDIOBJ old = SelectObject(memory, bitmap);
        if (BitBlt(memory, 0, 0, width, height, screen, x, y, SRCCOPY)) {
            GdiFlush();
            const uint8_t *from = bits;
            for (size_t i = 0; i < len; i += 4) {
                out[i] = from[i + 2];
                out[i + 1] = from[i + 1];
                out[i + 2] = from[i];
                out[i + 3] = 255;
            }
            status = BLOOD_INPUT_OK;
        }
        SelectObject(memory, old);
        DeleteObject(bitmap);
    }
    if (memory != NULL) DeleteDC(memory);
    if (screen != NULL) ReleaseDC(NULL, screen);
    leave_pixels(previous);
    return status;
}
