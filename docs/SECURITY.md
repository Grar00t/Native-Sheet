# Security

Native Sheet is a local program: one process, one user, one computer. This
document states what it protects, against whom, and how. Source:
`src/ns_server.c` (request policy), `src/ns_http.c` (HTTP), `src/ns_api.c`
(commands), the parsers listed in [FILE-FORMATS.md](FILE-FORMATS.md).

## Assets and threats

The server can read and write any file the user can, because opening and
saving workbooks by path is its job. The asset to protect is therefore the
user's files and the open workbook, and the threats are:

| Threat | Example |
|--------|---------|
| A web page in the same browser | a site sends `fetch('http://127.0.0.1:<port>/api/file', …)` or uses DNS rebinding to reach the server |
| Another account on the same computer | connects to the loopback port and sends commands |
| A malicious workbook | crafted `.xlsx`/CSV aimed at the parsers, formulas that try to escape, links, pictures |
| A file read by another program | an exported CSV that runs formulas when opened elsewhere |

Out of scope: malware running as the same user (it can already read the
user's files), browser extensions granted access to every page, and anyone
with administrator rights.

## No outbound traffic

The program never initiates a network connection: no update checks, usage
statistics, crash reports, fonts, scripts or images from elsewhere. This is
enforced, not just intended. The `hygiene` test fails the build when:

- `src/` contains `connect(`, `sendto(`, `gethostbyname` or common HTTP
  client calls, or `getaddrinfo` anywhere except the loopback listener;
- `ui/` contains `sendBeacon`, `WebSocket`, `EventSource`,
  `XMLHttpRequest`, `importScripts` or a service worker;
- any file has a URL whose host is not a file-format namespace, a loopback
  address or a reserved example domain.

The Content Security Policy (below) additionally stops the page itself from
contacting any other origin. The only way data leaves the computer is a
hyperlink the user clicks, which the browser opens in a new tab.

## Listener

- The server binds to `127.0.0.1` or `::1` only; `--host` with any other
  address is refused at start-up. The port is chosen by the operating system
  unless `--port` is given.
- One thread, a `select()` loop and non-blocking sockets. At most 64
  connections; a connection idle for 60 s is closed.

## Access token

- 32 bytes from the operating system's generator (`/dev/urandom`,
  `rand_s`), as 64 hex digits. If that generator is unavailable the server
  refuses to start rather than fall back to a predictable token.
- The address printed at start-up carries the token in the fragment
  (`/#token=…`). Browsers do not send fragments in requests or `Referer`
  headers, so the token does not appear in request lines or logs. The page
  moves it to `localStorage` for its own origin (`http://127.0.0.1:<port>`).
- Every `/api/` request must carry it in the `X-NS-Token` header; the
  comparison takes the same time whatever the input. A custom header also
  means a cross-origin page cannot send the request without a CORS preflight,
  which the server never approves.
- Static files (the interface itself) do not need the token; they contain no
  user data.

## Request policy

Checked in this order by `ns_server_handle`:

1. `Host` must be exactly `127.0.0.1:<port>`, `localhost:<port>` or
   `[::1]:<port>`; otherwise 421. This defeats DNS rebinding, where a
   hostile domain is re-pointed at 127.0.0.1.
2. Non-API paths: only `GET`/`HEAD`; the path may contain only letters,
   digits, `-`, `_`, `.` and `/`, and no `..` or `//`; files come from the
   table compiled into the executable (from disk only with `--ui-dir`).
3. API paths: an `Origin` header, when present, must be this server's
   origin (403); the token must match (401); the method must be `POST` (405).

HTTP parsing limits: request head 32 KB (431), body 256 MB (413), bodies
must have `Content-Length` (411 for chunked).

Response headers on every response: `X-Content-Type-Options: nosniff`,
`Referrer-Policy: no-referrer`, `X-Frame-Options: DENY`,
`Cross-Origin-Opener-Policy` and `Cross-Origin-Resource-Policy:
same-origin`, a `Permissions-Policy` denying camera, microphone,
geolocation, payment and USB, and `Cache-Control: no-store`. HTML responses
also carry:

```
Content-Security-Policy: default-src 'none'; script-src 'self';
  style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:;
  connect-src 'self'; font-src 'self'; frame-ancestors 'none';
  base-uri 'none'; form-action 'none'
```

Inline scripts, `eval`, framing and requests to other origins are blocked.
Inline styles are allowed because the grid and dialogs position elements
with style attributes.

## Untrusted workbooks

- **Parsers** check every length against the remaining input. ZIP: at most
  20,000 entries, 256 MB per entry, 1 GB inflated per file, CRC checked,
  ZIP64 and encrypted entries refused. XML: any `<!DOCTYPE` or `<!ENTITY`
  is an error, so no external entities and no entity expansion. JSON:
  nesting depth at most 256. Formulas: nesting depth 200, LAMBDA recursion
  1,000.
- **Protected View**: a file uploaded through the browser opens read-only.
  Every mutating command returns 423 until the user chooses Enable Editing.
- **Formulas** cannot reach the file system, the network or the clipboard.
  There are no functions that call out (`WEBSERVICE`, `RTD`, DDE and external
  workbook references are not supported); `ENCODEURL` only transforms text.
- **Links** are stored only with the schemes `http`, `https`, `mailto` and
  `file`. The interface opens only `http`, `https` and `mailto`, in a new tab
  with `noopener,noreferrer`, and only when the user clicks.
- **Pictures** must be `data:` URLs of PNG, JPEG, GIF, WebP, BMP or SVG, and
  are displayed with `<img>`, where SVG scripts do not run.
- **Text** from the workbook is inserted into the page with `textContent`
  or drawn on the canvas, never parsed as HTML. The only markup inserted as
  HTML is the interface's own icons. HTML pasted from the clipboard is
  parsed with `DOMParser` into a separate inert document (no scripts run,
  nothing loads) and only the text of its table cells is read.
- **Scripts** (macros) are lists of API commands. They run inside the same
  policy as typed commands and cannot call other scripts.

## Files written

- Saves write a new file next to the target with exclusive creation
  (`O_EXCL`; an existing file or symbolic link with the temporary name makes
  the save fail instead of being followed), then rename it over the target.
  An overwritten file keeps its permission bits.
- Recovery files go to `$TMPDIR` (`%TEMP%` on Windows, `/tmp` if unset) as
  `native-sheet-recovered-<time>.xlsx` with mode 0600, every 5 minutes while
  there are unsaved changes and when the server stops.
- CSV export prefixes text that starts with `=`, `+`, `-`, `@`, tab or
  carriage return with an apostrophe and quotes it, so another program does
  not run it as a formula.

## Protection is not encryption

Sheet and workbook protection follow the file format: the password is stored
as a salted, iterated SHA-512 hash (100,000 rounds) and checked in constant
time, but the cell data stays readable in the file. Protection prevents
accidental edits; it does not keep data secret.

## Known limitations

- Traffic on the loopback interface is plain HTTP. Other accounts cannot
  read loopback traffic without administrator rights, which is outside the
  threat model.
- The token sits in `localStorage` for the server's origin. Only scripts
  from that origin can read it, and the CSP admits only the server's own
  files. A browser extension with access to all pages can read it.
- Anyone holding the token has the user's file access through `file` and
  `listDir`. Do not share the address with other people; Share > Copy Link
  is meant for windows on the same computer.
- The Windows build is compiled (Clang, MinGW-w64 target) but not run in
  this repository's tests.
