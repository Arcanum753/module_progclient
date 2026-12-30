// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Samuil Germanovich Arkanum (https://t.me/Arcanum7)
#ifndef _MODULE_PROGCLIENT_TYPES_h
#define _MODULE_PROGCLIENT_TYPES_h

// ============================================================
// module_progclient_types.h — типы и константы клиента хостинга
// прошивок целевых МК (ESP32).
// ============================================================

#include <Arduino.h>
#include <stdint.h>

#define CONFIG_FILE_PROGCLIENT        "/config_progclient.json"
#define PROGCLIENT_HTML               "/project.html"
#define PROGCLIENT_MANIFEST_PATH      "/prog-manifest.json"
#define PROGCLIENT_REPORT_PATH        "/api/target-firmwares/report"
#define PROGCLIENT_DOWNLOAD_TMP       "/dl.tmp"

#define PROGCLIENT_DEFAULT_PORT       8080
#define PROGCLIENT_DEFAULT_INTERVAL   60
#define PROGCLIENT_DEFAULT_KEEP       1
#define PROGCLIENT_MAX_KEEP           10
#define PROGCLIENT_MAX_MANAGED        10
#define PROGCLIENT_CHUNK_SIZE         1024
#define PROGCLIENT_MANIFEST_MAX       4096
#define PROGCLIENT_MIN_FLASH_RETRY_MS 5000

// Глобальный флаг занятости: владелец, аренда и троттлинг повтора при занятости.
#define PROGCLIENT_BUSY_OWNER       "progclient"
#define PROGCLIENT_BUSY_LEASE_MS    90000UL
#define PROGCLIENT_BUSY_RETRY_MS    1000UL
#define PROGCLIENT_MAX_PENDING_REPORTS 4

enum ProgClientState : uint8_t {
    PROGCLIENT_IDLE = 0,
    PROGCLIENT_CHECKING,
    PROGCLIENT_DOWNLOADING,
    PROGCLIENT_FLASHING,
    PROGCLIENT_ERROR
};

struct strProgClientConfig {
    bool     enabled;
    String   serverAddress;
    uint16_t serverPort;
    uint32_t checkIntervalSec;
    bool     checkOnBoot;
    bool     autoFlash;
    bool     autoFlashRetry;
    uint8_t  autoFlashRetryMax;
    uint8_t  keepVersions;
    String   lastInstalledVersion;
    String   lastInstalledFile;
    String   lastDownloadedVersion;
    String   lastDownloadedFile;
    String   pendingFlashFile;
    uint8_t  retryCount;
    String   stateChip;
    String   stateProject;
};

#endif // _MODULE_PROGCLIENT_TYPES_h
