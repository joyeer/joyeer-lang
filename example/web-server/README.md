# Markdown documentation web server

A static documentation web server, written in Joyeer, that serves a directory of
Markdown files (such as [`specs/`](../../specs/README.md) or the sample
[`site/`](site/)) as a website. Each request reads the target Markdown file,
renders it to HTML, and answers; there is nothing to rebuild when a page
changes. A pool of worker tasks serves connections concurrently
([spec §21](../../specs/21-concurrency.md)).

> The server uses the provisional [TCP functions of `System`](../../specs/18-host.md#186-tcp-networking).
> `GET`, `HEAD`, `304`, `404`, `405`, and `/healthz` were verified with the
> worker pool. The example is not in the root Fern workspace; CTest exercises
> its request-head deadline and idle-worker dispatch.

## Layout

| Path | Purpose |
|---|---|
| [`src/main.joyeer`](src/main.joyeer) | CLI/env configuration, `/healthz`, ETag/304 caching, accept loop, worker pool |
| [`src/http.joyeer`](src/http.joyeer) | Request-head deadline reader, request-line & header parsing, HTTP/1.1 responses |
| [`src/site.joyeer`](src/site.joyeer) | Safe URL-to-`.md` resolution (`index.md` / `README.md`), sidebar navigation, docs HTML layout |
| [`src/markdown.joyeer`](src/markdown.joyeer) | Linear-time Markdown renderer (GFM tables, heading anchor IDs, nested lists, code fences, inline links) |
| [`site/`](site/) | Sample site used by tests and local quick-start |
| [`deploy/`](deploy/) | Azure deployment templates (`joyeer-specs.service`, `Caddyfile`, `Dockerfile`) |

Only `main.joyeer` and `http.joyeer` (reading the request head) call the
network API.

## Run it locally

From this directory (the compiler must be built with the standard libraries
staged beside it):

```text
fern run --compiler <path-to-joyeer> -- site --port 8080
```

To host the Joyeer language specification directly from the repository root:

```text
joyeer --module-name example.web_server -O2 -o web-server -- \
  example/web-server/src/main.joyeer \
  example/web-server/src/http.joyeer \
  example/web-server/src/site.joyeer \
  example/web-server/src/markdown.joyeer

./web-server specs \
  --address 127.0.0.1 \
  --port 8080 \
  --workers 8 \
  --parent-base-url https://github.com/joyeer/joyeer-lang/blob/main \
  --repo-url https://github.com/joyeer/joyeer-lang
```

Then open <http://127.0.0.1:8080/>.

## Configuration

CLI flags override environment variables, which override defaults:

| CLI flag | Environment variable | Default | Purpose |
|---|---|---|---|
| `[site-directory]` | `SITE_ROOT` | `site` | Directory of `.md` files to serve |
| `--address a.b.c.d` | `BIND_ADDRESS` | `127.0.0.1` | IPv4 address to bind (`0.0.0.0` for containers/network) |
| `--port n` | `PORT`, `WEBSITES_PORT` | `8080` | TCP port (`0` picks a free port and prints it) |
| `--workers n` | `WORKERS` | `4` | Worker tasks (`1` to `64`) |
| `--title text` | `SITE_TITLE` | index/README heading | Site title shown in the header and `<title>` |
| `--parent-base-url url` | `PARENT_BASE_URL` | *(none)* | Rewrites `../path` links (e.g. `../docs/...` in `specs/`) to `<url>/path` |
| `--repo-url url` | `REPO_URL` | *(none)* | Repository URL shown with a GitHub icon link in the page header |
| `--help` / `-h` | — | — | Print usage and exit `0` |

## URL mapping and HTTP behavior

| Request | Result |
|---|---|
| `/healthz` | `200 OK` (`text/plain; charset=utf-8`, body `ok\n`) for load-balancer / container probes |
| `/` | `<root>/index.md`, else `<root>/README.md` |
| `/00-preamble`, `/00-preamble.md` | `<root>/00-preamble.md` (falls back to `00-preamble/index.md` or `00-preamble/README.md`) |
| `/docs/` | `<root>/docs/index.md`, else `<root>/docs/README.md` |

- Only `GET` and `HEAD` are accepted (other methods receive `405 Method Not Allowed`).
- Top-level `.md` files in `<root>` are discovered at startup to build the
  responsive sidebar and Previous/Next chapter links (`index.md`/`README.md`
  first, then deterministic byte order so `00-preamble.md`..`21-concurrency.md`
  and `appendix-a`..`appendix-c` appear in chapter order).
- Responses include SHA-256 `ETag` and `Cache-Control: public, max-age=60`
  headers and honor `If-None-Match` with `304 Not Modified`.

## Deploying `specs/` to Azure

Put TLS termination in front of this server (Azure Container Apps ingress,
Azure App Service front end, or Caddy/nginx on an Azure Linux VM).

### Option 1: Azure Linux VM (systemd + Caddy automatic HTTPS)

1. Build the Linux release binary on your Linux host or VM:
   ```text
   joyeer --module-name example.web_server -O2 -o web-server -- \
     example/web-server/src/main.joyeer \
     example/web-server/src/http.joyeer \
     example/web-server/src/site.joyeer \
     example/web-server/src/markdown.joyeer
   ```
2. Copy `web-server` and `specs/` to `/opt/joyeer-specs/` on the Azure VM.
3. Install [`deploy/joyeer-specs.service`](deploy/joyeer-specs.service) into
   `/etc/systemd/system/joyeer-specs.service` and start it:
   ```text
   sudo systemctl daemon-reload
   sudo systemctl enable --now joyeer-specs
   curl -fsS http://127.0.0.1:8080/healthz
   ```
4. Install Caddy, adapt [`deploy/Caddyfile`](deploy/Caddyfile) with your domain
   name, open ports 80/443 in the Azure VM Network Security Group, and reload
   Caddy.

### Option 2: Azure Container Apps / Azure App Service (Linux container)

1. Build the Linux binary into `dist/web-server` (matching the container target
   architecture, typically `linux/amd64` or `linux/arm64`).
2. Build and push the image using [`deploy/Dockerfile`](deploy/Dockerfile):
   ```text
   docker build -f example/web-server/deploy/Dockerfile -t <acr>.azurecr.io/joyeer-specs:latest .
   docker push <acr>.azurecr.io/joyeer-specs:latest
   ```
3. Deploy to Azure Container Apps (target port `8080`, HTTP health probe
   `/healthz`) or Azure App Service (Linux container; `WEBSITES_PORT` is read
   automatically).

## Safety properties

- **Path traversal.** A target is served only if every segment is made of ASCII
  letters, digits, `.`, `_` and `-` and does not start with `.`. That rejects
  `..`, hidden files, `:` (drive letters, NTFS streams), backslashes, percent
  escapes and non-ASCII names, before any file is touched.
- **Links.** The server refuses anything that is not a regular file, but it
  does not resolve symbolic links itself, and `fileKind` is not a sandbox.
  Keep the site directory free of links that point outside it.
- **Markup injection & CSP.** All text is HTML-escaped, raw HTML in Markdown is
  displayed as text, and links with schemes other than `http`, `https` and
  `mailto` are shown as plain text. HTML responses emit a strict
  `Content-Security-Policy` with zero script execution (`default-src 'none'; style-src 'unsafe-inline'`).
- **Request and send timeouts.** Workers enforce a 5-second total deadline to
  read the request head (`408 Request Timeout`) and a 15-second total deadline
  to send the response (`tcpSendWithin`), so stalled clients cannot pin workers
  indefinitely.
- **Memory.** A request head is limited to 16 KiB and a page to 1 MiB. Page
  authors are trusted.

## How the pool works

Each worker has two capacity-one channels: a job inbox and a signal that it is
idle. The accept loop waits for any signal, receives it, then **moves** the
accepted connection to that worker. If all workers are busy, the accept loop
holds one connection until one becomes idle. It never queues a job behind a
busy worker while another is idle. Site configuration and navigation are built
once at startup and passed by value to each worker; pages are read and rendered
per request without shared mutable state.

On shutdown, the accept loop closes the job senders and idle receivers before
joining so a worker can leave either blocking channel operation
([decision 0019](../../docs/decisions/0019-channels.md)).

## Limits to know about

- **`runProcess` cannot be used** in a program that starts tasks
  ([spec §21.6](../../specs/21-concurrency.md)).
- **No TLS, no HTTP keep-alive, no compression, no request bodies.** Place a
  reverse proxy (Caddy, nginx, or Azure ingress) in front for TLS and gzip/zstd.
- **Markdown subset.** See [`site/docs/markdown.md`](site/docs/markdown.md).
- Top-level sidebar navigation is scanned once at startup; restart the server
  when adding or removing top-level chapter files (edits to existing pages take
  effect immediately on the next request).
