# Security

## Reporting a problem

Open an [issue](https://github.com/devyo1/blood-input/issues) saying that you found a security problem and how to reach you. Leave the details out, since issues are public.

Fixes go into the newest version. Older versions don't get them.

## What to know before using it

- A `Listener` sees everything typed, including passwords. The clipboard and screenshots can hold private things too.
- The files in `native/` are C, because Windows and X11 offer the keyboard and mouse only through C. That is why installing needs `--allow-ffi`.
- The package never uses the network, and writes no files by itself.
- Blood is pre-alpha, and this package has had no independent security review.
