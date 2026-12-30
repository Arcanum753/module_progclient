# module_progclient

Опциональный клиент синхронизации прошивок целевого МК с `otasyncer-server` для [EspModular-Core](https://github.com/Arcanum753/EspModular-Core) (только ESP32).
/ Optional target MCU firmware synchronization and flashing client for `otasyncer-server` and EspModular-Core (ESP32 only).

## Features

- Fetches `/prog-manifest.json` for a `chip/project` pair, downloads `.hex`/`.bin`, verifies MD5 and reports `downloaded`/`flashed` events to the hosting server.
- Flashes the connected second MCU through `module_program` (`Class_ProgBase` submodule: ISP, SWD or RPICO), including busy/mode coordination.
- Configurable periodic checks, check on boot/Wi-Fi connect, auto-flash, retries and retention of managed versions.
- Works with `/project.html` (shared with `module_program`) to select chip/project.
- Platforms: ESP32 only.
- Environment examples: `esp32-isp-progclient`, `esp32-swd-progclient`, `esp32-rpico-progclient`.
- Dependencies: `module_program` (exactly one `PROGTYPE_*`), `module_uart2tcp`, `module_udp`, `module_otaclient` in the env build.

## Resources (`core_state`)

Namespace `progclient`:

| Resource | Type | Description |
|---|---|---|
| `progclient.enabled` | BOOL | Auto-sync enabled (state + write function) |
| `progclient.server_address` | STR | Hosting server address |
| `progclient.server_port` | I32 | Hosting server port |
| `progclient.check_interval` | I32 | Periodic check interval, s (`0` = off) |
| `progclient.check_on_boot` | BOOL | Check on Wi-Fi connect |
| `progclient.auto_flash` | BOOL | Flash after download |
| `progclient.auto_flash_retry` | BOOL | Retry failed auto-flash |
| `progclient.auto_flash_retry_max` | I32 | Max consecutive retries (`0` = unlimited) |
| `progclient.keep_versions` | I32 | Managed versions to keep (1..10) |
| `progclient.last_installed_version` | STR, ro | Version successfully flashed into target |
| `progclient.pending_flash_file` | STR, ro | Downloaded file waiting for flash |
| `progclient.state` | STR, ro | Client state |
| `progclient.last_error` | STR, ro | Last client error |

Functions: `progclient.save` (`->`), `progclient.check` (`->`) plus write functions for the writable states above.

## Configuration

`/config_progclient.json`:

| Field | Description |
|---|---|
| `enabled` | Enable auto-sync |
| `serverAddress` | Hosting server address |
| `serverPort` | Hosting server port (default `8080`) |
| `checkIntervalSec` | Check interval, seconds (`0` = off) |
| `checkOnBoot` | Check after Wi-Fi connect |
| `autoFlash` | Flash downloaded firmware automatically |
| `autoFlashRetry` | Retry failed auto-flash |
| `autoFlashRetryMax` | Maximum consecutive retries (`0` = unlimited) |
| `keepVersions` | Number of managed versions to keep (1..10) |

Runtime/state fields stored in the same file: `lastInstalledVersion`, `lastInstalledFile`, `lastDownloadedVersion`, `lastDownloadedFile`, `pendingFlashFile`, `retryCount`, `stateChip`, `stateProject`, `managedFiles[]`.

The `chip/project` pair is read from `/config_prog.json` (`project`, `chip_name`), owned by `module_prog`.

## Web & Terminal

Web page: `project.html` (Programmer client), menu item in `web/_menu.html`.

HTTP endpoints:

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/project.html` | Programmer client page (shared with program) |
| GET | `/progclient/info` | CVT: settings and status |
| POST | `/progclient/save` | Apply and save config |
| GET | `/progclient/status` | JSON: state, error, versions, download percent |
| POST/GET | `/progclient/check` | Request an immediate check |
| GET | `/progclient/ver` | Module version |
| GET | `/project/info`, `/project/chips`, `/project/chipinfo` | Project/chip data |
| POST | `/project/save` | Save project/chip selection |

Terminal: no dedicated commands.

## Installation

1. Clone this repository into `src/module_progclient`, along with `module_program`, `module_uart2tcp`, `module_udp` and `module_otaclient` (or run `python python/fetch_modules.py --env esp32-isp-progclient`).
2. Add the corresponding `+<.../>` entries to the target env `src_filter` (see `module_progclient.ini` for the `esp32-*-progclient` envs).
3. Add `src/module_progclient/module_progclient.ini` and the `.ini` files of the required dependencies to `extra_configs` in `platformio.ini`.
4. Build the env; the module is registered via `[registry]`.

```bash
pio run -e esp32-isp-progclient
pio run -e esp32-swd-progclient
pio run -e esp32-rpico-progclient
```

See [`AGENTS.md`](AGENTS.md) for architecture, report protocol and busy/mode rules.

## License / Лицензия

[MIT License](LICENSE) — распространяется в виде **«как есть» (as-is)** без гарантий и ответственности автора. При использовании в производных проектах приветствуется ссылка на репозиторий и автора: **Фарсиев Ш. А. (псевдоним — Самуил Германович Арканум, [Arcanum753](https://github.com/Arcanum753))**.
