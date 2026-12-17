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
строкой, имя проекта — второй; имя ограничено 10 символами `A-Za-z0-9_-` (пробелы и
спецсимволы удаляются). `web/_menu.html` добавляет пункт `Programmer client configuration`;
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

## Исправленные дефекты (HIL 2026-12-15, вторая сессия)

- **Успешный `flashed`-отчёт не доходил на сервер** — исправлено. `markInstalled()` теперь
  копирует имя в локальную `String name` до очистки `_config.pendingFlashFile` и использует
  `name` для `lastInstalledFile`, `reportEvent("flashed", ...)` и отладки. HIL: RP2040
  `RP2040-PicoTest-6.bin` — сервер получает `flashed ok=true` с корректным `filename`
  (`POST /api/target-firmwares/report` → 200).
- **Retry-спам при ошибке прошивки** — исправлено:
  - ключ дедупликации отчётов не содержит `prog_date`/`prog_time` и текста ошибки:
    `<pendingFlashFile>|error` (ветка `prog_status=error` и ветка «flash start failed»);
  - добавлен `setErrorOnce()` — повторная установка того же `state=error`/текста не пишет
    в шину/serial; для `prog_status=error` он вызывается только при новой ошибке
    (`key != _lastFlashReportKey`), иначе на каждом тике poll статуса текст ошибки
    перезаписывался и `state=error` спамился в лог (наблюдение 2026-12-17);
  - между попытками прошивки после ошибки выдерживается пауза
    `max(checkIntervalSec, PROGCLIENT_MIN_FLASH_RETRY_MS)` (`_nextFlashAttemptMs`), чтобы
    цель не долбилась в цикле каждые 2–3 с.
  HIL (F103, chip mismatch `STM32F411`/`RtTest2` при `autoFlashRetryMax=0`): за 25 с ровно
  один `flashed ok=false`; при `autoFlashRetry=false` новых отчётов нет,
  `lastError="auto-flash retry disabled"` (без повторов).
- **Повторное скачивание уже прошитого файла не прошивало его** — исправлено в
  `module_program` (`filelist_AddEntry()` сбрасывает `prog_status`/`prog_date`/`prog_time`/
  `prog_error*`/`prog_speed` при повторной регистрации файла). HIL (RP2040): после смены
  пары chip/project v6 скачан заново и прошит реально — `prog_date` 21:54:07 → 22:14:56,
  `prog_time=6205` мс, `prog_speed=2.32` КБ/с, `prog_status=ok`.
- **HEX + Task watchdog (F103):** исправлено в `module_program` (`submodule_swd`):
  HEX-ветка `flashStep()` переведена на кооперативный постраничный парсер
  (`stm32_hex_flush_chunk()`), main loop/HTTP не блокируются, `esp_task_wdt_reset()`
  на страницу. HIL F103 `STM32F103C8-F103Test-1.hex` (104 392 Б / 37 084 Б бинарь):
  100%, 40 с, 0.93 КБ/с, `prog_status=ok`, HTTP-прогресс отвечает.

HIL 2026-12-15 (вечер, F103 после починки SWD): смена пары `STM32F103C8/F103Test` →
`F103Tmp` → возврат, затем `/progclient/check` — файл `STM32F103C8-F103Test-3.bin`
скачан заново (событие `downloaded`), прошит за 39.8 с (`prog_status=ok`,
`prog_time=39777`), на сервер дошёл `flashed ok=true` с корректным `filename`
(дефект 1), `prog_date` обновился (повторное скачивание/перепрошивка), `state=idle`,
`lastInstalledVersion=3`. Промежуточная проверка скрипта «пары»: после возврата пары
старый `state=error` (`manifest HTTP -1`) сам не сбрасывается до очередного
`checkIntervalSec`/`/progclient/check` — для немедленной проверки вызывать
`/progclient/check`.
Проверка периодического цикла **без** ручного `/progclient/check` (F103, `checkIntervalSec=60`):
после смены пары и возврата очередная проверка сработала через 58 с, далее
`downloading` → `flashing` → `idle` за 100.7 с; `downloaded` и `flashed ok=true` дошли,
`prog_date` обновился (`prog_time=39623` мс), `lastInstalledVersion=lastDownloadedVersion=3`.

HIL 2026-12-15 (вечер, ATmega328P, ESP32 `0.010.20261215_2339.0143`, DHCP
`192.168.88.113`): `/prog/flash` `Atmega328P-TestOlolo-5.bin` — 100%, 3.5 с,
`prog_status=ok`; периодический autoFlash (без ручного check, `checkIntervalSec=60`)
дважды подряд: check через 52/43 с, download → flash → `idle` за 58.5/49.3 с,
`downloaded` и `flashed ok=true` с `filename=Atmega328P-TestOlolo-5.bin` дошли
(`report flashed ... HTTP 200`), `lastInstalledVersion=5`, `prog_time=3597/3562` мс.
Один промежуточный цикл дал транзиентную `Chip offline - unable to read signature`
(повторный запуск прошёл; retry-политика `autoFlashRetryMax=1` отработала как ожидается);
дефект не локализован и отложен на следующую сессию (наблюдение/план — Desktop-файл).
HEX на ATmega328P (2026-12-15, продолжение): `Atmega328P-TestOlolo-4.hex` загружен в FS
через `POST /fs/upload` и прошит ручным `/prog/flash` — 100%, 4.3 с, `prog_status=ok`,
`prog_time=4059` мс; бинарный эквивалент совпадает с v5 `.bin` по MD5; стенд возвращён
на `Atmega328P-TestOlolo-5.bin` (`prog_status=ok`, 3516 мс, `is_last_success=true`).
HEX на STM32F411 (2026-12-15, продолжение): `STM32F411-F411Test-1.hex` (56 459 Б)
загружен в FS через `POST /fs/upload` и прошит ручным `/prog/flash` — 100%, 35.9 с,
0.57 КБ/с, `prog_status=ok`, `prog_time=35891` мс, `post-reset DHCSR=0x03010000`;
бинарный эквивалент совпадает с v2 `.bin` по MD5 (`e479736b...`, 20 040 Б), стенд
в `state=idle`, `lastInstalledVersion=2`.

HIL 2026-12-15: полный цикл (манифест → download → MD5 → flash → локальные статусы/FS)
пройден на ATmega328P, STM32F103C8, RP2040 и STM32F411; на RP2040 проверены periodic-check
(20 с), auto_ingest и `keepVersions=1`; на ATmega328P — `checkOnBoot`, `keepVersions=2→1`,
`auto_ingest` hex/bin. Детали и будущие исправления — Desktop `avr-fota - что осталось.md`.

HIL 2026-12-17 (STM32F411, `192.168.88.114`, env `esp32-swd-progclient`): deadlock при
прошивке через `progclient` при открытой странице (опрос `/progclient/status`) — причина в
`module_program` (`flashStep` под `systemLock` переполнял очередь AsyncTCP), исправлено там
(см. `../module_program/AGENTS.md`, HIL 2026-12-17). После фикса два autoFlash-цикла подряд
(v8/v9, `.bin` 20 372 Б): `downloaded` → `flashing` → `idle`, `prog_status=ok`, ~36.5 с,
`flashed ok=true`, `installed`, без `task_wdt`.
