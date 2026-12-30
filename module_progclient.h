// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Samuil Germanovich Arkanum (https://t.me/Arcanum7)
#ifndef _MODULE_PROGCLIENT_H
#define _MODULE_PROGCLIENT_H

#include "main.h"
#include "mod_context.h"
#include "core_web/FSWebServerLib.h"
#include "module_program/module_prog/module_prog.h"
#include "module_progclient_types.h"

#include <vector>

#if defined(DEBUG_PROGCLIENT)
#define DEBUGPROGCLIENT(...) DBG_MOD("[M_PROGCLIENT] ", __VA_ARGS__)
#endif
#if !defined(DEBUG_PROGCLIENT)
#define DEBUGPROGCLIENT(...)
#endif

struct BusValue;

class Class_ModuleProgClient {
public:
    void begin(ModContext& ctx);
    void web_Init();
    void loop();
    void register_resources();

    // Вызывается из core_wifi при получении IP.
    void onWiFiConnect();

    // Запросить проверку (веб-кнопка Check now / bus-функция check).
    void requestCheck();

    // Явное сохранение конфига (веб Save / bus-функция save).
    bool saveConfigNow();

    // Публикация текущих значений на resource-bus.
    void publishState();

private:
    void defaultConfig();
    bool loadConfig();
    bool saveConfig();
    void setState(ProgClientState state, const String& error = "");
    void setErrorOnce(const String& error);
    const char* stateName() const;

    void updatePairState();
    void scheduleNextCheck();
    bool performCheck();
    bool downloadTarget(const String& filename, uint32_t size, const String& md5);
    void servicePendingFlash();
    bool readProgStatusInfo(const String& filename, String& status, String& error,
                            String& progDate, String& progTime) const;
    void markInstalled(const String& filename);
    void cleanupManagedFiles(uint8_t keep);
    void reportEvent(const String& event, const String& filename,
                     const String& version, bool ok, const String& error = "",
                     const String& dedupKey = "");
    void serviceReports();

    String versionFromFilename(const String& filename) const;
    bool filenameBelongsToPair(const String& filename) const;

    // Веб-обработчики.
    void handleInfo(AsyncWebServerRequest* request);
    void handleSave(AsyncWebServerRequest* request);
    void handleStatus(AsyncWebServerRequest* request);
    void handleCheck(AsyncWebServerRequest* request);
    void html_ver_get(AsyncWebServerRequest* request);

    String getVersionStr();
    String getGeneratedTime();
    String getCommitDateStr();

    // Bus-функции записи (static — BusCb без захвата; user = this).
    static int s_busEnabled(void*, int, const BusValue*, BusValue&);
    static int s_busServerAddress(void*, int, const BusValue*, BusValue&);
    static int s_busServerPort(void*, int, const BusValue*, BusValue&);
    static int s_busCheckInterval(void*, int, const BusValue*, BusValue&);
    static int s_busCheckOnBoot(void*, int, const BusValue*, BusValue&);
    static int s_busAutoFlash(void*, int, const BusValue*, BusValue&);
    static int s_busAutoFlashRetry(void*, int, const BusValue*, BusValue&);
    static int s_busAutoFlashRetryMax(void*, int, const BusValue*, BusValue&);
    static int s_busKeepVersions(void*, int, const BusValue*, BusValue&);
    static int s_busSave(void*, int, const BusValue*, BusValue&);
    static int s_busCheck(void*, int, const BusValue*, BusValue&);

    fs::LittleFSFS* _fs = nullptr;
    Class_ProgBase* _prog = nullptr;
    strProgClientConfig _config;

    std::vector<String> _managedFiles;

    ProgClientState _state = PROGCLIENT_IDLE;
    String _lastError;
    String _lastFlashReportKey;
    bool _checkRequested = false;
    bool _flashStarted = false;
    uint8_t _downloadPercent = 0;
    uint32_t _downloadBytes = 0;
    uint32_t _downloadSize = 0;
    uint32_t _nextCheckMs = 0;
    uint32_t _nextFlashAttemptMs = 0;
    uint32_t _nextStatusPollMs = 0;
    uint32_t _lastCheckMs = 0;
    uint32_t _nextBusyRetryMs = 0;
    uint32_t _nextReportRetryMs = 0;

    struct PendingReport {
        String event;
        String filename;
        String version;
        String error;
        String dedupKey;
        bool   ok = true;
    };
    PendingReport _reports[PROGCLIENT_MAX_PENDING_REPORTS];
    uint8_t _reportCount = 0;
};

extern Class_ModuleProgClient progClient;

#endif // _MODULE_PROGCLIENT_H
