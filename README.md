# nugsurf

FrogFind browser for **Nugget Linux** (`nugdesk`), built for Mac SE + Radius
accelerator (also runs on stock 68000 builds).

Uses FrogFind’s **public HTML** over plain HTTP — not FrogSurf’s private
`application/x-frogsurf-page` format. Desktop contracts (bookmarks, picture
windows, keys, pointer areas) are documented in [NOTES-frogsurf.md](NOTES-frogsurf.md).

## Build

Requires the Nugget Docker toolchain (`macplus-build`):

```sh
make          # 68020 Radius binary + install into HD00_nugget_linux_radius.hda
make nugsurf  # binary only
make 68000    # stock 68000 binary
```

## Use

1. Boot the Radius HD image, bring the network up (`eth-up` / Network panel).
2. Open **Applications → nugsurf**.
3. Type a search or URL in the address bar (Cmd-L), Return to go.
4. Cmd-[ / ] back/forward, Cmd-D bookmark, Cmd-B bookmarks, Esc stop.
5. Picture links open in their own windows (up to four); saved as `/tmp/PictureN.pntg`.

## On-disk test pages (no network)

`make hda` installs four linked pages into the Radius image at
`/usr/share/nugsurf-test/`. In nugsurf: **Go → Test Pages** (Cmd-T), or open
`file:///usr/share/nugsurf-test/index.html`.

| Page | Purpose |
|---|---|
| `index.html` | Hub + one image |
| `scroll.html` | Long text (scrolling) |
| `gallery.html` | Text + JPEGs |
| `limits.html` | Many links + large JPEG |

## Settings and bookmarks

With the home volume mounted at `/root` (e.g. `HD10_home_directory.hda`):

- Settings → `/root/.config/nugsurf/prefs` (scroll speed: 6/8/10/12 lines per arrow click)
- Bookmarks → `/root/.config/nugsurf/bookmarks`

Without Home, bookmarks fall back to HFS `NugPrefs`. Default scroll speed is **8 lines**.
