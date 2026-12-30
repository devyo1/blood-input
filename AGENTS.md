# blood-input for coding agents

`input` is a Blood package for keyboard, mouse, hotkeys, clipboard text, windows and screenshots on Windows and Linux (X11). The first part is for writing an app that uses it. The last part is for changing the package itself.

## What it covers

- Typing, shortcuts, mouse movement, clicks, drags and scrolling
- Global hotkeys, key sequences, and watching keys and clicks
- Text expansion, clipboard text, and copying or replacing the selection
- Finding, focusing, moving, resizing, minimizing, maximizing and closing windows
- Screenshots, finding a picture on the screen, pixel colors, monitors and idle time
- Recording and replaying input
- Remapping and blocking keys (Windows only)
- Fakes for all of it, so tests never touch the real mouse, keyboard or clipboard

It doesn't read text or controls inside other programs, or read game controllers. On macOS and Wayland, calls fail with `Unsupported`.

## Set up an app

```sh
blood new myapp && cd myapp
blood pkg add github:devyo1/blood-input@v0.4.0 --name input --caps Clock --allow-ffi
```

All three flags are required. If the app's `package.blood` lists `caps`, it must include `.Clock`.

Start from this. It is a complete, working app with a test:

```rust
namespace myapp

const SIGN: u32 = 1
const QUIT: u32 = 2

pub fn main() fails { input.Error } {
    provide { std.sys.Host, input.Native, input.Control, input.Watching } {
        input.Hotkeys.add(SIGN, input.Hotkey.parse("ctrl+alt+s")?)?
        input.Hotkeys.add(QUIT, input.Hotkey.parse("ctrl+alt+q")?)?
        defer input.Hotkeys.clear()
        while true {
            match input.Hotkeys.next(1000)? {
                .Some(SIGN) => sign()?
                .Some(QUIT) => break
                _ => {}
            }
        }
    }
}

fn sign() needs { input.Keyboard, input.Listener, std.sys.Clock } fails { input.Error } {
    input.wait_for_release([.Control, .Alt])
    input.Keyboard.type_text("Kind regards,\nAda")?
}

test "sign types the signature" {
    provide { input.Fake, std.sys.Clock.Test } {
        sign()?
        assert input.FakeControl.sent() == [.Text { text: "Kind regards,\nAda" }]
    }
}
```

## Which call to use

| Want | Call | `needs` |
|---|---|---|
| Type text | `input.Keyboard.type_text("héllo")?` | `Keyboard` |
| Type into an app that drops fast input | `input.type_slowly("text", std.time.millis(30))?` | `Keyboard`, `std.sys.Clock` |
| Press a shortcut | `input.send("ctrl+shift+t")?` or `input.chord([.Control, .Shift, .T])?` | `Keyboard` |
| Press one key | `input.tap(.Enter)?` | `Keyboard` |
| Hold keys around other calls | `input.with_held([.Shift]) { input.click(.Left)? }?` | `Keyboard` |
| Move, click, drag | `input.Mouse.move_to(x, y)?`, `input.click(.Left)?`, `input.drag(.Left, from, to)?` | `Mouse` |
| Move visibly | `input.glide_to(x, y, std.time.millis(400))?` | `Mouse`, `std.sys.Clock` |
| Scroll down three notches | `input.Mouse.scroll(0, -3)?` | `Mouse` |
| Pointer and desktop size | `input.Mouse.position()?`, `input.Mouse.screen()?` | `Mouse` |
| Insert long text fast | `input.paste_text(text)?` | `Keyboard`, `Clipboard`, `std.sys.Clock` |
| Get the text the user selected | `input.copy_selection()?` | `Keyboard`, `Clipboard`, `std.sys.Clock` |
| Clipboard text | `input.Clipboard.read()?`, `input.Clipboard.write("text")?` | `Clipboard` |
| Which program is in front | `input.Desktop.active()?`, then `window.mentions("firefox")` | `Desktop` |
| Find a window and bring it forward | `input.find_window("notepad")?`, then `input.Desktop.focus(window.id)?` | `Desktop` |
| Wait for a program to open | `input.wait_for_window("notepad", std.time.millis(5000))?` | `Desktop`, `std.sys.Clock` |
| Wait for the screen to change | `input.wait_for_pixel(at, color, std.time.millis(5000))?`, `input.Desktop.pixel(x, y)?` | `Desktop`, `std.sys.Clock` |
| How long the user has been away | `input.Desktop.idle_ms()?` | `Desktop` |
| Move and resize a window | `input.Desktop.place(window.id, rect)?` | `Desktop` |
| Minimize, maximize or close one | `input.Desktop.minimize(window.id)?`, `maximize`, `close` | `Desktop` |
| Find a button or icon by its picture | `input.wait_for_picture(input.Picture.decode(bytes)?, .{}, timeout)?`, then click `found.center()` | `Desktop`, `std.sys.Clock` |
| Take a screenshot | `input.Desktop.capture(rect)?.to_png()?` | `Desktop` |
| Each monitor, with and without its taskbar | `input.Desktop.monitors()?`, then `.area` or `.usable` | `Desktop` |
| React to a global shortcut | `input.Hotkeys.add(id, hotkey)?`, then `input.Hotkeys.next(ms)?` | `Hotkeys` |
| React to `ctrl+k ctrl+c` or a double tap | `input.Sequence.parse("shift shift")?`, then `sequence.feed(event)` | none |
| Turn `:sig` into text as it's typed | `input.Expander.new()`, `expander.add(":sig", "text")`, then `if expander.feed(event) is .Some(found) { found.replace()? }` | `Keyboard` |
| See every key or click | `input.Listener.start(.All)?`, then `input.Listener.next(ms)?` | `Listener` |
| Know which character a key typed | `event.text()`, or `event.character` | none |
| Ask whether a key is held | `input.Listener.is_down(.Shift)` | `Listener` |
| Swap or disable a key (Windows) | `input.Remapper.remap(.CapsLock, .Escape)?`, `input.Remapper.block(.F1)?` | `Remapper` |
| Record, save, replay | `input.record(.All, .F8)?`, `recording.to_text()`, `input.Recording.from_text(text)?`, `input.replay(recording, .{}) { false }?` | see each |

Prefer `Hotkeys` to `Listener` for shortcuts: it can't see anything else the user types.

## Which layers to provide

Only `main` and tests write `provide`. Other functions list services in `needs`.

- `input.Native`: always, for anything real.
- `input.Control`: `Keyboard` and `Mouse`.
- `input.Watching`: `Listener` and `Hotkeys`.
- `input.Remapper.Live`: `Remapper`.
- `input.Clipboard.Live`: `Clipboard`.
- `input.Desktop.Live`: `Desktop`.
- `input.Fake`: all of the above for tests. Use it alone, without `input.Native`.
- `std.sys.Host`: files, output, arguments and the clock. In tests, use `std.sys.Clock.Test` for the clock; its sleeps return at once.

## In tests

`input.FakeControl` drives the fake: `emit(event)`, `press_hotkey(hotkey)`, `select_text("text")` for Ctrl+C to copy, `set_windows([...])`, `set_pixel(x, y, color)`, `show_picture(picture, x, y)`, `set_idle_ms(ms)` and `fail_next(error)`. `sent()` returns what the app did, as `KeyDown { key }`, `KeyUp { key }`, `Text { text }`, `MoveTo { x, y }`, `ButtonDown { button }`, `ButtonUp { button }`, `Scroll { dx, dy }`, `Paste { text }`, `Focus { window_id }`, `Place { window_id, area }`, `Minimize { window_id }`, `Maximize { window_id }` and `Close { window_id }`.

## Mistakes to avoid

- **Typing right after a hotkey fires.** The user is still holding Ctrl or Alt, so text turns into shortcuts. Call `input.wait_for_release([.Control, .Alt])` first.
- **Reacting to your own input.** A listener hears what you send. Skip events where `event.injected` is true.
- **Looking for a scaled picture.** `find_picture` compares pixels, so cut the picture from a screenshot on the same computer, and pick a piece with some detail: a plain patch matches many places. Pass `.{ area: .Some(rect) }` to search less and finish sooner.
- **Expecting pictures to survive.** `paste_text` and `copy_selection` only put back text that was on the clipboard.
- **Typing before the window is ready.** `Desktop.focus` returns once the window is in front, but a program that is still loading can miss input.
- **Leaving something on.** Write `defer input.Listener.stop()`, `defer input.Hotkeys.clear()` or `defer input.Remapper.clear()` straight after starting it.
- **Comparing with `.Shift` in events.** A listener reports `.LeftShift` or `.RightShift`. Compare `key.either_side()` instead.
- **Slow work inside a `Listener.next` loop.** After 4096 waiting events, new ones are lost.
- **Looping until a fake event arrives.** In tests, `next` returns `.None` at once instead of waiting. Call `input.FakeControl.emit(...)` after `Listener.start`, and make sure the loop can end.
- **Assuming `Blocked` is reported.** Windows can silently ignore input aimed at a program running as administrator.
- **Hiding it.** Tell the user when a listener is running. It sees passwords.

## Errors

Every failure is `input.Error`: `Unsupported`, `Blocked`, `AlreadyListening`, `NotListening`, `HotkeyTaken`, `UnknownKey { name }`, `Invalid { message }`, `System { code }`. `e.message()` gives a sentence to show the user. `Recording.from_text` fails with `input.BadRecording { line }` instead.

## Keys

Letters are `.A` to `.Z`, digits `.Digit0` to `.Digit9`, then `.F1` to `.F24`, `.Enter`, `.Escape`, `.Tab`, `.Space`, `.Backspace`, `.Delete`, arrows `.Left` `.Up` `.Right` `.Down`, and modifiers `.Control` `.Alt` `.Shift` `.LeftMeta` (the Windows key). [`keys.blood`](keys.blood) has the full list and the text names. `blood map --sig 'input.*'` prints every signature.

## Changing this package

| File | Holds |
|---|---|
| `input.blood` | `Keyboard`, `Mouse`, errors and simple helpers |
| `watch.blood` | `Listener`, `Hotkeys`, `Remapper`, events |
| `desktop.blood`, `picture.blood` | `Clipboard`, `Desktop`, pictures and their helpers |
| `automate.blood`, `shortcuts.blood`, `expand.blood`, `recording.blood` | Helpers built only on the services |
| `keys.blood` | Keys, their codes and names |
| `live.blood` | Layers that call `native/` |
| `fake.blood` | Layers for tests |
| `native/` | One C file per system behind `blood_input.h` |

Before finishing:

```sh
blood check && blood lint && blood test
```

- A new service call needs a real layer, a fake layer, a test against the fake and, if it reaches C, all three files in `native/` and a check in `tests/live_*.c`.
- Key codes are Windows virtual-key codes on every system.
- Hook callbacks only copy events to a queue. Never call back into Blood or wait inside one: Windows drops slow hooks.
- `tests/live_win.c` moves the real pointer and types into its own window. Tell the user before running it.
- Update `CHANGELOG.md`, and this file and `README.md` when a call changes.
