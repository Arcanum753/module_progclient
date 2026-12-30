// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Samuil Germanovich Arkanum (https://t.me/Arcanum7)
#include "core_web/FSWebServerLib.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <WiFi.h>

#include "core_json/core_json.h"
#include "core_state/core_state.h"

#include "module_progclient/module_progclient.h"
#include "module_progclient_version.h"
#include "common/common.h"

#if defined(PROGTYPE_ISP)
#include "module_program/submodule_isp/submodule_isp.h"
#endif
#if defined(PROGTYPE_SWD)
#include "module_program/submodule_swd/submodule_swd.h"
#endif
#if defined(PROGTYPE_RPICO)
#include "module_program/submodule_rpico/submodule_rpico.h"
#endif

Class_ModuleProgClient progClient;

// ============================================================
// begin() / web_Init()
// ============================================================

void Class_ModuleProgClient::begin(ModContext& ctx) {
    _fs = ctx.fs;
    defaultConfig();
    if (!loadConfig()) {
        saveConfig();
    }

#if defined(PROGTYPE_ISP)
    _prog = &progIsp;
#endif
#if defined(PROGTYPE_SWD)
    _prog = &progSwd;
#endif
#if defined(PROGTYPE_RPICO)
    _prog = &progRpico;
#endif

    publishState();
    _checkRequested = _config.checkOnBoot;
    if (_config.checkOnBoot) {
        _nextCheckMs = millis();
    } else if (_config.checkIntervalSec > 0) {
        _nextCheckMs = millis() + _config.checkIntervalSec * 1000UL;
    } else {
        _nextCheckMs = 0;
    }
    DEBUGPROGCLIENT("begin: chip=%s project=%s prog=%p\r\n",
                    _config.stateChip.c_str(), _config.stateProject.c_str(), (void*)_prog);
}

void Class_ModuleProgClient::web_Init() {
    // Не регистрируем "/project": AsyncWebServer матчит URI по префиксу,
    // и такой маршрут перехватил бы "/project/info", "/project/save" и т.д.
    // Расширенная страница доступна статически по /project.html.

    ESPHTTPServer.on("/progclient/info", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        handleInfo(request);
    });

    ESPHTTPServer.on("/progclient/save", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        handleSave(request);
    });

    ESPHTTPServer.on("/progclient/status", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        handleStatus(request);
    });

    ESPHTTPServer.on("/progclient/check", HTTP_POST, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        handleCheck(request);
    });
    ESPHTTPServer.on("/progclient/check", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        handleCheck(request);
    });

    ESPHTTPServer.on("/progclient/ver", HTTP_GET, [this](AsyncWebServerRequest* request) {
        if (!ESPHTTPServer.checkAuth(request)) { return request->requestAuthentication(); }
        html_ver_get(request);
    });
}

// ============================================================
// Веб-обработчики
// ============================================================

void Class_ModuleProgClient::handleInfo(AsyncWebServerRequest* request) {
    String values = "";
    values += "enabled|"              + String(_config.enabled ? "checked" : "") + "|chk\n";
    values += "serverAddress|"        + _config.serverAddress + "|input\n";
    values += "serverPort|"           + String(_config.serverPort) + "|input\n";
    values += "checkIntervalSec|"     + String(_config.checkIntervalSec) + "|input\n";
    values += "checkOnBoot|"          + String(_config.checkOnBoot ? "checked" : "") + "|chk\n";
    values += "autoFlash|"            + String(_config.autoFlash ? "checked" : "") + "|chk\n";
    values += "autoFlashRetry|"       + String(_config.autoFlashRetry ? "checked" : "") + "|chk\n";
    values += "autoFlashRetryMax|"    + String(_config.autoFlashRetryMax) + "|input\n";
    values += "keepVersions|"         + String(_config.keepVersions) + "|input\n";
    values += "lastInstalledVersion|" + _config.lastInstalledVersion + "|div\n";
    values += "pendingFlashFile|"     + _config.pendingFlashFile + "|div\n";
    values += "progclientState|"      + String(stateName()) + "|div\n";
    values += "progclientError|"      + _lastError + "|div\n";
    values += "downloadPercent|"      + String(_downloadPercent) + "|div\n";
    request->send(200, "text/plain", values);
}

static bool progclientArgTrue(const String& value) {
    String v = value;
    v.toLowerCase();
    return v == "true" || v == "1" || v == "on" || v == "checked";
}

void Class_ModuleProgClient::handleSave(AsyncWebServerRequest* request) {
    for (uint8_t i = 0; i < request->args(); i++) {
        String name = request->argName(i);
        String value = request->arg(i);
        if (name == "enabled") {
            _config.enabled = progclientArgTrue(value);
            continue;
        }
        if (name == "serverAddress") {
            _config.serverAddress = urldecode(value);
            continue;
        }
        if (name == "serverPort") {
            long v = value.toInt();
            if (v < 1) { v = 1; }
            if (v > 65535) { v = 65535; }
            _config.serverPort = (uint16_t)v;
            continue;
        }
        if (name == "checkIntervalSec") {
            long v = value.toInt();
            if (v < 0) { v = 0; }
            _config.checkIntervalSec = (uint32_t)v;
            continue;
        }
        if (name == "checkOnBoot") {
            _config.checkOnBoot = progclientArgTrue(value);
            continue;
        }
        if (name == "autoFlash") {
            _config.autoFlash = progclientArgTrue(value);
            continue;
        }
        if (name == "autoFlashRetry") {
            _config.autoFlashRetry = progclientArgTrue(value);
            continue;
        }
        if (name == "autoFlashRetryMax") {
            long v = value.toInt();
            if (v < 0) { v = 0; }
            if (v > 254) { v = 254; }
            _config.autoFlashRetryMax = (uint8_t)v;
            continue;
        }
        if (name == "keepVersions") {
            long v = value.toInt();
            if (v < 1) { v = 1; }
            if (v > PROGCLIENT_MAX_KEEP) { v = PROGCLIENT_MAX_KEEP; }
            _config.keepVersions = (uint8_t)v;
            continue;
        }
    }

    bool ok = saveConfig();
    publishState();
    String json = String("{\"success\":") + (ok ? "true" : "false") + "}";
    request->send(ok ? 200 : 500, "application/json", json);
}

void Class_ModuleProgClient::handleStatus(AsyncWebServerRequest* request) {
    String json = "{";
    json += "\"state\":\"" + escapeJson(String(stateName())) + "\",";
    json += "\"lastError\":\"" + escapeJson(_lastError) + "\",";
    json += "\"lastInstalledVersion\":\"" + escapeJson(_config.lastInstalledVersion) + "\",";
    json += "\"lastDownloadedVersion\":\"" + escapeJson(_config.lastDownloadedVersion) + "\",";
    json += "\"pendingFlashFile\":\"" + escapeJson(_config.pendingFlashFile) + "\",";
    json += "\"downloadPercent\":" + String(_downloadPercent) + ",";
    json += "\"downloadBytes\":" + String(_downloadBytes) + ",";
    json += "\"downloadSize\":" + String(_downloadSize) + ",";
    json += "\"lastCheckMs\":" + String(_lastCheckMs) + ",";
    json += "\"wifi\":" + String(WiFi.status() == WL_CONNECTED ? "true" : "false") + ",";
    json += "\"programmer\":" + String(_prog != nullptr ? "true" : "false") + ",";
    json += "\"chip\":\"" + escapeJson(_config.stateChip) + "\",";
    json += "\"project\":\"" + escapeJson(_config.stateProject) + "\"";
    json += "}";
    request->send(200, "application/json", json);
}

void Class_ModuleProgClient::handleCheck(AsyncWebServerRequest* request) {
    if (core_state.isBusy()) {
        request->send(409, "text/plain", core_state.busyErrorText());
        return;
    }
    requestCheck();
    request->send(200, "application/json", "{\"success\":true}");
}

// ============================================================
// Конфиг
// ============================================================

void Class_ModuleProgClient::defaultConfig() {
    _config.enabled = false;
    _config.serverAddress = "";
    _config.serverPort = PROGCLIENT_DEFAULT_PORT;
    _config.checkIntervalSec = PROGCLIENT_DEFAULT_INTERVAL;
    _config.checkOnBoot = true;
    _config.autoFlash = false;
    _config.autoFlashRetry = true;
    _config.autoFlashRetryMax = 0;
    _config.keepVersions = PROGCLIENT_DEFAULT_KEEP;
    _config.lastInstalledVersion = "";
    _config.lastInstalledFile = "";
    _config.lastDownloadedVersion = "";
    _config.lastDownloadedFile = "";
    _config.pendingFlashFile = "";
    _config.retryCount = 0;
    _config.stateChip = "";
    _config.stateProject = "";
    _managedFiles.clear();
    _reportCount = 0;
}

bool Class_ModuleProgClient::loadConfig() {
    if (!_fs) { return false; }
    JsonDocument doc;
    if (!core_json.jsonFileLoadDoc(CONFIG_FILE_PROGCLIENT, doc)) { return false; }

    _config.enabled = doc["enabled"] | false;
    _config.serverAddress = doc["serverAddress"].as<String>();
    _config.serverPort = doc["serverPort"] | PROGCLIENT_DEFAULT_PORT;
    _config.checkIntervalSec = doc["checkIntervalSec"] | PROGCLIENT_DEFAULT_INTERVAL;
    _config.checkOnBoot = doc["checkOnBoot"] | true;
    _config.autoFlash = doc["autoFlash"] | false;
    _config.autoFlashRetry = doc["autoFlashRetry"] | true;
    _config.autoFlashRetryMax = doc["autoFlashRetryMax"] | 0;
    _config.keepVersions = doc["keepVersions"] | PROGCLIENT_DEFAULT_KEEP;
    if (_config.keepVersions < 1) { _config.keepVersions = 1; }
    if (_config.keepVersions > PROGCLIENT_MAX_KEEP) { _config.keepVersions = PROGCLIENT_MAX_KEEP; }
    _config.lastInstalledVersion = doc["lastInstalledVersion"].as<String>();
    _config.lastInstalledFile = doc["lastInstalledFile"].as<String>();
    _config.lastDownloadedVersion = doc["lastDownloadedVersion"].as<String>();
    _config.lastDownloadedFile = doc["lastDownloadedFile"].as<String>();
    _config.pendingFlashFile = doc["pendingFlashFile"].as<String>();
    _config.retryCount = doc["retryCount"] | 0;
    _config.stateChip = doc["stateChip"].as<String>();
    _config.stateProject = doc["stateProject"].as<String>();

    _managedFiles.clear();
    JsonArray arr = doc["managedFiles"].as<JsonArray>();
    for (JsonVariant v : arr) {
        String name = v.as<String>();
        if (name.length() > 0) {
            _managedFiles.push_back(name);
        }
    }
    return true;
}

bool Class_ModuleProgClient::saveConfig() {
    if (!_fs) { return false; }
    JsonDocument doc;
    core_json.jsonFileLoadDoc(CONFIG_FILE_PROGCLIENT, doc);

    doc["enabled"] = _config.enabled;
    doc["serverAddress"] = _config.serverAddress;
    doc["serverPort"] = _config.serverPort;
    doc["checkIntervalSec"] = _config.checkIntervalSec;
    doc["checkOnBoot"] = _config.checkOnBoot;
    doc["autoFlash"] = _config.autoFlash;
    doc["autoFlashRetry"] = _config.autoFlashRetry;
    doc["autoFlashRetryMax"] = _config.autoFlashRetryMax;
    doc["keepVersions"] = _config.keepVersions;
    doc["lastInstalledVersion"] = _config.lastInstalledVersion;
    doc["lastInstalledFile"] = _config.lastInstalledFile;
    doc["lastDownloadedVersion"] = _config.lastDownloadedVersion;
    doc["lastDownloadedFile"] = _config.lastDownloadedFile;
    doc["pendingFlashFile"] = _config.pendingFlashFile;
    doc["retryCount"] = _config.retryCount;
    doc["stateChip"] = _config.stateChip;
    doc["stateProject"] = _config.stateProject;

    doc.remove("managedFiles");
    JsonArray arr = doc["managedFiles"].to<JsonArray>();
    for (size_t i = 0; i < _managedFiles.size(); i++) {
        arr.add(_managedFiles[i]);
    }
    return core_json.jsonFileSaveDoc(CONFIG_FILE_PROGCLIENT, doc);
}

bool Class_ModuleProgClient::saveConfigNow() {
    bool ok = saveConfig();
    publishState();
    return ok;
}

void Class_ModuleProgClient::requestCheck() {
    if (!_config.enabled) {
        _lastError = "sync is disabled";
        setState(PROGCLIENT_ERROR, _lastError);
        return;
    }
    _checkRequested = true;
    _nextCheckMs = millis();
}

// ============================================================
// Ресурсная шина
// ============================================================

void Class_ModuleProgClient::publishState() {
    core_state.signal("progclient.enabled", BusValue::bo(_config.enabled));
    core_state.signal("progclient.server_address", BusValue::str(_config.serverAddress));
    core_state.signal("progclient.server_port", BusValue::i32(_config.serverPort));
    core_state.signal("progclient.check_interval", BusValue::i32((int32_t)_config.checkIntervalSec));
    core_state.signal("progclient.check_on_boot", BusValue::bo(_config.checkOnBoot));
    core_state.signal("progclient.auto_flash", BusValue::bo(_config.autoFlash));
    core_state.signal("progclient.auto_flash_retry", BusValue::bo(_config.autoFlashRetry));
    core_state.signal("progclient.auto_flash_retry_max", BusValue::i32((int32_t)_config.autoFlashRetryMax));
    core_state.signal("progclient.keep_versions", BusValue::i32((int32_t)_config.keepVersions));
    core_state.signal("progclient.last_installed_version", BusValue::str(_config.lastInstalledVersion));
    core_state.signal("progclient.pending_flash_file", BusValue::str(_config.pendingFlashFile));
    core_state.signal("progclient.state", BusValue::str(String(stateName())));
    core_state.signal("progclient.last_error", BusValue::str(_lastError));
}

void Class_ModuleProgClient::register_resources() {
    core_state.regState("enabled", BusValue::BOOL, "auto-sync enabled", true);
    core_state.regState("server_address", BusValue::STR, "firmware hosting server address", true);
    core_state.regState("server_port", BusValue::I32, "firmware hosting server port", true);
    core_state.regState("check_interval", BusValue::I32, "periodic check interval, s (0=off)", true);
    core_state.regState("check_on_boot", BusValue::BOOL, "check on WiFi connect", true);
    core_state.regState("auto_flash", BusValue::BOOL, "flash after download", true);
    core_state.regState("auto_flash_retry", BusValue::BOOL, "retry failed auto-flash", true);
    core_state.regState("auto_flash_retry_max", BusValue::I32, "max consecutive auto-flash retries (0=unlimited)", true);
    core_state.regState("keep_versions", BusValue::I32, "managed versions to keep (1..10)", true);
    core_state.regState("last_installed_version", BusValue::STR, "version successfully flashed into target", false);
    core_state.regState("pending_flash_file", BusValue::STR, "downloaded file waiting for flash", false);
    core_state.regState("state", BusValue::STR, "client state", false);
    core_state.regState("last_error", BusValue::STR, "last client error", false);

    core_state.regFunc("enabled", "b->", "enable/disable auto-sync", s_busEnabled, this);
    core_state.regFunc("server_address", "s->", "set hosting server address", s_busServerAddress, this);
    core_state.regFunc("server_port", "i->", "set hosting server port", s_busServerPort, this);
    core_state.regFunc("check_interval", "i->", "set check interval, s", s_busCheckInterval, this);
    core_state.regFunc("check_on_boot", "b->", "check on WiFi connect", s_busCheckOnBoot, this);
    core_state.regFunc("auto_flash", "b->", "flash after download", s_busAutoFlash, this);
    core_state.regFunc("auto_flash_retry", "b->", "retry failed auto-flash", s_busAutoFlashRetry, this);
    core_state.regFunc("auto_flash_retry_max", "i->", "max auto-flash retries", s_busAutoFlashRetryMax, this);
    core_state.regFunc("keep_versions", "i->", "managed versions to keep", s_busKeepVersions, this);
    core_state.regFunc("save", "->", "persist full progclient config", s_busSave, this);
    core_state.regFunc("check", "->", "request an immediate check", s_busCheck, this);
}

static Class_ModuleProgClient* progclientSelf(void* user) {
    return (Class_ModuleProgClient*)user;
}

int Class_ModuleProgClient::s_busEnabled(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::BOOL) { return BUS_ERR_BAD_TYPE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.enabled = a[0].b;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busServerAddress(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::STR) { return BUS_ERR_BAD_TYPE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.serverAddress = a[0].s;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busServerPort(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::I32) { return BUS_ERR_BAD_TYPE; }
    if (a[0].i < 1 || a[0].i > 65535) { return BUS_ERR_BAD_VALUE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.serverPort = (uint16_t)a[0].i;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busCheckInterval(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::I32) { return BUS_ERR_BAD_TYPE; }
    if (a[0].i < 0) { return BUS_ERR_BAD_VALUE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.checkIntervalSec = (uint32_t)a[0].i;
    self->_nextCheckMs = millis();
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busCheckOnBoot(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::BOOL) { return BUS_ERR_BAD_TYPE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.checkOnBoot = a[0].b;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busAutoFlash(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::BOOL) { return BUS_ERR_BAD_TYPE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.autoFlash = a[0].b;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busAutoFlashRetry(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::BOOL) { return BUS_ERR_BAD_TYPE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.autoFlashRetry = a[0].b;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busAutoFlashRetryMax(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::I32) { return BUS_ERR_BAD_TYPE; }
    if (a[0].i < 0 || a[0].i > 254) { return BUS_ERR_BAD_VALUE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.autoFlashRetryMax = (uint8_t)a[0].i;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busKeepVersions(void* user, int argc, const BusValue* a, BusValue&) {
    if (argc < 1 || a[0].kind != BusValue::I32) { return BUS_ERR_BAD_TYPE; }
    if (a[0].i < 1 || a[0].i > PROGCLIENT_MAX_KEEP) { return BUS_ERR_BAD_VALUE; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->_config.keepVersions = (uint8_t)a[0].i;
    self->publishState();
    return BUS_OK;
}

int Class_ModuleProgClient::s_busSave(void* user, int argc, const BusValue* a, BusValue&) {
    (void)argc; (void)a;
    Class_ModuleProgClient* self = progclientSelf(user);
    return self->saveConfigNow() ? BUS_OK : BUS_ERR_INTERNAL;
}

int Class_ModuleProgClient::s_busCheck(void* user, int argc, const BusValue* a, BusValue&) {
    (void)argc; (void)a;
    if (core_state.isBusy()) { return BUS_ERR_BUSY; }
    Class_ModuleProgClient* self = progclientSelf(user);
    self->requestCheck();
    return BUS_OK;
}

// ============================================================
// Версия
// ============================================================

String Class_ModuleProgClient::getVersionStr() {
    return String(MODULE_PROGCLIENT_VERSION_STR);
}

String Class_ModuleProgClient::getGeneratedTime() {
    return String(MODULE_PROGCLIENT_GENERATED_TIME);
}

String Class_ModuleProgClient::getCommitDateStr() {
    return String(MODULE_PROGCLIENT_COMMIT_DATE_STR);
}

void Class_ModuleProgClient::html_ver_get(AsyncWebServerRequest* request) {
    String values = "";
    values += "progclientversion|" + getVersionStr() + "|div\n";
    values += "progclientgentime|" + getGeneratedTime() + "|div\n";
    values += "progclientgendate|" + getCommitDateStr() + "|div\n";
    request->send(200, "text/plain", values);
}
