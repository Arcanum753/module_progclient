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

## Глобальный `busy`

- Перед `performCheck()` клиент берёт аренду `progclient` (90 с); при чужой занятости
  заявка (`_checkRequested`/`_nextCheckMs`) не теряется, повтор — раз в ~1 с.
- `downloadTarget()` продлевает аренду; перед автопрошивкой выполняется
  `busyTransfer("progclient", "prog", 60 с)`.
- Отчёты хост-серверу идут через мини-очередь `_reports[]` + `serviceReports()`; ключ
  `_lastFlashReportKey` фиксируется только после успешной отправки (2xx), чтобы не терять
  отчёт при занятости/ошибке сети.
- `/progclient/check` при занятости — `409 Busy: <owner>`; bus-функция `progclient.check`
  возвращает `BUS_ERR_BUSY`.

## Режим ядра (`core_state`)

- `progclient` сам режим не берёт: `startFlashByFilename()` (`Class_ProgBase`) после
  `busyTransfer("progclient","prog")` запрашивает `requestMode(CORE_MODE_PROG, 80, "prog")`;
  при отказе освобождает busy и возвращает `ERR_BUSY` (ошибка с текстом `Mode busy: ...`).
- Во время прошивки шаги (`flashStep` субмодуля) проверяют `busyRenew("prog")` и
  `isModeOwner("prog")`; при потере режима/аренды — `abortFlash()` и завершение с ошибкой.
- Освобождение mode+busy — `Class_ProgBase::_releaseProgBusy()` в `onFlashComplete()`
  (успех/ошибка) и при ошибке старта; при отказе режима/занятости заявка не теряется и
  `state` не залипает в `flashing`.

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
