# GCWM Go services

`gcwm-services` is a Linux HTTP process that exposes local compositor control, application launching, system metrics, and power actions. The module path is `gcwm/services`, it requires Go 1.22 or later, and it uses only the Go standard library.

The compositor-backed endpoints communicate with GCWM over its Unix datagram IPC socket. The application, metrics, and power endpoints operate directly in the service process's session.

## Build and run

From the repository root:

```sh
make -j"$(nproc)"
cd src/services
go build -o ../../build/gcwm-services ./cmd/gcwm-services
cd ../..
./build/gcwm-services
```

The default listener is `http://127.0.0.1:8765`.

```text
gcwm-services [-addr ADDRESS] [-socket PATH]
```

| Setting | Default | Purpose |
| --- | --- | --- |
| `-addr` | `GCWM_SERVICE_ADDR`, then `127.0.0.1:8765` | HTTP listen address passed to `net/http`. |
| `-socket` | `GCWM_SOCKET`, then automatic discovery | GCWM Unix datagram socket path. |

Examples:

```sh
./build/gcwm-services -addr 127.0.0.1:8765
./build/gcwm-services -socket /run/user/1000/gcwm-wayland-0.sock
GCWM_SERVICE_ADDR=127.0.0.1:9000 ./build/gcwm-services
```

Run the service in the same graphical session as GCWM when using automatic socket discovery. If GCWM is running nested and the service is started from the host desktop's shell, the shell's `WAYLAND_DISPLAY` identifies the host compositor. Pass the GCWM socket reported at startup with `-socket`, or set `GCWM_SOCKET`.

### Socket discovery

`internal/compositor.Client` resolves the destination in this order:

1. Its `SocketPath` field, populated by `-socket` in the executable.
2. `GCWM_SOCKET` when nonempty.
3. `$XDG_RUNTIME_DIR/gcwm-$WAYLAND_DISPLAY.sock`.

Discovery fails with an explanatory error when no explicit path is configured and either required environment variable is empty. Each request creates a unique abstract Unix datagram peer named `gcwm-services-PID-SEQUENCE`, sends one command, and reads one reply of at most 16384 bytes. The operation has a two-second deadline or the caller's earlier deadline.

### HTTP server lifecycle

The server uses these timeouts:

| Timeout | Duration |
| --- | --- |
| Read header | 5 seconds |
| Read request | 10 seconds |
| Write response | 20 seconds |
| Idle keep-alive | 60 seconds |

SIGINT and SIGTERM start a graceful shutdown with a five-second limit. Startup and shutdown failures are logged through the standard `log` package. A listener failure terminates the process with a nonzero status.

## HTTP conventions

Requests and responses use JSON where a body is documented. Send `Content-Type: application/json` for POST requests with bodies.

JSON decoding has a 64 KiB body limit, rejects unknown object fields, and requires exactly one JSON value. Empty bodies, trailing values, malformed JSON, oversized bodies, and unknown fields produce HTTP 400. Unsupported methods and paths are handled by Go's `http.ServeMux`, normally with HTTP 405 and 404 respectively.

Errors from GCWM, the operating system, or validation are returned as:

```json
{"error":"description"}
```

Successful responses use `Content-Type: application/json`. HTTP errors include underlying error text, which can contain local paths or operating-system details.

### Status-code summary

| Endpoint | Success | Expected error statuses |
| --- | --- | --- |
| `GET /healthz` | 200 | None in normal operation |
| `GET /v1/compositor/status` | 200 | 502 for IPC failure or compositor error |
| `POST /v1/workspaces/switch` | 200 | 400 for invalid JSON/workspace; 502 for IPC failure |
| `POST /v1/windows/workspace` | 200 | 400 for invalid JSON/workspace; 502 for IPC failure |
| `POST /v1/windows/resize` | 200 | 400 for invalid JSON/dimensions; 502 for IPC failure |
| `POST /v1/windows/resize-by` | 200 | 400 for invalid JSON/deltas; 502 for IPC failure |
| `POST /v1/windows/float` | 200 | 502 for IPC failure or compositor error |
| `POST /v1/windows/tile` | 200 | 502 for IPC failure or compositor error |
| `POST /v1/windows/swap` | 200 | 400 for invalid JSON/direction; 502 for IPC failure |
| `POST /v1/windows/stack/resize` | 200 | 400 for invalid JSON/direction; 502 for IPC failure |
| `POST /v1/apps` | 202 | 400 for invalid JSON; 422 for launch/lookup failure |
| `GET /v1/system` | 200 | 500 for metrics or hostname failure |
| `POST /v1/power` | 202 | 400 for invalid JSON/action; 500 for `systemctl` failure |

## Endpoints

### `GET /healthz`

Reports that the HTTP process is responding. It does not connect to GCWM or check `systemctl`.

Response, HTTP 200:

```json
{"status":"ok"}
```

```sh
curl -s http://127.0.0.1:8765/healthz
```

### `GET /v1/compositor/status`

Sends the native `status` IPC command.

Response, HTTP 200:

```json
{"status":"ok outputs=1 windows=2 workspace=1 focused=foot"}
```

The `status` string is the native compositor reply. It contains the connected output count, mapped window count across all workspaces, active workspace number, and focused window title. The title can be empty and embedded title newlines are replaced with spaces.

```sh
curl -s http://127.0.0.1:8765/v1/compositor/status
```

An unavailable socket, timeout, malformed reply, or native `error` reply produces HTTP 502.

### `POST /v1/workspaces/switch`

Switches the focused or pointer output to one of workspaces 1–9. Each output selects its workspace independently. Switching exits fullscreen on that output and focuses a visible window when one exists.

Request:

```json
{"workspace":2}
```

Response, HTTP 200:

```json
{"status":"ok","workspace":2}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/workspaces/switch \
    -H 'Content-Type: application/json' -d '{"workspace":2}'
```

Invalid JSON or a workspace outside 1–9 produces HTTP 400. IPC failure produces HTTP 502.

### `POST /v1/windows/workspace`

Moves the focused window to workspace 1–9 without following it. Focus remains with a visible window on the source workspace, and the moved window retains its floating geometry and stack-height weight.

Request:

```json
{"workspace":3}
```

Response, HTTP 200:

```json
{"status":"ok","workspace":3}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/workspace \
    -H 'Content-Type: application/json' -d '{"workspace":3}'
```

Invalid JSON or a workspace outside 1–9 produces HTTP 400. IPC failure and a compositor response such as `no focused window` produce HTTP 502.

### `POST /v1/windows/resize`

Floats the focused window, centers its decorated bounds on its output, and sets its xdg content dimensions. Border pixels are additional to `width` and `height`.

Request:

```json
{"width":1280,"height":720}
```

Both fields are required in practice because omitted numeric fields decode as zero. Each dimension must be from 1 through 16384.

Response, HTTP 200:

```json
{"status":"ok","width":1280,"height":720,"floating":true}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/resize \
    -H 'Content-Type: application/json' \
    -d '{"width":1280,"height":720}'
```

Invalid JSON or dimensions produce HTTP 400. IPC failure and a compositor response such as `no focused window` produce HTTP 502.

### `POST /v1/windows/resize-by`

Floats the focused window if necessary, preserves its position, and adds signed deltas to its content dimensions. Results are clamped to 1–16384 pixels per dimension.

Request:

```json
{"delta_width":50,"delta_height":-50}
```

Each delta must be from -16384 through 16384. Zero is accepted; omitted numeric fields decode as zero.

Response, HTTP 200:

```json
{"status":"ok","delta_width":50,"delta_height":-50,"floating":true}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/resize-by \
    -H 'Content-Type: application/json' \
    -d '{"delta_width":50,"delta_height":-50}'
```

Invalid JSON or deltas produce HTTP 400. IPC failure and a compositor response such as `no focused window` produce HTTP 502.

### `POST /v1/windows/float`

Toggles floating for the focused window. Entering floating preserves its current content size and position; toggling a floating window returns it to tiling. No request body is needed.

Response, HTTP 200:

```json
{"status":"ok"}
```

The response does not report the resulting mode because the native `float` command is a toggle. IPC failure produces HTTP 502.

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/float
```

### `POST /v1/windows/tile`

Returns the focused floating window to the master-and-stack layout. No request body is needed. If the focused window is already tiled, the native command has no effect and still succeeds.

Response, HTTP 200:

```json
{"status":"ok","floating":false}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/tile
```

IPC failure produces HTTP 502.

### `POST /v1/windows/swap`

Swaps the focused tiled window with its adjacent tiled neighbor on the same output. This includes master/stack swaps and right-column swaps. The operation does not wrap at either boundary.

Request:

```json
{"direction":"next"}
```

`direction` must be `next` or `previous`.

Response, HTTP 200:

```json
{"status":"ok","direction":"next"}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/swap \
    -H 'Content-Type: application/json' -d '{"direction":"next"}'
```

Invalid JSON or direction produces HTTP 400. IPC failure produces HTTP 502.

### `POST /v1/windows/stack/resize`

Changes the focused right-column window's relative height weight by 0.1. Other stack windows compensate, and weights are limited to 0.2–5.0. At least two stack windows are required; master and floating windows are unaffected.

Request:

```json
{"direction":"increase"}
```

`direction` must be `increase` or `decrease`.

Response, HTTP 200:

```json
{"status":"ok","direction":"increase"}
```

```sh
curl -s -X POST http://127.0.0.1:8765/v1/windows/stack/resize \
    -H 'Content-Type: application/json' -d '{"direction":"increase"}'
```

Invalid JSON or direction produces HTTP 400. IPC failure produces HTTP 502.

### `POST /v1/apps`

Resolves and starts an executable directly, without shell parsing.

Request:

```json
{"command":"foot","args":["--title","GCWM terminal"]}
```

`command` is required and cannot be empty or whitespace. `args` is optional; each array entry is passed as one literal argument. Shell expansions, pipelines, redirections, and command substitutions are not interpreted. A relative or absolute path can be supplied; a bare executable name is resolved with `exec.LookPath` using the service process's `PATH`.

Response, HTTP 202:

```json
{"pid":12345,"command":"/usr/bin/foot"}
```

`pid` is the started child process ID. `command` is the resolved executable path. HTTP 202 confirms that `Start` succeeded; it does not mean the application remained running. The child starts in a new session and is reaped asynchronously. A disconnected HTTP request does not terminate it.

```sh
curl -s -X POST http://127.0.0.1:8765/v1/apps \
    -H 'Content-Type: application/json' \
    -d '{"command":"foot","args":[]}'
```

Malformed JSON produces HTTP 400. An empty command, unresolved executable, or process-start failure produces HTTP 422.

### `GET /v1/system`

Returns a host snapshot after sampling aggregate CPU counters. The default sampling interval is 150 ms; request cancellation interrupts the wait.

Response, HTTP 200:

```json
{
  "timestamp":"2026-01-02T03:04:05.123456789Z",
  "hostname":"host",
  "platform":"linux",
  "cpu":{"usage_percent":12.5,"logical_cores":16},
  "memory":{
    "total_bytes":16777216000,
    "used_bytes":4194304000,
    "available_bytes":12582912000,
    "usage_percent":25
  },
  "load_average":{"one":0.5,"five":0.75,"fifteen":1},
  "uptime_seconds":12345.67
}
```

Fields:

| Field | Meaning |
| --- | --- |
| `timestamp` | UTC collection time in Go's RFC 3339 JSON format. |
| `hostname` | Result of `os.Hostname`. |
| `platform` | Go's `runtime.GOOS`; this implementation reads Linux procfs. |
| `cpu.usage_percent` | Non-idle aggregate CPU time between two `/proc/stat` samples, as a percentage. Idle includes `idle` and `iowait`. |
| `cpu.logical_cores` | Logical CPUs available to the process according to `runtime.NumCPU`. |
| `memory.total_bytes` | `MemTotal` from `/proc/meminfo`, converted from KiB to bytes. |
| `memory.available_bytes` | `MemAvailable`, converted to bytes. |
| `memory.used_bytes` | `total_bytes - available_bytes`. |
| `memory.usage_percent` | Used memory divided by total memory, multiplied by 100. |
| `load_average` | The first three values in `/proc/loadavg`, representing 1, 5, and 15 minutes. |
| `uptime_seconds` | The first value in `/proc/uptime`. |

```sh
curl -s http://127.0.0.1:8765/v1/system
```

Procfs parsing/read failures, invalid counters, hostname failure, and request cancellation produce HTTP 500.

### `POST /v1/power`

Executes one allowlisted `systemctl` action.

Request:

```json
{"action":"suspend"}
```

Supported values are `suspend`, `hibernate`, `reboot`, and `poweroff`. The action is passed directly as one argument to `systemctl`, with a 15-second execution limit including request cancellation.

Response, HTTP 202:

```json
{"status":"accepted","action":"suspend"}
```

A successful response means `systemctl` returned success. These operations affect the real machine and require the service session's existing authorization.

```sh
curl -s -X POST http://127.0.0.1:8765/v1/power \
    -H 'Content-Type: application/json' \
    -d '{"action":"suspend"}'
```

Invalid JSON or an unsupported action produces HTTP 400. Missing `systemctl`, authorization failure, nonzero exit, or timeout produces HTTP 500 and can include command output in the error text.

## Go package reference

All packages beneath `internal` can be imported only by code within the `gcwm/services` module's allowed internal-package scope.

### `cmd/gcwm-services`

`main()` reads `GCWM_SERVICE_ADDR` and `GCWM_SOCKET`, parses flags, constructs a `compositor.Client`, injects it into `windows.Service`, and places that value in `api.Server`. Zero-value `apps.Service`, `sysinfo.Service`, and `power.Service` fields supply their default behavior. It creates the HTTP server and manages signal-driven shutdown.

### `internal/api`

```go
type Server struct {
    Windows windows.Service
    Apps    apps.Service
    System  sysinfo.Service
    Power   power.Service
}

func (s Server) Routes() http.Handler
```

`Routes` creates a new `http.ServeMux` and registers all thirteen method-and-path routes. Handler methods are `compositorStatus`, `switchWorkspace`, `moveWindowToWorkspace`, `resizeWindow`, `resizeWindowBy`, `floatWindow`, `tileWindow`, `swapWindow`, `resizeStack`, `launchApp`, `systemInfo`, and `powerAction`; they decode requests, invoke the corresponding service, and map errors to the statuses above.

Private helpers:

- `decodeJSON(response, request, destination)` applies the 64 KiB limit, unknown-field rejection, and single-value requirement.
- `writeError(response, status, err)` writes the standard error object.
- `writeJSON(response, status, value)` sets the JSON content type and status, then encodes one response value. Encoding errors after the response starts are intentionally ignored.

### `internal/compositor`

```go
type Client struct {
    SocketPath string
}

func (c Client) Command(ctx context.Context, command string) (string, error)
func (c Client) socketPath() (string, error)
```

`Command` rejects whitespace-only commands, resolves the socket, creates the abstract datagram peer, applies the deadline, sends the command, and validates the reply. It returns the trimmed native reply, including the leading `ok`. Native `error` replies and invalid replies become Go errors. The file is closed on return.

The package-level `socketSequence atomic.Uint64` makes peer names unique within a process.

### `internal/windows`

```go
type Service struct {
    Compositor compositor.Client
}

func (s Service) ResizeFocused(ctx context.Context, width, height int) error
func (s Service) ResizeFocusedBy(ctx context.Context, deltaWidth, deltaHeight int) error
func (s Service) FloatFocused(ctx context.Context) error
func (s Service) TileFocused(ctx context.Context) error
func (s Service) SwapFocused(ctx context.Context, direction string) error
func (s Service) ResizeStack(ctx context.Context, direction string) error
func (s Service) SwitchWorkspace(ctx context.Context, workspace int) error
func (s Service) MoveFocusedToWorkspace(ctx context.Context, workspace int) error
func (s Service) Status(ctx context.Context) (string, error)
```

`ResizeFocused` validates both dimensions before sending `resize WIDTH HEIGHT`. `ResizeFocusedBy` validates signed deltas and sends `resize-by`. `FloatFocused` sends the `float` toggle, and `TileFocused` sends `tile`. `SwapFocused` validates `next`/`previous` and sends the corresponding swap command. `ResizeStack` validates `increase`/`decrease` and sends the corresponding stack-height command. `SwitchWorkspace` and `MoveFocusedToWorkspace` validate 1–9 and send their corresponding numbered commands. `Status` sends `status` and returns the native reply. All IPC errors are propagated.

### `internal/apps`

```go
type Result struct {
    PID     int    `json:"pid"`
    Command string `json:"command"`
}

type Service struct{}

func (Service) Launch(command string, args []string) (Result, error)
```

`Launch` validates and resolves `command`, starts the executable with literal arguments and `Setsid: true`, starts an asynchronous `Wait`, and returns the PID and resolved path. Lookup and start errors include operation context.

### `internal/sysinfo`

```go
type Snapshot struct {
    Timestamp     time.Time
    Hostname      string
    Platform      string
    CPU           CPU
    Memory        Memory
    LoadAverage   Load
    UptimeSeconds float64
}

type CPU struct {
    UsagePercent float64
    LogicalCores int
}

type Memory struct {
    TotalBytes     uint64
    UsedBytes      uint64
    AvailableBytes uint64
    UsagePercent   float64
}

type Load struct {
    One     float64
    Five    float64
    Fifteen float64
}

type Service struct {
    SampleInterval time.Duration
}

func (s Service) Collect(ctx context.Context) (Snapshot, error)
```

The JSON field names are the names documented for `GET /v1/system`. `SampleInterval <= 0` selects 150 ms. `Collect` reads CPU counters twice, computes utilization, reads the remaining procfs metrics and hostname, and returns a UTC timestamp. It returns early on cancellation or invalid/non-advancing counters.

Private parsers are `readCPU() (idle, total uint64, err error)`, `readMemory() (Memory, error)`, `readLoad() (Load, error)`, and `readUptime() (float64, error)`.

### `internal/power`

```go
type Service struct{}

func (Service) Execute(ctx context.Context, action string) error
```

`Execute` checks the package-level `actions` allowlist, resolves `systemctl`, and runs it under a 15-second context. Successful execution returns nil. Failures include trimmed combined command output when available.

## Concurrency and security

Handlers run concurrently. The concrete services keep no mutable request state; the compositor serializes native commands on its Wayland event loop. Contexts propagate through IPC, CPU sampling, and power execution. Application processes intentionally outlive their HTTP requests.

The API has no authentication and exposes arbitrary executable launch and machine power operations. Keep it bound to localhost unless a separate trusted access-control layer protects it. The compositor socket is user-only, and callers who can reach it can manage windows or terminate GCWM.

## Checks

```sh
cd src/services
gofmt -l .
go test ./...
go vet ./...
go build -o ../../build/gcwm-services ./cmd/gcwm-services
```

`gofmt -l .` should print nothing. Exercise health and system endpoints with `curl`. Compositor endpoints require a running GCWM socket. Do not use the power endpoint for routine verification.
