<p align="center"><img src="assets/logo.svg" width="128" alt="A keyboard key with a drop of blood on it"></p>

# blood-input

[![BloodPkg](https://bloodpkg.org/badge/devyo1/blood-input.svg)](https://bloodpkg.org/pkg/devyo1/blood-input/)

Control the keyboard, mouse and windows from [Blood](https://blood-lang.org).

```rust
fn greet() needs { input.Keyboard, input.Mouse } fails { input.Error } {
    input.Mouse.move_to(400, 300)?
    input.click(.Left)?
    input.Keyboard.type_text("Hello 👋")?
    input.chord([.Control, .S])?
}
```

`needs` shows what a function can do: this one can press keys and move the mouse, but it can't see what the user types. In tests, swap in a fake and check what would have happened without touching your real cursor.

It covers what these programs usually need, so you don't have to write system calls:

| To build | Use |
|---|---|
| Macros and automation | `Keyboard`, `Mouse`, `record`, `replay`, `wait_for_window`, `find_picture` |
| A text expander | `Expander` |
| Global shortcuts, also per program | `Hotkeys`, `Sequence`, `Desktop.active` |
| A tool that works on selected text | `copy_selection`, `paste_text` |
| A window arranger | `Hotkeys`, `Desktop.place` |
| A key remapper | `Remapper` |
| Break reminders and away status | `Desktop.idle_ms` |

| System | Status |
|---|---|
| Windows 10 and 11 | Works |
| Linux with X11 | Works, except `Remapper` |
| Linux with Wayland, macOS | Programs build, but calls fail with `Unsupported` |

Blood is pre-alpha and changes often. This version is built and tested with Blood 0.0.28.

## Install

```sh
blood pkg add github:devyo1/blood-input@v0.4.0 --name input --caps Clock --allow-ffi
```

`--caps Clock` lets it pause between actions. `--allow-ffi` lets it call the operating system through the C code in [`native/`](native/).

You also need what Blood itself needs, plus on Linux the X11 headers: `sudo apt install libx11-dev libxi-dev libxtst-dev libxss-dev libxinerama-dev`.

Using a coding agent? Point it at [`AGENTS.md`](AGENTS.md), which has a starter app, a table of every call and the usual mistakes.

## Use

Provide the real keyboard and mouse once, in `main`:

```rust
pub fn main() fails { input.Error } {
    provide { input.Native, input.Control } {
        greet()?
    }
}
```

| Provide | To use |
|---|---|
| `input.Control` | `Keyboard`, `Mouse` |
| `input.Watching` | `Listener`, `Hotkeys` |
| `input.Remapper.Live` | `Remapper` |
| `input.Clipboard.Live` | `Clipboard` |
| `input.Desktop.Live` | `Desktop` |
| `input.Fake` | All of them, in tests. Doesn't need `input.Native` |

### Send

```rust
input.tap(.Enter)?
input.send("ctrl+shift+t")?
input.with_held([.Shift]) { input.click(.Left)? }?
input.Keyboard.type_text("naïve 日本語")?
input.type_slowly("for slow apps", std.time.millis(30))?

input.Mouse.move_by(10, 0)?
input.Mouse.scroll(0, -3)?
input.drag(.Left, input.Point { x: 100, y: 100 }, input.Point { x: 400, y: 100 })?
input.glide_to(800, 600, std.time.millis(500))?
```

Positions are physical pixels, whatever the display scaling, across all monitors.

### Hotkeys

```rust
input.Hotkeys.add(1, input.Hotkey.parse("ctrl+alt+d")?)?
while true {
    if input.Hotkeys.next(1000)? is .Some(1) {
        input.wait_for_release([.Control, .Alt])   // or your text becomes shortcuts
        insert_date()?
    }
}
```

For shortcuts in a row, or a double tap, feed a listener's events to a `Sequence`:

```rust
let palette = input.Sequence.parse("shift shift")?
while input.Listener.next(1000)? is .Some(event) {
    if palette.feed(event) { open_palette()? }
}
```

### Expand abbreviations

```rust
let expander = input.Expander.new()
expander.add(":sig", "Kind regards,\nAda")
input.Listener.start(.All)?
defer input.Listener.stop()
while input.Listener.next(1000)? is .Some(event) {
    if expander.feed(event) is .Some(found) { found.replace()? }
}
```

### Clipboard and selected text

```rust
if input.copy_selection()? is .Some(text) {
    input.paste_text(std.text.lower(text))?
}
input.Clipboard.write("done")?
```

`copy_selection` and `paste_text` put back text that was on the clipboard. Anything else there, such as a picture, is lost.

### Windows and the screen

```rust
if input.wait_for_window("notepad", std.time.millis(5000))? is .Some(window) {
    input.Desktop.focus(window.id)?
    input.Keyboard.type_text("Hello")?
}
if input.Desktop.active()? is .Some(window) {
    if window.mentions("firefox") { input.send("ctrl+t")? }
}
let green = input.Color { red: 0, green: 200, blue: 0 }
let ready = input.wait_for_pixel(input.Point { x: 40, y: 60 }, green, std.time.millis(3000))?
let away = input.Desktop.idle_ms()? > 300000
```

Arrange windows. `usable` leaves out the taskbar:

```rust
if input.Desktop.active()? is .Some(window) {
    let room = input.Desktop.monitors()?[0].usable
    input.Desktop.place(window.id, input.Rect { x: room.x, y: room.y, width: room.width / 2, height: room.height })?
}
```

Find a picture on the screen, such as a button cut out of a screenshot, and click it:

```rust
let button = input.Picture.decode(std.sys.Fs.read("button.png")?)?
if input.wait_for_picture(button, .{}, std.time.millis(5000))? is .Some(found) {
    let middle = found.center()
    input.Mouse.move_to(middle.x, middle.y)?
    input.click(.Left)?
}
```

`input.Desktop.capture(area)?.to_png()?` gives a screenshot as PNG bytes. The picture must be the size it has on the screen.

### Remap and block keys (Windows)

```rust
input.Remapper.remap(.CapsLock, .Escape)?
defer input.Remapper.clear()
input.Remapper.block(.LeftMeta)?
```

Rules change what physical keys do in every program. They end with your program.

### Watch

```rust
input.Listener.start(.Mouse)?
defer input.Listener.stop()
if input.Listener.next(100)? is .Some(event) {
    if event.action is .ButtonDown { button, at } { let _ = dbg(at) }
}
```

`event.injected` is true for input sent by a program, so you can ignore your own.

### Record and replay

```rust
let made = input.record(.All, .F8)?          // until F8
std.sys.write_text("demo.txt", made.to_text())?
let finished = input.replay(made, .{ speed_percent: 200 }) { input.Listener.is_down(.F8) }?
```

If a replay stops early or fails, any keys and buttons it was holding are released.

### Test

```rust
test "greet saves the file" {
    provide { input.Fake } {
        greet()?
        assert input.FakeControl.sent().contains(.Text { text: "Hello 👋" })
        assert input.Mouse.position()? == input.Point { x: 400, y: 300 }
    }
}
```

`FakeControl` can also `emit` events, press hotkeys and make the next call fail.

## Examples

From a clone of this repository:

```sh
blood run examples.selfcheck.main              # does it work on this computer?
blood run examples.hotkey.main                 # shortcuts that work in any program
blood run examples.macro.main -- record a.txt  # a macro recorder
blood run examples.expander.main               # :date becomes today's date
blood run examples.apps.main -- firefox        # bring a window to the front
blood run examples.snap.main                   # arrange windows with Ctrl+Alt+arrows
blood run examples.remap.main                  # Caps Lock as Escape
blood run examples.events.main                 # print clicks and scrolls
```

## Limits

- Windows won't let a normal program control one running as administrator. It often reports success anyway, so `Blocked` isn't guaranteed.
- Antivirus and anti-cheat software may flag programs that send or watch input. Don't use this in online games.
- On Linux, `Event.character` covers Latin letters and symbols; some other alphabets give `.None`. Text put on the clipboard is gone once your program ends, unless a clipboard manager kept it. Finding windows needs a window manager, which every desktop has.
- An accent typed as two keys reaches `Expander` as the plain letter.
- A program has one listener. If `next` isn't called often enough, events are lost; `dropped` counts them.

## Privacy

A listener sees everything typed, including passwords. Tell people when yours is on, watch only what you need, and use `Hotkeys` when you just want a shortcut. This library has no hidden mode, never writes events anywhere by itself, and clears waiting events when you stop.

The clipboard and screenshots can hold private things too. Read them only when the user expects it.

## Development

```sh
blood check && blood lint && blood test
```

The tests use the fakes, so they're safe to run anywhere. [`tests/live_win.c`](tests/live_win.c) checks the real Windows calls: it presses F23 and F24, moves your pointer and types into its own window. [`tests/live_x11.c`](tests/live_x11.c) does the same on a virtual Linux screen.

```sh
clang -std=c11 -DBLOOD_INPUT_TEST_REMAP tests/live_win.c native/blood_input_win.c -luser32 -lgdi32 -ldwmapi -o live.exe && ./live.exe
clang -std=c11 tests/live_x11.c native/blood_input_x11.c -lX11 -lXi -lXtst -lXss -lXinerama -lpthread -o live && xvfb-run -a ./live
```

[MIT](LICENSE)
