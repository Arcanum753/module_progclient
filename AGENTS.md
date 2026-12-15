# module_progclient — автосинхронизация прошивок целевого МК

> **Опциональный модуль.** Только ESP32. Подключается через `src_filter`;
> define-флаг `MODULE_PROGCLIENT` генерируется в `src/modules_defines.h`.

Клиент хостинга `otasyncer-server`: получает `/prog-manifest.json` для пары
`chip/project`, скачивает `.hex/.bin`, проверяет MD5 и по настройке прошивает
подключённый второй МК через `Class_ProgBase`-субмодуль (ISP/SWD/RPICO).

- **Папка:** `src/module_progclient/`
- **Класс/объект:** `Class_ModuleProgClient`, `progClient`
- **Registry:** `object=progClient`, `define=MODULE_PROGCLIENT`, `namespace=progclient`,
  `web=1`, `loop=1`, `res=1`
- **Env:** `esp32-isp-progclient`, `esp32-swd-progclient`, `esp32-rpico-progclient`
  (каждый включает `module_prog` + субмодуль + `module_uart2tcp` + `module_udp` + `module_otaclient`)
- **Зависит от:** `module_program` (ровно один `PROGTYPE_*`), `core_web`, `core_sys`,
  `core_json`, `core_state`, `core_wifi`, `module_uart2tcp`, `module_udp`, `module_otaclient` (в составе env)

## Архитектура

`progClient` **не наследуется** от `Class_ProgBase`: хранит `Class_ProgBase* _prog` и
работает только через публичный интерфейс (`getProgConfig`, `registerDownloadedFile`,
`startFlashByFilename`, `isFlashBusy`, `isProgRunning`). Субмодули реализуют
`flashByPath()`; запуск из веб-обработчика и из клиента идёт через
`startFlashByFilename()`.

Длительные HTTP/FS-операции выполняются в `core_loop_net` (вне `systemLock`), поэтому
`python/module_registry_gen.py` специально переносит `progClient.loop()` туда.

## Конфиг `/config_progclient.json`

`enabled`, `serverAddress`, `serverPort`, `checkIntervalSec`, `checkOnBoot`, `autoFlash`,
`autoFlashRetry`, `autoFlashRetryMax`, `keepVersions`, `lastInstalledVersion`,
`lastInstalledFile`, `lastDownloadedVersion`, `lastDownloadedFile`, `pendingFlashFile`,
`retryCount`, `stateChip`, `stateProject`, `managedFiles[]`.

Пара `chip/project` берётся из `/config_prog.json` (`Class_ProgBase`). При смене пары
состояние синхронизации сбрасывается.

`lastInstalledVersion` фиксируется **только** после `prog_status=ok` для скачанного
файла; `lastDownloadedVersion` позволяет не качать тот же файл повторно до прошивки.
Скачанные клиентом файлы ведутся в `managedFiles`; после успешной прошивки остаются
`keepVersions` самых свежих (1..10).

`checkIntervalSec` внутри остаётся в секундах, но на странице `/project.html` период
задаётся двумя select'ами: часы `0..12` и минуты `0..59` (`0h 0m = off`,
максимум `12h 59m`). При сохранении в `checkIntervalSec` пишется `h*3600 + m*60`.

## Отчёты на сервер хостинга

Клиент отправляет события в `POST /api/target-firmwares/report`:

- `downloaded` — после успешной загрузки файла и проверки MD5;
- `flashed` — после успешной прошивки (`prog_status=ok`) или ошибки
  (`ok=false`, текст из `prog_error`/`getFlashError()`).

Payload: `event`, `mac`, `deviceName`, `deviceSerial`, `chip`, `project`, `version`,
`filename`, `ok`, `error`. Ошибки отправки не меняют состояние клиента и только
логируются через `DEBUGPROGCLIENT`; повтор одинакового состояния ошибки
(файл + статус + `prog_date`/`prog_time` + текст) не отправляется.

## Веб-интерфейс

| Метод | URL | Назначение |
|---|---|---|
| GET | `/project.html` | Programmer client (расширенная страница проекта, статически) |
| GET | `/progclient/info` | CVT: настройки и статус |
| POST | `/progclient/save` | применить и сохранить конфиг |
| GET | `/progclient/status` | JSON: state, ошибка, версии, `downloadPercent` |
| POST/GET | `/progclient/check` | запросить проверку |
| GET | `/progclient/ver` | версия модуля |

Страница `web/project.html` («Programmer client») содержит выбор чипа и проекта
(`/project/info`, `/project/save`, `/project/chips`, `/project/chipinfo`) и секцию
Firmware Hosting / Auto-Sync с прогресс-баром скачивания. Поля проекта: чип первой
строкой, имя проекта — второй; имя ограничено 10 символами `A-Za-z0-9` (спецсимволы
удаляются). `web/_menu.html` добавляет пункт `Programmer client configuration`;
без модуля страницы и пункта нет.

## Ресурсы шины (namespace `progclient`)

Состояния и dual-функции: `enabled`, `server_address`, `server_port`, `check_interval`,
`check_on_boot`, `auto_flash`, `auto_flash_retry`, `auto_flash_retry_max`,
`keep_versions`; read-only: `last_installed_version`, `pending_flash_file`, `state`,
`last_error`. Функции `progclient.save` и `progclient.check`. Запись через шину меняет
только RAM; сохранение — веб-Save или `progclient.save`.

## Сборка

`module_progclient.ini` определяет три env: `esp32-isp-progclient`, `esp32-swd-progclient`,
`esp32-rpico-progclient`; каждый включает `module_program/module_prog`, ровно один
субмодуль (`submodule_isp`/`submodule_swd`/`submodule_rpico`), а также `module_uart2tcp`,
`module_udp`, `module_otaclient`. `module_progclient.ini` добавлен в
`platformio.ini:extra_configs`. Сборки выполнять последовательно (общие
`modules_registry.cpp`/`version.h`).

`/project.html` отдаётся статически; маршрут `/project` не регистрируется, иначе
AsyncWebServer (prefix-match) перехватил бы `/project/info`, `/project/save` и
`/project/chips`.

## Известные дефекты (HIL 2026-12-15)

- **Успешный `flashed`-отчёт не доходит на сервер:** `markInstalled(const String& filename)`
  получает ссылку на `_config.pendingFlashFile`, который обнуляется до
  `reportEvent("flashed", filename, ...)`; уходит пустой `filename`, сервер отвечает 400.
  `downloaded` и ошибочный `flashed` уходят нормально. Исправить: копировать имя локально
  (или отправлять отчёт до очистки `pendingFlashFile`/`cleanupManagedFiles`).
- **Retry-спам при ошибке прошивки:** при `autoFlashRetry=true`, `autoFlashRetryMax=0`
  ключ дедупликации включает `prog_date`/`prog_time`, меняющиеся каждую попытку, поэтому
  `flashed ok=false` отправляется на каждую попытку (~каждые 2–3 с) и забивает лог карточки
  (лимит 200). При `autoFlashRetry=false` после ошибки `servicePendingFlash()` каждый тик
  выставляет `state=error "auto-flash retry disabled"` и спамит в serial/шину. Исправить:
  дедупликация без времени, ограничение частоты/попыток, однократная установка ошибки.
- **HEX + Task watchdog (F103):** см. `module_program/AGENTS.md` — HEX-поток не сбрасывает
  WDT; для F103 предпочтителен `.bin`.

HIL 2026-12-15: полный цикл (манифест → download → MD5 → flash → локальные статусы/FS)
пройден на ATmega328P, STM32F103C8, RP2040 и STM32F411; на RP2040 проверены periodic-check
(20 с), auto_ingest и `keepVersions=1`; на ATmega328P — `checkOnBoot`, `keepVersions=2→1`,
`auto_ingest` hex/bin. Детали и будущие исправления — Desktop `avr-fota - что осталось.md`.
