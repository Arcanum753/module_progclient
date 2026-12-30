// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Samuil Germanovich Arkanum (https://t.me/Arcanum7)
#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_rom_md5.h>
#include <esp_task_wdt.h>
#include <algorithm>
#include <utility>
#include <vector>

#include "core_json/core_json.h"
#include "core_sys/core_sys.h"
#include "module_progclient/module_progclient.h"
#include "common/common.h"

// ============================================================
// Разбор версий (числовая точечная схема)
// ============================================================
static std::vector<int> progclientParseVersion(const String& value) {
    std::vector<int> parts;
    String current = "";
    for (size_t i = 0; i <= value.length(); i++) {
        char c = (i < value.length()) ? value[i] : '.';
        if (c == '.') {
            if (current.length() == 0) { parts.clear(); return parts; }
            parts.push_back(current.toInt());
            current = "";
        } else if (c >= '0' && c <= '9') {
            current += c;
        } else {
            parts.clear();
            return parts;
        }
    }
    return parts;
}

static int progclientCompareVersion(const String& a, const String& b) {
    std::vector<int> va = progclientParseVersion(a);
    std::vector<int> vb = progclientParseVersion(b);
    if (va.empty() || vb.empty()) { return 0; }
    size_t n = va.size() > vb.size() ? va.size() : vb.size();
    for (size_t i = 0; i < n; i++) {
        int x = (i < va.size()) ? va[i] : 0;
        int y = (i < vb.size()) ? vb[i] : 0;
        if (x < y) { return -1; }
        if (x > y) { return 1; }
    }
    return 0;
}

const char* Class_ModuleProgClient::stateName() const {
    switch (_state) {
        case PROGCLIENT_CHECKING:   return "checking";
        case PROGCLIENT_DOWNLOADING:return "downloading";
        case PROGCLIENT_FLASHING:   return "flashing";
        case PROGCLIENT_ERROR:      return "error";
        case PROGCLIENT_IDLE:
        default:                    return "idle";
    }
}

void Class_ModuleProgClient::setState(ProgClientState state, const String& error) {
    _state = state;
    if (error.length() > 0) {
        _lastError = error;
    }
    if (state != PROGCLIENT_ERROR && error.length() == 0) {
        // При переходе в рабочее состояние старую ошибку не тащим.
        _lastError = "";
    }
    publishState();
    DEBUGPROGCLIENT("state=%s error=%s\r\n", stateName(), _lastError.c_str());
}

// Ошибка выставляется один раз: servicePendingFlash() вызывается каждый тик,
// и повторная установка того же состояния забивала serial/шину.
void Class_ModuleProgClient::setErrorOnce(const String& error) {
    if (_state == PROGCLIENT_ERROR && _lastError == error) { return; }
    setState(PROGCLIENT_ERROR, error);
}

// ============================================================
// Пара (chip, project) из программатора
// ============================================================
void Class_ModuleProgClient::updatePairState() {
    if (!_prog) { return; }
    CfgFile_ProgBase_t cfg = _prog->getProgConfig();
    String chip = cfg.chip_name;
    String project = cfg.project_name;
    if (chip.length() == 0 || project.length() == 0) {
        return;
    }
    bool changed = (chip != _config.stateChip) || (project != _config.stateProject);
    if (!changed) { return; }

    bool hadState = (_config.stateChip.length() > 0 || _config.stateProject.length() > 0 ||
                     _config.lastInstalledVersion.length() > 0 ||
                     _config.lastDownloadedVersion.length() > 0);
    _config.stateChip = chip;
    _config.stateProject = project;
    if (hadState) {
        _config.lastInstalledVersion = "";
        _config.lastInstalledFile = "";
        _config.lastDownloadedVersion = "";
        _config.lastDownloadedFile = "";
        _config.pendingFlashFile = "";
        _config.retryCount = 0;
        _managedFiles.clear();
        _lastFlashReportKey = "";
        _reportCount = 0;
    }
    saveConfig();
    publishState();
    DEBUGPROGCLIENT("pair changed: %s/%s\r\n", chip.c_str(), project.c_str());
}

// ============================================================
// Планирование и главный цикл
// ============================================================
void Class_ModuleProgClient::scheduleNextCheck() {
    _lastCheckMs = millis();
    if (_config.checkIntervalSec > 0) {
        _nextCheckMs = millis() + _config.checkIntervalSec * 1000UL;
    } else {
        _nextCheckMs = 0;
    }
}

void Class_ModuleProgClient::onWiFiConnect() {
    if (_config.enabled && _config.checkOnBoot) {
        _checkRequested = true;
        _nextCheckMs = millis();
    }
}

void Class_ModuleProgClient::loop() {
    if (!_fs) { return; }
    updatePairState();

    // Отложенные отчёты отправляем под арендой progclient, не блокируя
    // начало/завершение других операций (при чужой занятости ждём освобождения).
    serviceReports();

    if (_config.pendingFlashFile.length() > 0) {
        servicePendingFlash();
    }

    if (!_config.enabled) { return; }
    if (!_prog) {
        if (_state != PROGCLIENT_ERROR) {
            setState(PROGCLIENT_ERROR, "programmer module is not available");
        }
        return;
    }
    if (WiFi.status() != WL_CONNECTED) { return; }

    if (_prog->isProgRunning() || _prog->isFlashBusy()) {
        if (_state != PROGCLIENT_FLASHING) { setState(PROGCLIENT_FLASHING); }
        return;
    }

    uint32_t now = millis();
    bool due = (_config.checkIntervalSec > 0 && (int32_t)(now - _nextCheckMs) >= 0);
    if (!_checkRequested && !due) { return; }

    // В ручном режиме не затираем ещё не прошитый файл новой версией.
    if (_config.pendingFlashFile.length() > 0 && !_config.autoFlash) { return; }

    if ((int32_t)(now - _nextBusyRetryMs) < 0) { return; }
    if (!core_state.busyAcquire(PROGCLIENT_BUSY_OWNER, PROGCLIENT_BUSY_LEASE_MS)) {
        // Заявка не теряется, период не сдвигается: повторим через ~1 с.
        _nextBusyRetryMs = now + PROGCLIENT_BUSY_RETRY_MS;
        DEBUGPROGCLIENT("check deferred: %s\r\n", core_state.busyErrorText().c_str());
        return;
    }

    _checkRequested = false;
    performCheck();
    core_state.busyRelease(PROGCLIENT_BUSY_OWNER);
}

// ============================================================
// Манифест
// ============================================================
bool Class_ModuleProgClient::performCheck() {
    setState(PROGCLIENT_CHECKING);
    _downloadPercent = 0;
    _downloadBytes = 0;
    _downloadSize = 0;

    if (WiFi.status() != WL_CONNECTED) {
        setState(PROGCLIENT_ERROR, "WiFi not connected");
        scheduleNextCheck();
        return false;
    }
    if (_config.serverAddress.length() == 0) {
        setState(PROGCLIENT_ERROR, "server address is empty");
        scheduleNextCheck();
        return false;
    }

    updatePairState();
    if (_config.stateChip.length() == 0 || _config.stateProject.length() == 0) {
        setState(PROGCLIENT_ERROR, "chip/project not configured");
        scheduleNextCheck();
        return false;
    }

    String url = "http://" + _config.serverAddress + ":" + String(_config.serverPort) +
                 PROGCLIENT_MANIFEST_PATH +
                 "?chip=" + _config.stateChip +
                 "&project=" + _config.stateProject +
                 "&ver=" + _config.lastInstalledVersion +
                 "&mac=" + WiFi.macAddress();
    DEBUGPROGCLIENT("manifest: %s\r\n", url.c_str());

    core_state.busyRenew(PROGCLIENT_BUSY_OWNER);
    WiFiClient client;
    HTTPClient http;
    http.setTimeout(10000);
    if (!http.begin(client, url)) {
        setState(PROGCLIENT_ERROR, "http.begin failed");
        scheduleNextCheck();
        return false;
    }
    int code = http.GET();
    if (code != 200) {
        http.end();
        setState(PROGCLIENT_ERROR, "manifest HTTP " + String(code));
        scheduleNextCheck();
        return false;
    }
    String payload = http.getString();
    http.end();
    core_state.busyRenew(PROGCLIENT_BUSY_OWNER);
    if (payload.length() == 0 || payload.length() > PROGCLIENT_MANIFEST_MAX) {
        setState(PROGCLIENT_ERROR, "manifest size invalid");
        scheduleNextCheck();
        return false;
    }

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, payload);
    if (err) {
        setState(PROGCLIENT_ERROR, "manifest JSON error");
        scheduleNextCheck();
        return false;
    }

    bool hasFile = doc["has_file"] | false;
    if (!hasFile) {
        setState(PROGCLIENT_IDLE);
        scheduleNextCheck();
        DEBUGPROGCLIENT("no file for %s/%s\r\n", _config.stateChip.c_str(), _config.stateProject.c_str());
        return false;
    }

    String filename = doc["filename"].as<String>();
    String version = doc["version"].as<String>();
    String md5 = doc["md5"].as<String>();
    String relUrl = doc["url"].as<String>();
    uint32_t size = doc["size"] | 0;
    if (size == 0) { size = doc["size"].as<uint32_t>(); }

    if (filename.length() == 0 || filename.length() > MAX_FILENAME_LEN ||
        filename.indexOf('/') >= 0 || filename.indexOf('\\') >= 0 ||
        filename.indexOf("..") >= 0 || md5.length() != 32 || version.length() == 0) {
        setState(PROGCLIENT_ERROR, "manifest fields invalid");
        scheduleNextCheck();
        return false;
    }
    String lower = filename;
    lower.toLowerCase();
    if (!lower.endsWith(".hex") && !lower.endsWith(".bin")) {
        setState(PROGCLIENT_ERROR, "unsupported file extension");
        scheduleNextCheck();
        return false;
    }
    if (size == 0) {
        setState(PROGCLIENT_ERROR, "file size is zero");
        scheduleNextCheck();
        return false;
    }
    if (relUrl.length() == 0) {
        relUrl = "/firmware/" + filename;
    }

    // Тот же файл уже скачан: повторно не качаем.
    if (filename == _config.lastDownloadedFile &&
        version == _config.lastDownloadedVersion &&
        _fs->exists("/" + filename)) {
        _config.pendingFlashFile = filename;
        saveConfig();
        if (_config.autoFlash) {
            _nextFlashAttemptMs = millis();
            setState(PROGCLIENT_FLASHING);
        } else {
            setState(PROGCLIENT_IDLE);
        }
        scheduleNextCheck();
        return true;
    }

    setState(PROGCLIENT_DOWNLOADING);
    if (!downloadTarget(filename, size, md5)) {
        scheduleNextCheck();
        return false;
    }

    _config.lastDownloadedVersion = version;
    _config.lastDownloadedFile = filename;
    _config.pendingFlashFile = filename;
    _config.retryCount = 0;
    if (std::find(_managedFiles.begin(), _managedFiles.end(), filename) == _managedFiles.end()) {
        _managedFiles.push_back(filename);
        while (_managedFiles.size() > PROGCLIENT_MAX_MANAGED) {
            _managedFiles.erase(_managedFiles.begin());
        }
    }
    saveConfig();
    reportEvent("downloaded", filename, version, true);

    if (_config.autoFlash) {
        _nextFlashAttemptMs = millis();
        setState(PROGCLIENT_FLASHING);
    } else {
        setState(PROGCLIENT_IDLE);
    }
    scheduleNextCheck();
    return true;
}

// ============================================================
// Скачивание и MD5
// ============================================================
bool Class_ModuleProgClient::downloadTarget(const String& filename, uint32_t size, const String& expectedMd5) {
    if (!_fs || !_prog) { return false; }
    core_state.busyRenew(PROGCLIENT_BUSY_OWNER);

    size_t total = _fs->totalBytes();
    size_t used = _fs->usedBytes();
    size_t freeBytes = (total > used) ? (total - used) : 0;
    if (freeBytes < (size_t)size + 4096) {
        setState(PROGCLIENT_ERROR, "not enough free space");
        return false;
    }

    String fullUrl = "http://" + _config.serverAddress + ":" + String(_config.serverPort) +
                     "/firmware/" + filename;
    DEBUGPROGCLIENT("download: %s (%u bytes)\r\n", fullUrl.c_str(), size);

    WiFiClient client;
    HTTPClient http;
    http.setTimeout(30000);
    if (!http.begin(client, fullUrl)) {
        setState(PROGCLIENT_ERROR, "download http.begin failed");
        return false;
    }
    int code = http.GET();
    if (code != 200) {
        http.end();
        setState(PROGCLIENT_ERROR, "download HTTP " + String(code));
        return false;
    }
    int contentLength = http.getSize();
    if (contentLength > 0 && (uint32_t)contentLength != size) {
        http.end();
        setState(PROGCLIENT_ERROR, "download size mismatch");
        return false;
    }

    if (_fs->exists(PROGCLIENT_DOWNLOAD_TMP)) {
        _fs->remove(PROGCLIENT_DOWNLOAD_TMP);
    }
    File out = _fs->open(PROGCLIENT_DOWNLOAD_TMP, "w");
    if (!out) {
        http.end();
        setState(PROGCLIENT_ERROR, "cannot open temp file");
        return false;
    }

    md5_context_t md5Ctx;
    esp_rom_md5_init(&md5Ctx);
    WiFiClient* stream = http.getStreamPtr();
    uint8_t buf[PROGCLIENT_CHUNK_SIZE];
    _downloadSize = size;
    _downloadBytes = 0;
    _downloadPercent = 0;
    bool ok = true;

    while (_downloadBytes < size) {
        if (!core_state.busyRenew(PROGCLIENT_BUSY_OWNER)) {
            ok = false;
            break;
        }
        uint32_t remaining = size - _downloadBytes;
        size_t want = remaining < PROGCLIENT_CHUNK_SIZE ? remaining : PROGCLIENT_CHUNK_SIZE;
        int got = stream->readBytes(buf, want);
        if (got <= 0) {
            ok = false;
            break;
        }
        if (out.write(buf, got) != (size_t)got) {
            ok = false;
            break;
        }
        esp_rom_md5_update(&md5Ctx, buf, got);
        _downloadBytes += got;
        _downloadPercent = (uint8_t)((_downloadBytes * 100UL) / size);
        esp_task_wdt_reset();
    }
    out.close();
    http.end();

    if (!ok || _downloadBytes != size) {
        _fs->remove(PROGCLIENT_DOWNLOAD_TMP);
        setState(PROGCLIENT_ERROR, "download interrupted");
        return false;
    }

    uint8_t hash[16];
    esp_rom_md5_final(hash, &md5Ctx);
    char hex[33];
    for (int i = 0; i < 16; i++) {
        sprintf(hex + i * 2, "%02x", hash[i]);
    }
    hex[32] = '\0';
    String actualMd5 = String(hex);
    if (!actualMd5.equalsIgnoreCase(expectedMd5)) {
        _fs->remove(PROGCLIENT_DOWNLOAD_TMP);
        setState(PROGCLIENT_ERROR, "MD5 mismatch");
        return false;
    }

    String dest = "/" + filename;
    if (_fs->exists(dest)) {
        _fs->remove(dest);
    }
    if (!_fs->rename(PROGCLIENT_DOWNLOAD_TMP, dest)) {
        _fs->remove(PROGCLIENT_DOWNLOAD_TMP);
        setState(PROGCLIENT_ERROR, "cannot rename downloaded file");
        return false;
    }

    progerr_t rc = _prog->registerDownloadedFile(filename, expectedMd5);
    if (rc != ERROR_OK) {
        setState(PROGCLIENT_ERROR, "cannot register file in filelist");
        return false;
    }
    _downloadPercent = 100;
    DEBUGPROGCLIENT("downloaded: %s md5=%s\r\n", filename.c_str(), actualMd5.c_str());
    return true;
}

// ============================================================
// Прошивка и фиксация версии
// ============================================================
bool Class_ModuleProgClient::readProgStatusInfo(const String& filename, String& status,
                                                String& error, String& progDate,
                                                String& progTime) const {
    status = "";
    error = "";
    progDate = "";
    progTime = "";
    if (!_fs) { return false; }
    JsonDocument doc;
    if (!core_json.jsonFileLoadDoc(PROG_FILELIST_JSON, doc)) { return false; }
    JsonArray arr = doc.as<JsonArray>();
    String normalized = filename;
    if (normalized.startsWith("/")) { normalized = normalized.substring(1); }
    for (JsonObject entry : arr) {
        String name = entry["filename"].as<String>();
        if (name == normalized) {
            status = entry["prog_status"].as<String>();
            error = entry["prog_error"].as<String>();
            progDate = entry["prog_date"].as<String>();
            progTime = entry["prog_time"].as<String>();
            return status.length() > 0;
        }
    }
    return false;
}

String Class_ModuleProgClient::versionFromFilename(const String& filename) const {
    String prefix = _config.stateChip + "-" + _config.stateProject + "-";
    String name = filename;
    if (name.startsWith("/")) { name = name.substring(1); }
    // Сервер формирует имя из написания пары в карточке; регистр может отличаться.
    String lowerName = name;
    String lowerPrefix = prefix;
    lowerName.toLowerCase();
    lowerPrefix.toLowerCase();
    if (!lowerName.startsWith(lowerPrefix)) { return ""; }
    String rest = name.substring(prefix.length());
    int dot = rest.lastIndexOf('.');
    if (dot > 0) { rest = rest.substring(0, dot); }
    return rest;
}

bool Class_ModuleProgClient::filenameBelongsToPair(const String& filename) const {
    String prefix = _config.stateChip + "-" + _config.stateProject + "-";
    String name = filename;
    if (name.startsWith("/")) { name = name.substring(1); }
    String lowerName = name;
    String lowerPrefix = prefix;
    lowerName.toLowerCase();
    lowerPrefix.toLowerCase();
    return lowerName.startsWith(lowerPrefix);
}

void Class_ModuleProgClient::markInstalled(const String& filename) {
    // Копируем имя локально: filename может ссылаться на _config.pendingFlashFile,
    // который ниже очищается до отправки отчёта (иначе уходит пустой filename).
    String name = filename;
    _config.lastInstalledVersion = _config.lastDownloadedVersion;
    if (_config.lastInstalledVersion.length() == 0) {
        _config.lastInstalledVersion = versionFromFilename(name);
    }
    _config.lastInstalledFile = name;
    _config.pendingFlashFile = "";
    _config.retryCount = 0;
    _flashStarted = false;
    _lastFlashReportKey = "";
    _downloadPercent = 0;
    saveConfig();
    cleanupManagedFiles(_config.keepVersions);
    saveConfig();
    reportEvent("flashed", name, _config.lastInstalledVersion, true);
    setState(PROGCLIENT_IDLE);
    DEBUGPROGCLIENT("installed: %s version=%s\r\n",
                    name.c_str(), _config.lastInstalledVersion.c_str());
}

void Class_ModuleProgClient::reportEvent(const String& event, const String& filename,
                                         const String& version, bool ok,
                                         const String& error, const String& dedupKey) {
    if (_config.serverAddress.length() == 0) { return; }
    if (_config.stateChip.length() == 0 || _config.stateProject.length() == 0) { return; }
    if (dedupKey.length() > 0) {
        if (dedupKey == _lastFlashReportKey) { return; }
        for (uint8_t i = 0; i < _reportCount; i++) {
            if (_reports[i].dedupKey == dedupKey) { return; }
        }
    }

    // Одно событие не должно блокировать цикл: складываем в мини-очередь,
    // отправка идёт в serviceReports() под арендой progclient.
    if (_reportCount >= PROGCLIENT_MAX_PENDING_REPORTS) {
        for (uint8_t i = 1; i < _reportCount; i++) {
            _reports[i - 1] = _reports[i];
        }
        _reportCount--;
    }
    PendingReport& r = _reports[_reportCount++];
    r.event = event;
    r.filename = filename;
    r.version = version;
    r.error = error;
    r.ok = ok;
    r.dedupKey = dedupKey;
    _nextReportRetryMs = millis();
}

void Class_ModuleProgClient::serviceReports() {
    if (_reportCount == 0) { return; }
    if (_config.serverAddress.length() == 0 ||
        _config.stateChip.length() == 0 || _config.stateProject.length() == 0) {
        _reportCount = 0;
        return;
    }
    uint32_t now = millis();
    if ((int32_t)(now - _nextReportRetryMs) < 0) { return; }
    if (WiFi.status() != WL_CONNECTED) {
        _nextReportRetryMs = now + PROGCLIENT_BUSY_RETRY_MS;
        return;
    }
    if (!core_state.busyAcquire(PROGCLIENT_BUSY_OWNER, PROGCLIENT_BUSY_LEASE_MS)) {
        _nextReportRetryMs = now + PROGCLIENT_BUSY_RETRY_MS;
        return;
    }

    PendingReport& r = _reports[0];
    JsonDocument doc;
    doc["event"] = r.event;
    doc["mac"] = WiFi.macAddress();
    doc["deviceName"] = core_sys.getDeviceName();
    doc["deviceSerial"] = core_sys.getDeviceSerial();
    doc["chip"] = _config.stateChip;
    doc["project"] = _config.stateProject;
    doc["version"] = r.version;
    doc["filename"] = r.filename;
    doc["ok"] = r.ok;
    doc["error"] = r.error;

    String payload;
    serializeJson(doc, payload);
    String url = "http://" + _config.serverAddress + ":" + String(_config.serverPort) +
                 PROGCLIENT_REPORT_PATH;

    WiFiClient client;
    HTTPClient http;
    http.setTimeout(5000);
    int code = 0;
    bool sent = false;
    if (!http.begin(client, url)) {
        DEBUGPROGCLIENT("report begin failed: %s\r\n", url.c_str());
    } else {
        http.addHeader("Content-Type", "application/json");
        code = http.POST((uint8_t*)payload.c_str(), payload.length());
        http.end();
        sent = (code >= 200 && code < 300);
        DEBUGPROGCLIENT("report %s %s -> HTTP %d\r\n", r.event.c_str(), r.filename.c_str(), code);
    }

    if (sent) {
        if (r.dedupKey.length() > 0) {
            _lastFlashReportKey = r.dedupKey;
        }
        for (uint8_t i = 1; i < _reportCount; i++) {
            _reports[i - 1] = _reports[i];
        }
        _reportCount--;
        _reports[_reportCount] = PendingReport();
        _nextReportRetryMs = millis();
    } else {
        _nextReportRetryMs = millis() + PROGCLIENT_BUSY_RETRY_MS;
    }
    core_state.busyRelease(PROGCLIENT_BUSY_OWNER);
}

void Class_ModuleProgClient::servicePendingFlash() {
    if (!_prog || _config.pendingFlashFile.length() == 0) { return; }
    uint32_t now = millis();
    if ((int32_t)(now - _nextStatusPollMs) < 0) { return; }
    _nextStatusPollMs = now + 1000UL;

    String status = "";
    String error = "";
    String progDate = "";
    String progTime = "";
    bool hasStatus = readProgStatusInfo(_config.pendingFlashFile, status, error, progDate, progTime);

    // Успех определяется по prog_status=ok — и для авто-, и для ручной прошивки.
    if (hasStatus && status == "ok") {
        markInstalled(_config.pendingFlashFile);
        return;
    }

    if (_prog->isProgRunning() || _prog->isFlashBusy()) {
        if (_state != PROGCLIENT_FLASHING) { setState(PROGCLIENT_FLASHING); }
        return;
    }

    // Ошибку прошивки (авто или ручную) отправляем один раз на файл: текст ошибки
    // может содержать меняющиеся детали (IDCODE), а prog_date/prog_time меняются
    // каждую попытку — из-за этого раньше лог карточки забивался повторами.
    if (hasStatus && status == "error") {
        String key = _config.pendingFlashFile + "|error";
        if (key != _lastFlashReportKey) {
            reportEvent("flashed", _config.pendingFlashFile,
                        versionFromFilename(_config.pendingFlashFile), false, error, key);
            setErrorOnce(error.length() > 0 ? error : String("flash failed"));
        }
    }

    if (_flashStarted) {
        // Прошивка завершилась без ok — это ошибка. Следующую попытку откладываем,
        // иначе цель долбится в цикле, а каждое падение шлёт новый отчёт.
        _flashStarted = false;
        _config.retryCount++;
        uint32_t retryMs = _config.checkIntervalSec > 0
                           ? _config.checkIntervalSec * 1000UL
                           : PROGCLIENT_MIN_FLASH_RETRY_MS;
        if (retryMs < PROGCLIENT_MIN_FLASH_RETRY_MS) { retryMs = PROGCLIENT_MIN_FLASH_RETRY_MS; }
        _nextFlashAttemptMs = now + retryMs;
        saveConfig();
    }

    if (!_config.enabled) {
        setState(PROGCLIENT_IDLE);
        return;
    }
    if (!_config.autoFlash) {
        setState(PROGCLIENT_IDLE);
        return;
    }
    if (!_config.autoFlashRetry && _config.retryCount > 0) {
        setErrorOnce("auto-flash retry disabled");
        return;
    }
    if (_config.autoFlashRetryMax > 0 && _config.retryCount >= _config.autoFlashRetryMax) {
        setErrorOnce("auto-flash retry limit reached");
        return;
    }
    if ((int32_t)(now - _nextFlashAttemptMs) < 0) { return; }

    // Перед прошивкой аренда progclient передаётся владельцу prog без окна
    // свободного busy; startFlashByFilename() затем подтверждает аренду prog.
    bool hadLease = core_state.isBusyOwner(PROGCLIENT_BUSY_OWNER);
    if (!hadLease) {
        if (!core_state.busyAcquire(PROGCLIENT_BUSY_OWNER, PROGCLIENT_BUSY_LEASE_MS)) {
            _nextFlashAttemptMs = now + PROGCLIENT_BUSY_RETRY_MS;
            DEBUGPROGCLIENT("flash deferred: %s\r\n", core_state.busyErrorText().c_str());
            return;
        }
    }
    if (!core_state.busyTransfer(PROGCLIENT_BUSY_OWNER, PROG_BUSY_OWNER, PROG_BUSY_LEASE_MS)) {
        core_state.busyRelease(PROGCLIENT_BUSY_OWNER);
        _nextFlashAttemptMs = now + PROGCLIENT_BUSY_RETRY_MS;
        return;
    }

    progerr_t rc = _prog->startFlashByFilename(_config.pendingFlashFile);
    if (rc == ERROR_OK) {
        _flashStarted = true;
        setState(PROGCLIENT_FLASHING);
        return;
    }
    if (core_state.isBusyOwner(PROG_BUSY_OWNER)) {
        core_state.busyRelease(PROG_BUSY_OWNER);
    }

    String flashError = _prog->getFlashError();
    if (rc == ERR_BUSY || flashError.startsWith("Busy")) {
        // Чужая занятость — не ошибка прошивки: без retryCount и без отчёта.
        _nextFlashAttemptMs = now + PROGCLIENT_BUSY_RETRY_MS;
        DEBUGPROGCLIENT("flash deferred: %s\r\n", flashError.c_str());
        return;
    }

    _config.retryCount++;
    uint32_t retryMs = _config.checkIntervalSec > 0
                       ? _config.checkIntervalSec * 1000UL
                       : PROGCLIENT_MIN_FLASH_RETRY_MS;
    if (retryMs < PROGCLIENT_MIN_FLASH_RETRY_MS) { retryMs = PROGCLIENT_MIN_FLASH_RETRY_MS; }
    _nextFlashAttemptMs = now + retryMs;
    saveConfig();
    String message = flashError.length() > 0 ? flashError : String("flash start failed");
    String key = _config.pendingFlashFile + "|error";
    if (key != _lastFlashReportKey) {
        reportEvent("flashed", _config.pendingFlashFile,
                    versionFromFilename(_config.pendingFlashFile), false, message, key);
    }
    setErrorOnce(message);
}

void Class_ModuleProgClient::cleanupManagedFiles(uint8_t keep) {
    if (keep < 1) { keep = 1; }
    std::vector<String> kept;
    std::vector<std::pair<String, String>> candidates; // filename, version
    for (size_t i = 0; i < _managedFiles.size(); i++) {
        String name = _managedFiles[i];
        String normalized = name.startsWith("/") ? name.substring(1) : name;
        if (!_fs->exists("/" + normalized)) {
            continue;
        }
        if (!filenameBelongsToPair(normalized)) {
            continue;
        }
        candidates.push_back({normalized, versionFromFilename(normalized)});
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const std::pair<String, String>& a, const std::pair<String, String>& b) {
                  int cmp = progclientCompareVersion(a.second, b.second);
                  if (cmp != 0) { return cmp > 0; }
                  return a.first > b.first;
              });

    for (size_t i = 0; i < candidates.size(); i++) {
        if (i < keep) {
            kept.push_back(candidates[i].first);
            continue;
        }
        String path = "/" + candidates[i].first;
        DEBUGPROGCLIENT("cleanup: remove %s\r\n", path.c_str());
        _fs->remove(path);
        _prog->filelist_RemoveEntry(candidates[i].first);
    }
    _managedFiles = kept;
}

// ============================================================
// Сохранение служебного состояния после изменений
// ============================================================
// saveConfig() определён в module_progclient.cpp.
