# pacprint

Print files from a small window at the top right of the screen (a wlr-layer-shell surface, like pacshot and pacrec), on Wayland. It uses the programs of CUPS (`lpstat`, `lpoptions`, `lp`), so there is no printing library
in it.

```
pacprint report.pdf            # the window shows what will be printed; Enter prints
pacprint -n 2 --duplex=long a.pdf b.pdf
pacprint --now --gray notes.txt   # no window
```

`--wait FILE` is for a program that is still writing the file: the window opens, standard input says `ready` when it is done (closed without it, the
file failed), and Print is off until then (the button says "Preparing…"; the same while a web page is being made a PDF).

Files can also be dropped on the window. With one printer, none is asked for; with more, the printer row changes it. The window offers
only what the printer says it can do (two-sided, color, quality, paper size), and sends only what you changed: with nothing touched it is
`lp -d printer file`.

The window has a preview at the left: the pages of what will be printed as thumbnails (`pdftoppm`, poppler). One page is one large picture; with more, the
thumbnails are as large as lets them all show, and when that would make them narrower than `THUMB_MIN` the preview scrolls (wheel, PageUp and PageDown, or its
bar). Only PDFs have one, and no more than `PREVIEW_PAGES_MAX` pages are drawn.

Pages can be left out: click a thumbnail to select it, Ctrl+click to add or remove one, Shift+click for a range, Ctrl+A for all (a click on the empty part
clears it). Delete (or the button under the thumbnails) leaves the selected pages out, and drawn faint; the same again takes them back. With pages left out
each file is sent to `lp` on its own, with the pages that stay (together with `--pages`, if given); a file with none left is not sent, and when no page is left
Print is off. Pages after the first `PREVIEW_PAGES_MAX` cannot be left out.

A web page (`.html`, `.htm`, `.xhtml`) is made a PDF first, by `pacprint-html2pdf`: its own program, so that pacprint carries no web engine. It runs WPE WebKit
from [pacwebkit](../pacwebkit) (its patch 0007 adds `webkit_web_view_print_to_pdf_file`) headlessly: the print style sheet, A4, 2 cm margins, JavaScript off.
The sheets are portrait; `-L`/`--landscape` (or `landscape = true` in the settings) starts them landscape, and a Layout row in the window, shown when there is a web page,
changes it (the page is made again).
Build it with `make pacprint-html2pdf` (needs that WebKit; `make install` installs it if it was built). Without it a web page is refused, with that said.
The PDFs and the pictures are kept in a private folder under `$XDG_RUNTIME_DIR` that is removed when the window closes.

Build: `make` (needs `../pacommon` or the submodule: `git submodule update --init`). Test: `make test`, `make sanitize`.
Settings: [pacprint.conf](pacprint.conf). Principles: [pacommon/PRINCIPLES.md](pacommon/PRINCIPLES.md).

Not yet: a page range typed in the window, a file picker, remembering the last choices, a preview of files that are not PDFs.
