# FrogSurf → nugsurf desktop contracts

Learned from the public FrogSurf bFLT strings and `nugget-linux/desktop/README.md`
(not source). nugsurf matches these contracts; it does **not** speak
`application/x-frogsurf-page`.

## Wire protocol (FrogSurf only — we do not clone this)

- Host always `frogfind.com`, HTTP/1.0
- `User-Agent: FrogSurf-Mac/0.1 (Macintosh Plus)`
- `Accept: application/x-frogsurf-page`
- Paths: `/?q=…`, `/read?a=…` (note `/read` not `/read.php`)

nugsurf instead uses FrogFind’s public HTML (`/?q=`, `/read.php?a=`) and
`Accept: text/html`. Images are fetched through FrogFind’s HTTP proxy
(`/read.php?a=<image-url>`) so TLS origins still work over plain HTTP.

## nugdesk / SDK contracts nugsurf must honor

| Contract | FrogSurf | nugsurf |
|---|---|---|
| Launch | Desktop-started NUGAPP1 | `nug_init()` |
| Stack | 8192 | `STACK=8192` |
| Temp dir | `/tmp/.frogsurf*` | `/tmp/.nugsurf*` |
| Bookmarks | `NugPrefs:FrogSurf Bookmarks` | `/root/.config/nugsurf/bookmarks` (Home HD); NugPrefs fallback |
| Clipboard | `/tmp/.clipboard` | same (via `nugfield` / Edit) |
| Pictures | max 4 windows; Save as MacPaint PNTG | same |
| Pointer | hand over links; I-beam in address | `nug_pointer_areas` |
| Memory | “Not enough memory…”; `nug_room()` | same |
| Keys | Cmd-L address, Cmd-[ / ] history, Cmd-D bookmark, Cmd-B bookmarks, Esc stop | same |
| Network errors | eth-up / DNS messaging | same tone |

## UI notes from FrogSurf help string

> Return opens a link; Up/Down scroll; Space pages. Cmd-L: address or search.
> Cmd-[ and Cmd-]: back and forward. Cmd-D: bookmark the page (on the apps
> disk); Cmd-B: the bookmarks. Esc stops.

## Build note

FrogSurf was a Nano-X port (`nugnx` + `-DNUGNX_OFFSCREEN`). New Nugget apps
use pure `nugapp`; nugsurf follows NugIRC/NugBook.
