# AGENTS.md

For AI agents (and people) working in pacprint. Short on purpose: everything in [pacommon/AGENTS.md](pacommon/AGENTS.md) applies (read it first),
plus what is here.

```
make          # build ./pacprint with the hardening flags
make test     # unit tests, no display and no printer needed (stand-ins for lp, lpstat and lpoptions)
make sanitize # the same under AddressSanitizer and UBSan
```

## Layout

```
src/main.c      the order of things: settings, files, window, loading the printers, printing
src/options.*   the settings and the command line
src/print.*     CUPS: reading what lpstat and lpoptions say, lp's arguments, running them. No Wayland.
src/preview.*   the pictures of the pages, on a thread (pdftoppm), for the window's left side
src/ui.*        the window
tools/          pacprint-html2pdf: a web page as a PDF (WPE WebKit, a program of its own; `make pacprint-html2pdf`)
```

## Things to know

- **Each CUPS program takes about a second** here (they wait for printers on the network), so `load()` runs on a thread started before the window exists (`lpoptions` on a second one, beside `lpstat -a`), and the window says it is looking. The thread fills private copies; the main thread copies them in when a pipe wakes `poll`.
- **Threads that start programs take turns** (`print.c`'s `run_for` holds a lock while `job_start` makes the environment). Four things run beside the window: `load()`, the PDF of a web page (`main.c`'s `Convert`, one at a time, which turns Print off through the same `ui_pending` as `--wait`), and the page pictures (`preview.c`). The last two wake `poll` through the `wake` pipe; only the main thread changes the job.
- **The private folder** (`print_tempdir`) holds the converted PDFs and the page pictures; `print_tempdir_remove` takes it away on exit (not if the process is killed by a signal).
- **`lpstat -e` lists discovered duplicates** (`NAME_USB`) that are not queues: the printers come from `lpstat -a`.
- Only what differs from the printer's own default is sent to lp. Files are absolute paths, so lp never takes one for an option.
- Testing a print: put a fake `lp` first in PATH. Never run `--now` against the real printer from a test.
