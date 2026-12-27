#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include <string>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

static constexpr const char* kConfigDir  = "sdmc:/config/lite-led";
static constexpr const char* kConfigPath = "sdmc:/config/lite-led/config.ini";
static constexpr const char* kGamesPath  = "sdmc:/config/lite-led/games.ini";
static constexpr const char* kReloadPath = "sdmc:/config/lite-led/reload";
static constexpr const char* kTestPath   = "sdmc:/config/lite-led/test";

static constexpr int kModeCount = 7;
static constexpr int kMaxGames  = 32;

struct LiteConfig {
    int mode         = 0;   // 0=Smart, 1=Solid, 2=Breathe, 3=Heartbeat, 4=Glitch, 5=Comet, 6=Off
    int brightness   = 80;  // 5..100
    int speed        = 100; // 50..300
    int autoDim      = 1;
    int gameMute     = 0;
    int trigCharge   = 1;
    int trigHome     = 1;
    int trigCapture  = 1;
    int trigWake     = 1;
    int trigLowBat   = 1;
    int trigThermal  = 1;
    int thermalLimit = 62;
    int quietEnabled = 0;
    int quietStart   = 23;
    int quietEnd     = 7;
};

struct GameEntry {
    u64 titleId = 0;
    int mode    = 0;
};

static LiteConfig g_cfg;
static GameEntry  g_games[kMaxGames];
static int        g_gameCount = 0;

static bool g_isRu       = false;
static bool g_psmReady   = false;
static bool g_lblReady   = false;
static bool g_timeReady  = false;
static bool g_tsReady    = false;
static bool g_i2cReady   = false;
static bool g_tmp451Ext  = false;
static bool g_pmReady    = false;
static I2cSession g_tmp451;

static const u8 kBreatheLut[64] = {
      0,  1,  2,  5, 10, 15, 22, 30, 39, 49, 60, 71, 84, 97,110,124,
    137,150,164,177,189,200,211,221,230,237,244,249,253,254,255,255,
    255,254,253,249,244,237,230,221,211,200,189,177,164,150,137,124,
    110, 97, 84, 71, 60, 49, 39, 30, 22, 15, 10,  5,  2,  1,  0,  0
};

static inline const char* tr(const char* ru, const char* en) {
    return g_isRu ? ru : en;
}

static inline u16 rgba4(u8 r, u8 g, u8 b, u8 a) {
    return static_cast<u16>(((a & 0xF) << 12) | ((b & 0xF) << 8) | ((g & 0xF) << 4) | (r & 0xF));
}

static int clampInt(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static const char* modeName(int m) {
    static const char* kRu[kModeCount] = {
        "Умный", "Сплошной", "Дыхание", "Сердце", "Глитч", "Комета", "Выкл"
    };
    static const char* kEn[kModeCount] = {
        "Smart", "Solid", "Breathe", "Heartbeat", "Glitch", "Comet", "Off"
    };
    m = clampInt(m, 0, kModeCount - 1);
    return g_isRu ? kRu[m] : kEn[m];
}

static void loadGames() {
    g_gameCount = 0;
    FILE* f = std::fopen(kGamesPath, "r");
    if (!f) return;
    char line[96];
    while (std::fgets(line, sizeof(line), f) && g_gameCount < kMaxGames) {
        unsigned long long tid = 0;
        int m = 0;
        if (std::sscanf(line, "%llx=%d", &tid, &m) == 2 && tid != 0 && m >= 0 && m < kModeCount) {
            g_games[g_gameCount].titleId = static_cast<u64>(tid);
            g_games[g_gameCount].mode    = m;
            g_gameCount++;
        }
    }
    std::fclose(f);
}

static void saveGamesAndReload() {
    mkdir("sdmc:/config", 0777);
    mkdir(kConfigDir, 0777);
    if (FILE* f = std::fopen(kGamesPath, "w")) {
        for (int i = 0; i < g_gameCount; i++) {
            std::fprintf(f, "%016llX=%d\n",
                         static_cast<unsigned long long>(g_games[i].titleId),
                         g_games[i].mode);
        }
        std::fclose(f);
    }
    if (FILE* rf = std::fopen(kReloadPath, "w")) std::fclose(rf);
}

static int findGameMode(u64 tid) {
    if (tid == 0) return -1;
    for (int i = 0; i < g_gameCount; i++) {
        if (g_games[i].titleId == tid) return g_games[i].mode;
    }
    return -1;
}

static void setGameMode(u64 tid, int mode) {
    if (tid == 0) return;
    for (int i = 0; i < g_gameCount; i++) {
        if (g_games[i].titleId == tid) {
            if (mode < 0) {
                for (int j = i; j < g_gameCount - 1; j++) g_games[j] = g_games[j + 1];
                g_gameCount--;
            } else {
                g_games[i].mode = mode;
            }
            saveGamesAndReload();
            return;
        }
    }
    if (mode >= 0 && g_gameCount < kMaxGames) {
        g_games[g_gameCount].titleId = tid;
        g_games[g_gameCount].mode    = mode;
        g_gameCount++;
        saveGamesAndReload();
    }
}

static void loadConfig() {
    g_cfg = LiteConfig{};
    FILE* f = std::fopen(kConfigPath, "r");
    if (f) {
        char line[96];
        while (std::fgets(line, sizeof(line), f)) {
            line[std::strcspn(line, "\r\n")] = 0;
            char* eq = std::strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            int v = static_cast<int>(std::strtol(eq + 1, nullptr, 10));
            if (std::strcmp(line, "mode") == 0) g_cfg.mode = clampInt(v, 0, kModeCount - 1);
            else if (std::strcmp(line, "brightness") == 0) g_cfg.brightness = clampInt(v, 5, 100);
            else if (std::strcmp(line, "speed") == 0) g_cfg.speed = clampInt(v, 50, 300);
            else if (std::strcmp(line, "auto_dim") == 0) g_cfg.autoDim = v ? 1 : 0;
            else if (std::strcmp(line, "game_mute") == 0) g_cfg.gameMute = v ? 1 : 0;
            else if (std::strcmp(line, "trig_charge") == 0) g_cfg.trigCharge = v ? 1 : 0;
            else if (std::strcmp(line, "trig_home") == 0) g_cfg.trigHome = v ? 1 : 0;
            else if (std::strcmp(line, "trig_capture") == 0) g_cfg.trigCapture = v ? 1 : 0;
            else if (std::strcmp(line, "trig_wake") == 0) g_cfg.trigWake = v ? 1 : 0;
            else if (std::strcmp(line, "trig_lowbat") == 0) g_cfg.trigLowBat = v ? 1 : 0;
            else if (std::strcmp(line, "trig_thermal") == 0) g_cfg.trigThermal = v ? 1 : 0;
            else if (std::strcmp(line, "thermal_limit") == 0) g_cfg.thermalLimit = clampInt(v, 50, 75);
            else if (std::strcmp(line, "quiet_enabled") == 0) g_cfg.quietEnabled = v ? 1 : 0;
            else if (std::strcmp(line, "quiet_start") == 0) g_cfg.quietStart = clampInt(v, 0, 23);
            else if (std::strcmp(line, "quiet_end") == 0) g_cfg.quietEnd = clampInt(v, 0, 23);
        }
        std::fclose(f);
    }
    loadGames();
}

static void saveConfigAndReload() {
    mkdir("sdmc:/config", 0777);
    mkdir(kConfigDir, 0777);
    if (FILE* f = std::fopen(kConfigPath, "w")) {
        std::fprintf(f, "mode=%d\n", g_cfg.mode);
        std::fprintf(f, "brightness=%d\n", g_cfg.brightness);
        std::fprintf(f, "speed=%d\n", g_cfg.speed);
        std::fprintf(f, "auto_dim=%d\n", g_cfg.autoDim);
        std::fprintf(f, "game_mute=%d\n", g_cfg.gameMute);
        std::fprintf(f, "trig_charge=%d\n", g_cfg.trigCharge);
        std::fprintf(f, "trig_home=%d\n", g_cfg.trigHome);
        std::fprintf(f, "trig_capture=%d\n", g_cfg.trigCapture);
        std::fprintf(f, "trig_wake=%d\n", g_cfg.trigWake);
        std::fprintf(f, "trig_lowbat=%d\n", g_cfg.trigLowBat);
        std::fprintf(f, "trig_thermal=%d\n", g_cfg.trigThermal);
        std::fprintf(f, "thermal_limit=%d\n", g_cfg.thermalLimit);
        std::fprintf(f, "quiet_enabled=%d\n", g_cfg.quietEnabled);
        std::fprintf(f, "quiet_start=%d\n", g_cfg.quietStart);
        std::fprintf(f, "quiet_end=%d\n", g_cfg.quietEnd);
        std::fclose(f);
    }
    if (FILE* rf = std::fopen(kReloadPath, "w")) std::fclose(rf);
}

static void triggerLiveTest(const char* name) {
    mkdir("sdmc:/config", 0777);
    mkdir(kConfigDir, 0777);
    if (FILE* f = std::fopen(kTestPath, "w")) {
        std::fputs(name, f);
        std::fclose(f);
    }
}

static int readSocTempC() {
    if (g_tsReady) {
        s32 t = 0;
        if (R_SUCCEEDED(tsGetTemperature(TsLocation_Internal, &t)) && t >= 5 && t <= 105) {
            return static_cast<int>(t);
        }
    }
    if (g_i2cReady) {
        u8 reg = 0x01;
        u8 val = 0;
        if (R_SUCCEEDED(i2csessionSendAuto(&g_tmp451, &reg, 1, I2cTransactionOption_All)) &&
            R_SUCCEEDED(i2csessionReceiveAuto(&g_tmp451, &val, 1, I2cTransactionOption_All))) {
            int t = g_tmp451Ext ? (static_cast<int>(val) - 64) : static_cast<int>(val);
            if (t >= 5 && t <= 105) return t;
        }
    }
    return -1;
}

static u64 getCurrentGameTid() {
    if (!g_pmReady) return 0;
    u64 pid = 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid)) || pid == 0) return 0;
    u64 tid = 0;
    if (R_FAILED(pminfoGetProgramId(&tid, pid))) return 0;
    return tid;
}

static bool getLocalClock(int& hour, int& minute) {
    if (!g_timeReady) return false;
    u64 ts = 0;
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &ts))) return false;
    TimeCalendarTime cal;
    if (R_FAILED(timeToCalendarTimeWithMyRule(ts, &cal, nullptr))) return false;
    hour = cal.hour;
    minute = cal.minute;
    return true;
}

static bool isQuietActiveNow() {
    if (!g_cfg.quietEnabled || g_cfg.quietStart == g_cfg.quietEnd) return false;
    int h = 0, m = 0;
    if (!getLocalClock(h, m)) return false;
    if (g_cfg.quietStart < g_cfg.quietEnd) return (h >= g_cfg.quietStart && h < g_cfg.quietEnd);
    return (h >= g_cfg.quietStart || h < g_cfg.quietEnd);
}

static std::string onOffText(int v) {
    return v ? tr("ВКЛ", "ON") : tr("ВЫКЛ", "OFF");
}

// ============================================================================
// Submenu 1: Smart Triggers (with X = live test on physical LED)
// ============================================================================
class GuiTriggers : public tsl::Gui {
private:
    tsl::elm::ListItem* chargeItem  = nullptr;
    tsl::elm::ListItem* homeItem    = nullptr;
    tsl::elm::ListItem* capItem     = nullptr;
    tsl::elm::ListItem* wakeItem    = nullptr;
    tsl::elm::ListItem* lowBatItem  = nullptr;
    tsl::elm::ListItem* thermItem   = nullptr;
    tsl::elm::ListItem* limitItem   = nullptr;
    std::string lastTestMsg;

    void refresh() {
        if (chargeItem) chargeItem->setValue(onOffText(g_cfg.trigCharge));
        if (homeItem)   homeItem->setValue(onOffText(g_cfg.trigHome));
        if (capItem)    capItem->setValue(onOffText(g_cfg.trigCapture));
        if (wakeItem)   wakeItem->setValue(onOffText(g_cfg.trigWake));
        if (lowBatItem) lowBatItem->setValue(onOffText(g_cfg.trigLowBat));
        if (thermItem)  thermItem->setValue(onOffText(g_cfg.trigThermal));
        if (limitItem) {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "< %d°C >", g_cfg.thermalLimit);
            limitItem->setValue(buf);
        }
    }

    void bindToggle(tsl::elm::ListItem* item, int* field, const char* testTag) {
        item->setClickListener([this, field, testTag](u64 keys) {
            if (keys & (HidNpadButton_A | HidNpadButton_Left | HidNpadButton_Right)) {
                *field = (*field) ? 0 : 1;
                saveConfigAndReload();
                refresh();
                return true;
            }
            if (testTag && (keys & HidNpadButton_X)) {
                triggerLiveTest(testTag);
                lastTestMsg = std::string(tr("Тест отправлен: ", "Test sent: ")) + testTag;
                return true;
            }
            return false;
        });
    }

public:
    virtual tsl::elm::Element* createUI() override {
        auto frame = new tsl::elm::OverlayFrame(tr("Умные триггеры", "Smart Triggers"), "Lite-LED+ v" APP_VERSION);
        auto list = new tsl::elm::List();

        chargeItem = new tsl::elm::ListItem(tr("Зарядка (адапт.)", "Adaptive Charging"), "");
        homeItem   = new tsl::elm::ListItem(tr("Отклик кнопки HOME", "HOME Button Pulse"), "");
        capItem    = new tsl::elm::ListItem(tr("Вспышка скриншота", "Screenshot Flash"), "");
        wakeItem   = new tsl::elm::ListItem(tr("Приветствие при сне", "Wake Greeting"), "");
        lowBatItem = new tsl::elm::ListItem(tr("Низкий заряд (≤15%)", "Low Battery (≤15%)"), "");
        thermItem  = new tsl::elm::ListItem(tr("Защита от перегрева", "Thermal Guard"), "");
        limitItem  = new tsl::elm::ListItem(tr("Порог перегрева", "Thermal Threshold"), "");

        bindToggle(chargeItem, &g_cfg.trigCharge, nullptr);
        bindToggle(homeItem,   &g_cfg.trigHome, "home");
        bindToggle(capItem,    &g_cfg.trigCapture, "capture");
        bindToggle(wakeItem,   &g_cfg.trigWake, "wake");
        bindToggle(lowBatItem, &g_cfg.trigLowBat, "lowbat");
        bindToggle(thermItem,  &g_cfg.trigThermal, "thermal");

        limitItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.thermalLimit = clampInt(g_cfg.thermalLimit - 1, 50, 75);
                saveConfigAndReload();
                refresh();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.thermalLimit = (g_cfg.thermalLimit >= 75) ? 50 : (g_cfg.thermalLimit + 1);
                saveConfigAndReload();
                refresh();
                return true;
            }
            if (keys & HidNpadButton_X) {
                triggerLiveTest("thermal");
                lastTestMsg = tr("Тест перегрева запущен", "Thermal alert test sent");
                return true;
            }
            return false;
        });

        list->addItem(chargeItem);
        list->addItem(homeItem);
        list->addItem(capItem);
        list->addItem(wakeItem);
        list->addItem(lowBatItem);
        list->addItem(thermItem);
        list->addItem(limitItem);

        auto hint = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            const char* txt = lastTestMsg.empty()
                ? tr("Нажми X на пункте для теста на диоде", "Press X on a trigger for live LED test")
                : lastTestMsg.c_str();
            r->drawString(txt, false, x + 10, y + 26, 15, r->a(rgba4(0, 14, 15, 15)));
        });
        list->addItem(hint, 40);

        refresh();
        frame->setContent(list);
        return frame;
    }
};

// ============================================================================
// Submenu 2: Adaptive Brightness & Quiet Hours
// ============================================================================
class GuiAdaptive : public tsl::Gui {
private:
    tsl::elm::ListItem* autoDimItem = nullptr;
    tsl::elm::ListItem* quietItem   = nullptr;
    tsl::elm::ListItem* startItem   = nullptr;
    tsl::elm::ListItem* endItem     = nullptr;

    void refresh() {
        if (autoDimItem) autoDimItem->setValue(onOffText(g_cfg.autoDim));
        if (quietItem)   quietItem->setValue(onOffText(g_cfg.quietEnabled));
        char buf[24];
        if (startItem) {
            std::snprintf(buf, sizeof(buf), "< %02d:00 >", g_cfg.quietStart);
            startItem->setValue(buf);
        }
        if (endItem) {
            std::snprintf(buf, sizeof(buf), "< %02d:00 >", g_cfg.quietEnd);
            endItem->setValue(buf);
        }
    }

public:
    virtual tsl::elm::Element* createUI() override {
        auto frame = new tsl::elm::OverlayFrame(tr("Яркость и сон", "Adaptive & Quiet"), "Lite-LED+ v" APP_VERSION);
        auto list = new tsl::elm::List();

        autoDimItem = new tsl::elm::ListItem(tr("Яркость от экрана", "Match Screen Backlight"), "");
        autoDimItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_A | HidNpadButton_Left | HidNpadButton_Right)) {
                g_cfg.autoDim = g_cfg.autoDim ? 0 : 1;
                saveConfigAndReload();
                refresh();
                return true;
            }
            return false;
        });

        quietItem = new tsl::elm::ListItem(tr("Тихие часы (ночь)", "Quiet Hours"), "");
        quietItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_A | HidNpadButton_Left | HidNpadButton_Right)) {
                g_cfg.quietEnabled = g_cfg.quietEnabled ? 0 : 1;
                saveConfigAndReload();
                refresh();
                return true;
            }
            return false;
        });

        startItem = new tsl::elm::ListItem(tr("Начало тихих часов", "Quiet Start"), "");
        startItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.quietStart = (g_cfg.quietStart + 23) % 24;
                saveConfigAndReload();
                refresh();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.quietStart = (g_cfg.quietStart + 1) % 24;
                saveConfigAndReload();
                refresh();
                return true;
            }
            return false;
        });

        endItem = new tsl::elm::ListItem(tr("Конец тихих часов", "Quiet End"), "");
        endItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.quietEnd = (g_cfg.quietEnd + 23) % 24;
                saveConfigAndReload();
                refresh();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.quietEnd = (g_cfg.quietEnd + 1) % 24;
                saveConfigAndReload();
                refresh();
                return true;
            }
            return false;
        });

        list->addItem(autoDimItem);
        list->addItem(quietItem);
        list->addItem(startItem);
        list->addItem(endItem);

        auto status = new tsl::elm::CustomDrawer([](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            int hh = 0, mm = 0;
            bool hasClk = getLocalClock(hh, mm);
            float bl = 1.0f;
            if (g_lblReady) lblGetCurrentBrightnessSetting(&bl);
            int blPct = clampInt(static_cast<int>(bl * 100.0f + 0.5f), 0, 100);

            char line1[80];
            if (hasClk) {
                std::snprintf(line1, sizeof(line1), "%s %02d:%02d  •  %s %d%%",
                              tr("Время:", "Clock:"), hh, mm,
                              tr("Экран:", "Screen:"), blPct);
            } else {
                std::snprintf(line1, sizeof(line1), "%s %d%%", tr("Яркость экрана:", "Screen:"), blPct);
            }
            const char* qState = isQuietActiveNow()
                ? tr("Ночной режим СЕЙЧАС АКТИВЕН (диод приглушён)", "Quiet Hours ACTIVE now (LED dimmed)")
                : tr("Ночной режим не активен", "Quiet Hours inactive");
            r->drawString(line1, false, x + 10, y + 24, 16, r->a(0xFFFF));
            r->drawString(qState, false, x + 10, y + 48, 15, r->a(0xFAAA));
        });
        list->addItem(status, 64);

        refresh();
        frame->setContent(list);
        return frame;
    }
};

// ============================================================================
// Submenu 3: Per-Game Profiles
// ============================================================================
class GuiGames : public tsl::Gui {
private:
    u64 currentTid = 0;
    tsl::elm::ListItem* muteItem  = nullptr;
    tsl::elm::ListItem* curItem   = nullptr;
    tsl::elm::ListItem* clearItem = nullptr;

    void refresh() {
        if (muteItem) muteItem->setValue(onOffText(g_cfg.gameMute));
        if (curItem) {
            int m = findGameMode(currentTid);
            if (m < 0) curItem->setValue(tr("< Общий >", "< Global >"));
            else curItem->setValue(std::string("< ") + modeName(m) + " >");
        }
        if (clearItem) {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "(%d)", g_gameCount);
            clearItem->setValue(buf);
        }
    }

public:
    virtual tsl::elm::Element* createUI() override {
        currentTid = getCurrentGameTid();

        auto frame = new tsl::elm::OverlayFrame(tr("Профили игр", "Game Profiles"), "Lite-LED+ v" APP_VERSION);
        auto list = new tsl::elm::List();

        muteItem = new tsl::elm::ListItem(tr("Гасить фон в играх", "Mute Ambient in Games"), "");
        muteItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_A | HidNpadButton_Left | HidNpadButton_Right)) {
                g_cfg.gameMute = g_cfg.gameMute ? 0 : 1;
                saveConfigAndReload();
                refresh();
                return true;
            }
            return false;
        });
        list->addItem(muteItem);

        list->addItem(new tsl::elm::CategoryHeader(tr("Текущая игра", "Running Game"), true));

        if (currentTid != 0) {
            char tidLabel[40];
            std::snprintf(tidLabel, sizeof(tidLabel), "TID %016llX", static_cast<unsigned long long>(currentTid));
            curItem = new tsl::elm::ListItem(tidLabel, "");
            curItem->setClickListener([this](u64 keys) {
                int m = findGameMode(currentTid); // -1 = global, 0..6 = mode
                if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                    m = (m < 0) ? (kModeCount - 1) : (m - 1);
                    setGameMode(currentTid, m);
                    refresh();
                    return true;
                }
                if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                    m = (m >= kModeCount - 1) ? -1 : (m + 1);
                    setGameMode(currentTid, m);
                    refresh();
                    return true;
                }
                return false;
            });
            list->addItem(curItem);
        } else {
            auto info = new tsl::elm::CustomDrawer([](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
                r->drawString(tr("Игра не запущена (меню HOME)", "No game running (HOME menu)"),
                              false, x + 10, y + 24, 16, r->a(0xFFFF));
                r->drawString(tr("Открой оверлей в игре для привязки", "Open inside a game to bind profile"),
                              false, x + 10, y + 46, 14, r->a(0xFAAA));
            });
            list->addItem(info, 60);
        }

        clearItem = new tsl::elm::ListItem(tr("Сбросить профили игр", "Clear Saved Games"), "");
        clearItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                g_gameCount = 0;
                saveGamesAndReload();
                refresh();
                return true;
            }
            return false;
        });
        list->addItem(clearItem);

        refresh();
        frame->setContent(list);
        return frame;
    }
};

// ============================================================================
// Main Screen: Live Oscilloscope + Controls + Submenus (Zero Scroll)
// ============================================================================
class GuiMain : public tsl::Gui {
private:
    static constexpr int kWaveSamples = 60;
    u8   waveHist[kWaveSamples] = {0};
    int  waveHead     = 0;
    u32  simPhaseAcc  = 0;
    u32  simRng       = 0x2468ACE1U;
    u8   currentWave  = 0;

    u32  battPct      = 0;
    bool isCharging   = false;
    int  socTempC     = -1;
    u64  runningTid   = 0;
    u32  pollCounter  = 0;

    tsl::elm::ListItem* modeItem   = nullptr;
    tsl::elm::ListItem* brightItem = nullptr;
    tsl::elm::ListItem* speedItem  = nullptr;

    void pollTelemetry() {
        if (g_psmReady) {
            psmGetBatteryChargePercentage(&battPct);
            PsmChargerType ch = PsmChargerType_Unconnected;
            if (R_SUCCEEDED(psmGetChargerType(&ch))) {
                isCharging = (ch != PsmChargerType_Unconnected);
            }
        }
        socTempC = readSocTempC();
        runningTid = getCurrentGameTid();
    }

    int effectivePreviewMode() const {
        int gm = findGameMode(runningTid);
        if (gm >= 0) return gm;
        if (g_cfg.gameMute && runningTid != 0) return 6;
        return g_cfg.mode;
    }

    u8 evalPreviewWave() {
        int eff = effectivePreviewMode();
        u32 p = (simPhaseAcc / 1000U) % 1000U;
        u8 raw = 0;

        if (g_cfg.trigThermal && socTempC >= g_cfg.thermalLimit) {
            raw = ((p < 70) || (p >= 140 && p < 210) || (p >= 280 && p < 350)) ? 255 : 0;
            return raw;
        }

        if (eff == 0) { // Smart
            if (g_cfg.trigLowBat && !isCharging && battPct <= 15) {
                eff = 3; // Heartbeat
            } else if (g_cfg.trigCharge && isCharging) {
                eff = (battPct >= 100) ? 1 : 2;
            } else {
                eff = 6; // Standby off
            }
        }

        switch (eff) {
            case 1: raw = 255; break;
            case 2: raw = kBreatheLut[((p * 64U) / 1000U) & 63U]; break;
            case 3:
                if (p < 90) raw = static_cast<u8>((p * 255U) / 90U);
                else if (p < 180) raw = static_cast<u8>(255U - ((p - 90U) * 215U) / 90U);
                else if (p < 270) raw = static_cast<u8>(40U + ((p - 180U) * 165U) / 90U);
                else if (p < 440) raw = static_cast<u8>(205U - ((p - 270U) * 205U) / 170U);
                else raw = 0;
                break;
            case 4: {
                simRng = simRng * 1664525U + 1013904223U;
                u32 r = (simRng >> 16) & 0xFFU;
                if (r < 12) raw = 20;
                else if (r < 28) raw = 100;
                else if (r > 246) raw = 255;
                else raw = 205;
                break;
            }
            case 5:
                if (p < 60) raw = static_cast<u8>((p * 255U) / 60U);
                else {
                    u32 rem = 1000U - p;
                    u32 n = (rem * 255U) / 940U;
                    raw = static_cast<u8>(((n * n) / 255U) * n / 255U);
                }
                break;
            default: raw = 0; break;
        }
        return static_cast<u8>((static_cast<u32>(raw) * static_cast<u32>(g_cfg.brightness)) / 100U);
    }

    void refreshItems() {
        if (modeItem) {
            modeItem->setValue(std::string("< ") + modeName(g_cfg.mode) + " >");
        }
        char buf[24];
        if (brightItem) {
            std::snprintf(buf, sizeof(buf), "< %d%% >", g_cfg.brightness);
            brightItem->setValue(buf);
        }
        if (speedItem) {
            std::snprintf(buf, sizeof(buf), "< %d.%02dx >", g_cfg.speed / 100, g_cfg.speed % 100);
            speedItem->setValue(buf);
        }
    }

public:
    virtual tsl::elm::Element* createUI() override {
        loadConfig();
        pollTelemetry();

        auto frame = new tsl::elm::OverlayFrame("Lite-LED+", "v" APP_VERSION);
        auto list = new tsl::elm::List();

        // Live Oscilloscope + Virtual LED + Telemetry Card (112px)
        auto scopeCard = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            // Card glass backdrop
            r->drawRect(x + 2, y + 2, w - 4, h - 4, r->a(rgba4(0, 0, 0, 6)));

            // Left vertical reactive accent bar
            u8 glowA = static_cast<u8>(3 + (currentWave * 12) / 255);
            r->drawRect(x + 2, y + 2, 3, h - 4, r->a(rgba4(0, 14, 15, glowA)));

            // Virtual HOME LED indicator (left column)
            s32 ledX = x + 16;
            s32 ledY = y + 14;
            r->drawRect(ledX, ledY, 40, 40, r->a(rgba4(3, 3, 4, 11)));
            if (currentWave > 4) {
                u8 haloA = static_cast<u8>(2 + (currentWave * 9) / 255);
                u8 coreA = static_cast<u8>(4 + (currentWave * 11) / 255);
                r->drawRect(ledX + 4,  ledY + 4,  32, 32, r->a(rgba4(0, 12, 15, haloA)));
                r->drawRect(ledX + 10, ledY + 10, 20, 20, r->a(rgba4(8, 15, 15, coreA)));
            } else {
                r->drawRect(ledX + 10, ledY + 10, 20, 20, r->a(rgba4(1, 2, 2, 10)));
            }

            char pctBuf[16];
            int dispPct = (currentWave * 100) / 255;
            if (dispPct > 0) std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", dispPct);
            else std::snprintf(pctBuf, sizeof(pctBuf), "OFF");
            r->drawString(pctBuf, false, ledX + 5, ledY + 56, 13, r->a(rgba4(11, 14, 15, 14)));

            // Oscilloscope area (right side)
            s32 gx = x + 68;
            s32 gy = y + 12;
            s32 gw = w - 80;
            s32 gh = 56;
            r->drawRect(gx, gy, gw, gh, r->a(rgba4(1, 1, 2, 8)));
            // Subtle midline & baseline
            r->drawRect(gx, gy + gh / 2, gw, 1, r->a(rgba4(5, 6, 7, 5)));
            r->drawRect(gx, gy + gh - 1, gw, 1, r->a(rgba4(5, 7, 8, 8)));

            s32 step = gw / kWaveSamples;
            if (step < 2) step = 2;
            s32 barW = (step >= 4) ? (step - 1) : step;
            for (int i = 0; i < kWaveSamples; i++) {
                int idx = (waveHead + i) % kWaveSamples;
                u8 val = waveHist[idx];
                s32 bh = (static_cast<s32>(val) * (gh - 6)) / 255;
                s32 bx = gx + i * step;
                if (bx + barW > gx + gw) break;
                if (bh > 0) {
                    s32 by = gy + gh - 2 - bh;
                    r->drawRect(bx, by, barW, bh, r->a(rgba4(0, 12, 14, 6)));
                    r->drawRect(bx, by, barW, 2,  r->a(rgba4(4, 15, 15, 15)));
                }
            }

            // Bottom live telemetry bar
            char statusLine[96];
            const char* pwrStr = isCharging
                ? (battPct >= 100 ? tr("Заряжен", "Full") : tr("Зарядка", "Charging"))
                : tr("Батарея", "Battery");

            bool hot = (g_cfg.trigThermal && socTempC >= g_cfg.thermalLimit);
            if (socTempC > 0) {
                std::snprintf(statusLine, sizeof(statusLine), "%u%% • %s • %d°C%s%s",
                              battPct, pwrStr, socTempC,
                              isQuietActiveNow() ? tr(" • Ночь", " • Quiet") : "",
                              (findGameMode(runningTid) >= 0) ? tr(" • Игра", " • Game") : "");
            } else {
                std::snprintf(statusLine, sizeof(statusLine), "%u%% • %s%s",
                              battPct, pwrStr,
                              isQuietActiveNow() ? tr(" • Ночь", " • Quiet") : "");
            }
            u16 txtCol = hot ? rgba4(15, 5, 4, 15) : rgba4(15, 15, 15, 15);
            r->drawString(statusLine, false, x + 14, y + 96, 15, r->a(txtCol));
        });
        list->addItem(scopeCard, 112);

        // Main Controls
        modeItem = new tsl::elm::ListItem(tr("Режим", "Effect Mode"), "");
        modeItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.mode = (g_cfg.mode + kModeCount - 1) % kModeCount;
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.mode = (g_cfg.mode + 1) % kModeCount;
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            return false;
        });

        brightItem = new tsl::elm::ListItem(tr("Яркость", "Brightness"), "");
        brightItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.brightness = (g_cfg.brightness <= 5) ? 100 : clampInt(g_cfg.brightness - 5, 5, 100);
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.brightness = (g_cfg.brightness >= 100) ? 5 : clampInt(g_cfg.brightness + 5, 5, 100);
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            return false;
        });

        speedItem = new tsl::elm::ListItem(tr("Скорость", "Speed"), "");
        speedItem->setClickListener([this](u64 keys) {
            if (keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) {
                g_cfg.speed = (g_cfg.speed <= 50) ? 300 : clampInt(g_cfg.speed - 25, 50, 300);
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            if (keys & (HidNpadButton_Right | HidNpadButton_StickLRight | HidNpadButton_A)) {
                g_cfg.speed = (g_cfg.speed >= 300) ? 50 : clampInt(g_cfg.speed + 25, 50, 300);
                saveConfigAndReload();
                refreshItems();
                return true;
            }
            return false;
        });

        auto triggersItem = new tsl::elm::ListItem(tr("Умные триггеры", "Smart Triggers"), ">");
        triggersItem->setClickListener([](u64 keys) {
            if (keys & HidNpadButton_A) {
                tsl::changeTo<GuiTriggers>();
                return true;
            }
            return false;
        });

        auto adaptiveItem = new tsl::elm::ListItem(tr("Яркость и тихие часы", "Adaptive & Quiet"), ">");
        adaptiveItem->setClickListener([](u64 keys) {
            if (keys & HidNpadButton_A) {
                tsl::changeTo<GuiAdaptive>();
                return true;
            }
            return false;
        });

        auto gamesItem = new tsl::elm::ListItem(tr("Профили игр", "Game Profiles"), ">");
        gamesItem->setClickListener([](u64 keys) {
            if (keys & HidNpadButton_A) {
                tsl::changeTo<GuiGames>();
                return true;
            }
            return false;
        });

        list->addItem(modeItem);
        list->addItem(brightItem);
        list->addItem(speedItem);
        list->addItem(triggersItem);
        list->addItem(adaptiveItem);
        list->addItem(gamesItem);

        refreshItems();
        frame->setContent(list);
        return frame;
    }

    virtual void update() override {
        // Advance oscilloscope simulation (~60 FPS -> ~8.3ms phase step * speed)
        u32 spd = static_cast<u32>(g_cfg.speed);
        simPhaseAcc = (simPhaseAcc + spd * 83U) % 1000000U;
        currentWave = evalPreviewWave();
        waveHist[waveHead] = currentWave;
        waveHead = (waveHead + 1) % kWaveSamples;

        if (++pollCounter >= 60) {
            pollCounter = 0;
            pollTelemetry();
        }
    }
};

class OverlayLiteLed : public tsl::Overlay {
public:
    virtual void initServices() override {
        fsdevMountSdmc();

        if (R_SUCCEEDED(setInitialize())) {
            u64 langCode = 0;
            SetLanguage lang = SetLanguage_ENUS;
            if (R_SUCCEEDED(setGetSystemLanguage(&langCode)) &&
                R_SUCCEEDED(setMakeLanguage(langCode, &lang))) {
                g_isRu = (lang == SetLanguage_RU);
            }
            setExit();
        }

        if (R_SUCCEEDED(psmInitialize()))  g_psmReady  = true;
        if (R_SUCCEEDED(lblInitialize()))  g_lblReady  = true;
        if (R_SUCCEEDED(timeInitialize())) g_timeReady = true;
        if (R_SUCCEEDED(tsInitialize()))   g_tsReady   = true;

        if (R_SUCCEEDED(i2cInitialize())) {
            if (R_SUCCEEDED(i2cOpenSession(&g_tmp451, I2cDevice_Tmp451))) {
                g_i2cReady = true;
                u8 reg = 0x03, val = 0;
                if (R_SUCCEEDED(i2csessionSendAuto(&g_tmp451, &reg, 1, I2cTransactionOption_All)) &&
                    R_SUCCEEDED(i2csessionReceiveAuto(&g_tmp451, &val, 1, I2cTransactionOption_All))) {
                    g_tmp451Ext = (val & 0x04) != 0;
                }
            } else {
                i2cExit();
            }
        }

        if (R_SUCCEEDED(pmdmntInitialize())) {
            if (R_SUCCEEDED(pminfoInitialize())) g_pmReady = true;
            else pmdmntExit();
        }
    }

    virtual void exitServices() override {
        if (g_pmReady)   { pminfoExit(); pmdmntExit(); g_pmReady = false; }
        if (g_i2cReady)  { i2csessionClose(&g_tmp451); i2cExit(); g_i2cReady = false; }
        if (g_tsReady)   { tsExit();   g_tsReady = false; }
        if (g_timeReady) { timeExit(); g_timeReady = false; }
        if (g_lblReady)  { lblExit();  g_lblReady = false; }
        if (g_psmReady)  { psmExit();  g_psmReady = false; }
        fsdevUnmountDevice("sdmc");
    }

    virtual std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return initially<GuiMain>();
    }
};

int main(int argc, char** argv) {
    return tsl::loop<OverlayLiteLed>(argc, argv);
}
