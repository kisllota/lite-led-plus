#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <switch.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>

#define INNER_HEAP_SIZE 0x80000

#define LITE_DEVICE_CODE 0x35000065U
#define LITE_GPIO_ACCESS_MODE 3U

#define LITE_THREAD_STACK_SIZE 0x4000
#define LITE_TICK_NS 2000000ULL       // 2 ms (500 Hz Delta-Sigma PWM)
#define LITE_IDLE_TICK_NS 50000000ULL // 50 ms idle sleep when static

#define CONFIG_DIR  "sdmc:/config/lite-led"
#define CONFIG_PATH "sdmc:/config/lite-led/config.ini"
#define GAMES_PATH  "sdmc:/config/lite-led/games.ini"
#define RELOAD_PATH "sdmc:/config/lite-led/reload"
#define TEST_PATH   "sdmc:/config/lite-led/test"
#define LEGACY_TYPE "sdmc:/config/lite-led/type"
#define LEGACY_RST  "sdmc:/config/lite-led/reset"
#define LOG_PATH    "sdmc:/config/lite-led/daemon.log"

#define MAX_GAME_PROFILES 32

typedef enum {
    ProfileMode_Smart = 0,
    ProfileMode_Solid,
    ProfileMode_Breathe,
    ProfileMode_Heartbeat,
    ProfileMode_Glitch,
    ProfileMode_Comet,
    ProfileMode_Off,
    ProfileMode_Count
} ProfileMode;

typedef enum {
    Anim_Off = 0,
    Anim_Solid,
    Anim_Breathe,
    Anim_Heartbeat,
    Anim_Glitch,
    Anim_Comet,
    Anim_ThermalAlert,
    Anim_ShutterFlash
} AnimType;

typedef struct {
    int mode;
    int brightness;    // 5..100
    int speed;         // 50..300 (100 = 1.00x)
    int autoDim;       // 0/1
    int gameMute;      // 0/1
    int trigCharge;    // 0/1
    int trigHome;      // 0/1
    int trigCapture;   // 0/1
    int trigWake;      // 0/1
    int trigLowBat;    // 0/1
    int trigThermal;   // 0/1
    int thermalLimit;  // 50..75 C
    int quietEnabled;  // 0/1
    int quietStart;    // 0..23
    int quietEnd;      // 0..23
} LiteConfig;

typedef struct {
    u64 titleId;
    int mode;
} GameProfile;

// Perceptual gamma LUT (gamma ~2.2, non-zero floor for 1..255)
static const u8 kGammaLut[256] = {
      0,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,
      1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  1,  2,  2,  2,  2,  2,
      2,  3,  3,  3,  3,  3,  4,  4,  4,  4,  5,  5,  5,  6,  6,  6,
      7,  7,  7,  8,  8,  8,  9,  9, 10, 10, 10, 11, 11, 12, 12, 13,
     13, 14, 14, 15, 15, 16, 16, 17, 17, 18, 19, 19, 20, 20, 21, 22,
     22, 23, 24, 24, 25, 26, 26, 27, 28, 29, 29, 30, 31, 32, 32, 33,
     34, 35, 36, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 45, 46, 47,
     48, 49, 50, 51, 52, 53, 55, 56, 57, 58, 59, 60, 61, 62, 63, 65,
     66, 67, 68, 69, 71, 72, 73, 74, 76, 77, 78, 80, 81, 82, 84, 85,
     86, 88, 89, 91, 92, 93, 95, 96, 98, 99,101,102,104,105,107,109,
    110,112,113,115,117,118,120,121,123,125,127,128,130,132,133,135,
    137,139,140,142,144,146,148,150,151,153,155,157,159,161,163,165,
    167,169,171,173,175,177,179,181,183,185,187,189,191,193,195,197,
    199,202,204,206,208,210,213,215,217,219,222,224,226,228,231,233,
    235,238,240,243,245,247,250,252,255,255,255,255,255,255,255,255,
    255,255,255,255,255,255,255,255,255,255,255,255,255,255,255,255
};

// Raised cosine table: (1 - cos(2*pi*i/64)) / 2 * 255
static const u8 kBreatheLut[64] = {
      0,  1,  2,  5, 10, 15, 22, 30, 39, 49, 60, 71, 84, 97,110,124,
    137,150,164,177,189,200,211,221,230,237,244,249,253,254,255,255,
    255,254,253,249,244,237,230,221,211,200,189,177,164,150,137,124,
    110, 97, 84, 71, 60, 49, 39, 30, 22, 15, 10,  5,  2,  1,  0,  0
};

static bool g_running = true;
static bool g_isLite = false;
static bool g_lblReady = false;
static bool g_timeReady = false;
static bool g_tsReady = false;
static bool g_i2cReady = false;
static bool g_tmp451Extended = false;
static bool g_pmReady = false;

static I2cSession g_tmp451;

static GpioPadSession g_gpioSession;
static bool g_gpioReady = false;

static Thread g_pwmThread;
static bool g_pwmThreadStarted = false;
static volatile bool g_pwmRunning = false;
static volatile bool g_gpioReinitReq = false;
static volatile u32 g_animType = Anim_Off;
static volatile u8 g_animBrightness = 0; // perceptual 0..255
static volatile u32 g_animSpeedPct = 100;
static volatile bool g_animResetPhase = false;

static Event g_homeEvent;
static bool g_homeEventReady = false;

static LiteConfig g_cfg;
static GameProfile g_gameProfiles[MAX_GAME_PROFILES];
static int g_gameProfileCount = 0;

static void logDebug(const char* fmt, ...) {
    FILE* f = fopen(LOG_PATH, "a");
    if (!f) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(f, fmt, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

static int clampInt(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void setDefaultConfig(void) {
    g_cfg.mode = ProfileMode_Smart;
    g_cfg.brightness = 80;
    g_cfg.speed = 100;
    g_cfg.autoDim = 1;
    g_cfg.gameMute = 0;
    g_cfg.trigCharge = 1;
    g_cfg.trigHome = 1;
    g_cfg.trigCapture = 1;
    g_cfg.trigWake = 1;
    g_cfg.trigLowBat = 1;
    g_cfg.trigThermal = 1;
    g_cfg.thermalLimit = 62;
    g_cfg.quietEnabled = 0;
    g_cfg.quietStart = 23;
    g_cfg.quietEnd = 7;
}

static void saveConfigToFile(void) {
    FILE* f = fopen(CONFIG_PATH, "w");
    if (!f) return;
    fprintf(f, "mode=%d\n", g_cfg.mode);
    fprintf(f, "brightness=%d\n", g_cfg.brightness);
    fprintf(f, "speed=%d\n", g_cfg.speed);
    fprintf(f, "auto_dim=%d\n", g_cfg.autoDim);
    fprintf(f, "game_mute=%d\n", g_cfg.gameMute);
    fprintf(f, "trig_charge=%d\n", g_cfg.trigCharge);
    fprintf(f, "trig_home=%d\n", g_cfg.trigHome);
    fprintf(f, "trig_capture=%d\n", g_cfg.trigCapture);
    fprintf(f, "trig_wake=%d\n", g_cfg.trigWake);
    fprintf(f, "trig_lowbat=%d\n", g_cfg.trigLowBat);
    fprintf(f, "trig_thermal=%d\n", g_cfg.trigThermal);
    fprintf(f, "thermal_limit=%d\n", g_cfg.thermalLimit);
    fprintf(f, "quiet_enabled=%d\n", g_cfg.quietEnabled);
    fprintf(f, "quiet_start=%d\n", g_cfg.quietStart);
    fprintf(f, "quiet_end=%d\n", g_cfg.quietEnd);
    fclose(f);
}

static void loadGamesFile(void) {
    g_gameProfileCount = 0;
    FILE* f = fopen(GAMES_PATH, "r");
    if (!f) return;

    char line[96];
    while (fgets(line, sizeof(line), f) && g_gameProfileCount < MAX_GAME_PROFILES) {
        unsigned long long tid = 0;
        int mode = 0;
        if (sscanf(line, "%llx=%d", &tid, &mode) == 2) {
            if (tid != 0 && mode >= 0 && mode < ProfileMode_Count) {
                g_gameProfiles[g_gameProfileCount].titleId = (u64)tid;
                g_gameProfiles[g_gameProfileCount].mode = mode;
                g_gameProfileCount++;
            }
        }
    }
    fclose(f);
}

static void loadConfigFromFile(void) {
    setDefaultConfig();

    FILE* f = fopen(CONFIG_PATH, "r");
    if (!f) {
        // Migrate legacy v1 "type" file if present
        FILE* old = fopen(LEGACY_TYPE, "r");
        if (old) {
            char buf[64];
            if (fgets(buf, sizeof(buf), old)) {
                buf[strcspn(buf, "\r\n")] = 0;
                if (strcmp(buf, "solid") == 0) { g_cfg.mode = ProfileMode_Solid; g_cfg.brightness = 100; }
                else if (strcmp(buf, "dim") == 0) { g_cfg.mode = ProfileMode_Solid; g_cfg.brightness = 35; }
                else if (strcmp(buf, "fade") == 0) { g_cfg.mode = ProfileMode_Breathe; }
                else if (strcmp(buf, "off") == 0) { g_cfg.mode = ProfileMode_Off; }
            }
            fclose(old);
        }
        saveConfigToFile();
        loadGamesFile();
        return;
    }

    char line[96];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* k = line;
        int v = atoi(eq + 1);

        if (strcmp(k, "mode") == 0) g_cfg.mode = clampInt(v, 0, ProfileMode_Count - 1);
        else if (strcmp(k, "brightness") == 0) g_cfg.brightness = clampInt(v, 5, 100);
        else if (strcmp(k, "speed") == 0) g_cfg.speed = clampInt(v, 50, 300);
        else if (strcmp(k, "auto_dim") == 0) g_cfg.autoDim = v ? 1 : 0;
        else if (strcmp(k, "game_mute") == 0) g_cfg.gameMute = v ? 1 : 0;
        else if (strcmp(k, "trig_charge") == 0) g_cfg.trigCharge = v ? 1 : 0;
        else if (strcmp(k, "trig_home") == 0) g_cfg.trigHome = v ? 1 : 0;
        else if (strcmp(k, "trig_capture") == 0) g_cfg.trigCapture = v ? 1 : 0;
        else if (strcmp(k, "trig_wake") == 0) g_cfg.trigWake = v ? 1 : 0;
        else if (strcmp(k, "trig_lowbat") == 0) g_cfg.trigLowBat = v ? 1 : 0;
        else if (strcmp(k, "trig_thermal") == 0) g_cfg.trigThermal = v ? 1 : 0;
        else if (strcmp(k, "thermal_limit") == 0) g_cfg.thermalLimit = clampInt(v, 50, 75);
        else if (strcmp(k, "quiet_enabled") == 0) g_cfg.quietEnabled = v ? 1 : 0;
        else if (strcmp(k, "quiet_start") == 0) g_cfg.quietStart = clampInt(v, 0, 23);
        else if (strcmp(k, "quiet_end") == 0) g_cfg.quietEnd = clampInt(v, 0, 23);
    }
    fclose(f);
    loadGamesFile();
}

static int findGameOverrideMode(u64 tid) {
    if (tid == 0) return -1;
    for (int i = 0; i < g_gameProfileCount; i++) {
        if (g_gameProfiles[i].titleId == tid) return g_gameProfiles[i].mode;
    }
    return -1;
}

static bool isQuietHourNow(void) {
    if (!g_cfg.quietEnabled || !g_timeReady) return false;
    if (g_cfg.quietStart == g_cfg.quietEnd) return false;

    u64 posixTs = 0;
    if (R_FAILED(timeGetCurrentTime(TimeType_UserSystemClock, &posixTs))) return false;
    TimeCalendarTime cal;
    if (R_FAILED(timeToCalendarTimeWithMyRule(posixTs, &cal, NULL))) return false;

    int h = (int)cal.hour;
    if (g_cfg.quietStart < g_cfg.quietEnd) {
        return (h >= g_cfg.quietStart && h < g_cfg.quietEnd);
    }
    return (h >= g_cfg.quietStart || h < g_cfg.quietEnd);
}

static int readSocTempC(void) {
    if (g_tsReady) {
        s32 t = 0;
        if (R_SUCCEEDED(tsGetTemperature(TsLocation_Internal, &t)) && t >= 5 && t <= 105) {
            return (int)t;
        }
    }
    if (g_i2cReady) {
        u8 reg = 0x01; // TMP451 remote (SoC) integer register
        u8 val = 0;
        if (R_SUCCEEDED(i2cSessionSendAuto(&g_tmp451, &reg, 1, I2cTransactionOption_All)) &&
            R_SUCCEEDED(i2cSessionReceiveAuto(&g_tmp451, &val, 1, I2cTransactionOption_All))) {
            int t = g_tmp451Extended ? ((int)val - 64) : (int)val;
            if (t >= 5 && t <= 105) return t;
        }
    }
    return -1;
}

static u64 getRunningGameTitleId(void) {
    if (!g_pmReady) return 0;
    u64 pid = 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid)) || pid == 0) return 0;
    u64 tid = 0;
    if (R_FAILED(pminfoGetProgramId(&tid, pid))) return 0;
    return tid;
}

#ifdef __cplusplus
extern "C" {
#endif

u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void __libnx_initheap(void) {
    static u8 inner_heap[INNER_HEAP_SIZE];
    extern void* fake_heap_start;
    extern void* fake_heap_end;
    fake_heap_start = inner_heap;
    fake_heap_end = inner_heap + sizeof(inner_heap);
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_SM));

    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        }
        SetSysProductModel model;
        if (R_SUCCEEDED(setsysGetProductModel(&model))) {
            g_isLite = (model == SetSysProductModel_Hoag);
        }
        setsysExit();
    }

    rc = hidInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_HID));

    rc = hidsysInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_HID));

    if (R_SUCCEEDED(hidsysActivateHomeButton())) {
        if (R_SUCCEEDED(hidsysAcquireHomeButtonEventHandle(&g_homeEvent, true))) {
            g_homeEventReady = true;
        }
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(MAKERESULT(Module_Libnx, LibnxError_InitFail_FS));

    rc = psmInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    if (R_SUCCEEDED(lblInitialize())) g_lblReady = true;
    if (R_SUCCEEDED(timeInitialize())) g_timeReady = true;
    if (R_SUCCEEDED(tsInitialize())) g_tsReady = true;

    if (R_SUCCEEDED(i2cInitialize())) {
        if (R_SUCCEEDED(i2cOpenSession(&g_tmp451, I2cDevice_Tmp451))) {
            g_i2cReady = true;
            u8 cfgReg = 0x03;
            u8 cfgVal = 0;
            if (R_SUCCEEDED(i2cSessionSendAuto(&g_tmp451, &cfgReg, 1, I2cTransactionOption_All)) &&
                R_SUCCEEDED(i2cSessionReceiveAuto(&g_tmp451, &cfgVal, 1, I2cTransactionOption_All))) {
                g_tmp451Extended = (cfgVal & 0x04) != 0;
            }
        } else {
            i2cExit();
        }
    }

    if (R_SUCCEEDED(pmdmntInitialize())) {
        if (R_SUCCEEDED(pminfoInitialize())) {
            g_pmReady = true;
        } else {
            pmdmntExit();
        }
    }

    if (g_isLite) {
        gpioInitialize();
    }

    fsdevMountSdmc();
}

void __appExit(void) {
    g_running = false;

    if (g_homeEventReady) {
        eventClose(&g_homeEvent);
        g_homeEventReady = false;
    }

    if (g_pwmThreadStarted) {
        g_pwmRunning = false;
        threadWaitForExit(&g_pwmThread);
        threadClose(&g_pwmThread);
        g_pwmThreadStarted = false;
    }

    if (g_gpioReady) {
        gpioPadSetValue(&g_gpioSession, GpioValue_Low);
        gpioPadClose(&g_gpioSession);
        g_gpioReady = false;
    }

    if (g_pmReady) { pminfoExit(); pmdmntExit(); g_pmReady = false; }
    if (g_i2cReady) { i2cSessionClose(&g_tmp451); i2cExit(); g_i2cReady = false; }
    if (g_tsReady) { tsExit(); g_tsReady = false; }
    if (g_timeReady) { timeExit(); g_timeReady = false; }
    if (g_lblReady) { lblExit(); g_lblReady = false; }

    fsdevUnmountAll();
    if (g_isLite) gpioExit();
    hidsysExit();
    hidExit();
    fsExit();
    psmExit();
    smExit();
}

#ifdef __cplusplus
}
#endif

static Result initGpioBackend(void) {
    if (g_gpioReady) {
        gpioPadClose(&g_gpioSession);
        g_gpioReady = false;
    }

    Result rc = gpioOpenSession2(&g_gpioSession, LITE_DEVICE_CODE, LITE_GPIO_ACCESS_MODE);
    if (R_FAILED(rc)) return rc;

    rc = gpioPadSetDirection(&g_gpioSession, GpioDirection_Output);
    if (R_FAILED(rc)) { gpioPadClose(&g_gpioSession); return rc; }

    rc = gpioPadSetValue(&g_gpioSession, GpioValue_Low);
    if (R_FAILED(rc)) { gpioPadClose(&g_gpioSession); return rc; }

    g_gpioReady = true;
    return 0;
}

static void setGpioPin(bool on) {
    if (!g_gpioReady && R_FAILED(initGpioBackend())) return;
    Result rc = gpioPadSetValue(&g_gpioSession, on ? GpioValue_High : GpioValue_Low);
    if (R_FAILED(rc)) {
        initGpioBackend();
        if (g_gpioReady) {
            gpioPadSetValue(&g_gpioSession, on ? GpioValue_High : GpioValue_Low);
        }
    }
}

// Evaluates perceptual waveform intensity 0..255 at normalized phase 0..999
static u8 evalWaveform(AnimType anim, u32 phase1000, u32* rngState) {
    switch (anim) {
        case Anim_Off:
            return 0;

        case Anim_Solid:
            return 255;

        case Anim_Breathe: {
            u32 idx = (phase1000 * 64U) / 1000U;
            return kBreatheLut[idx & 63U];
        }

        case Anim_Heartbeat: {
            // Lub-Dub cardiology pulse
            if (phase1000 < 90) {
                return (u8)((phase1000 * 255U) / 90U);
            } else if (phase1000 < 180) {
                return (u8)(255U - ((phase1000 - 90U) * 215U) / 90U);
            } else if (phase1000 < 270) {
                return (u8)(40U + ((phase1000 - 180U) * 165U) / 90U);
            } else if (phase1000 < 440) {
                u32 t = phase1000 - 270U;
                return (u8)(205U - (t * 205U) / 170U);
            }
            return 0;
        }

        case Anim_Glitch: {
            // Cyber neon: steady glow with occasional micro-flickers & sparks
            *rngState = (*rngState * 1664525U) + 1013904223U;
            u32 r = (*rngState >> 16) & 0xFFU;
            if (r < 7) return 15;       // brief dropout
            if (r < 16) return 95;      // dim jitter
            if (r > 249) return 255;    // bright spark
            return 205;
        }

        case Anim_Comet: {
            // Instant flash + cubic tail decay
            if (phase1000 < 60) {
                return (u8)((phase1000 * 255U) / 60U);
            }
            u32 rem = 1000U - phase1000; // 940..0
            u32 norm = (rem * 255U) / 940U;
            u32 sq = (norm * norm) / 255U;
            return (u8)((sq * norm) / 255U);
        }

        case Anim_ThermalAlert: {
            // Urgent triple strobe burst + pause
            if ((phase1000 < 70) ||
                (phase1000 >= 140 && phase1000 < 210) ||
                (phase1000 >= 280 && phase1000 < 350)) {
                return 255;
            }
            return 0;
        }

        case Anim_ShutterFlash: {
            if (phase1000 < 250) return 255;
            u32 rem = 1000U - phase1000;
            return (u8)((rem * 255U) / 750U);
        }

        default:
            return 0;
    }
}

static void pwmThreadMain(void* arg) {
    (void)arg;
    u32 phaseAcc = 0; // fixed-point: 0 .. 1000000 (1000 * 1000)
    u32 dsAcc = 0;
    u32 rng = 0x1337C0DEU;
    u8 glitchHold = 205;
    u32 glitchTimer = 0;
    bool lastPin = false;

    while (g_pwmRunning) {
        if (g_gpioReinitReq) {
            g_gpioReinitReq = false;
            initGpioBackend();
            lastPin = false;
            dsAcc = 0;
        }

        if (g_animResetPhase) {
            g_animResetPhase = false;
            phaseAcc = 0;
        }

        AnimType anim = (AnimType)g_animType;
        u8 maxBright = g_animBrightness;
        u32 speedPct = g_animSpeedPct;
        if (speedPct < 25) speedPct = 25;

        u32 phase1000 = (phaseAcc / 1000U) % 1000U;
        u8 wave = 0;
        if (anim == Anim_Glitch) {
            // Update glitch state every ~24 ms (12 ticks) so eye sees clean flickers
            if (glitchTimer == 0) {
                glitchHold = evalWaveform(Anim_Glitch, phase1000, &rng);
                glitchTimer = 12;
            } else {
                glitchTimer--;
            }
            wave = glitchHold;
        } else {
            wave = evalWaveform(anim, phase1000, &rng);
        }

        u8 perceptual = (u8)(((u32)wave * (u32)maxBright) / 255U);
        u8 duty = kGammaLut[perceptual];

        bool nextPin = false;
        if (duty == 0) {
            nextPin = false;
            dsAcc = 0;
        } else if (duty >= 255) {
            nextPin = true;
            dsAcc = 0;
        } else {
            dsAcc += duty;
            if (dsAcc >= 255) {
                dsAcc -= 255;
                nextPin = true;
            }
        }

        if (nextPin != lastPin) {
            setGpioPin(nextPin);
            lastPin = nextPin;
        }

        // Advance phase: at speed=100%, full cycle = 2.0s (1000 ticks of 2ms -> +1000 per tick)
        u32 step = speedPct * 10U;
        phaseAcc = (phaseAcc + step) % 1000000U;

        bool isStatic = (anim == Anim_Off) ||
                        (anim == Anim_Solid && (duty == 0 || duty >= 255));
        svcSleepThread(isStatic ? LITE_IDLE_TICK_NS : LITE_TICK_NS);
    }

    setGpioPin(false);
    threadExit();
}

static void setAnim(AnimType anim, u8 brightness, u32 speedPct, bool resetPhase) {
    if (resetPhase) g_animResetPhase = true;
    g_animSpeedPct = speedPct;
    g_animBrightness = brightness;
    g_animType = (u32)anim;
}

static void startPwmThreadIfNeeded(void) {
    if (!g_isLite || g_pwmThreadStarted) return;
    if (R_FAILED(initGpioBackend())) return;

    Result rc = threadCreate(&g_pwmThread, pwmThreadMain, NULL, NULL, LITE_THREAD_STACK_SIZE, 0x26, 3);
    if (R_FAILED(rc)) return;

    g_pwmRunning = true;
    if (R_FAILED(threadStart(&g_pwmThread))) {
        g_pwmRunning = false;
        threadClose(&g_pwmThread);
        return;
    }
    g_pwmThreadStarted = true;
}

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);

    remove(LOG_PATH);
    logDebug("=== Lite-LED+ v2.0.0 Boot: lite=%d ts=%d i2c=%d pm=%d ===",
             g_isLite, g_tsReady, g_i2cReady, g_pmReady);

    loadConfigFromFile();
    startPwmThreadIfNeeded();

    int homeTicks = 0;
    int captureTicks = 0;
    int wakeStep = 0;
    int wakeStepTicks = 0;
    int testTicks = 0;
    int testKind = 0; // 1=home 2=capture 3=wake 4=lowbat 5=thermal

    u64 lastTick = armGetSystemTick();
    bool wasSleeping = false;
    u32 slowPollCounter = 0;

    int cachedTempC = -1;
    float cachedBacklight = 1.0f;
    bool cachedQuiet = false;
    u64 cachedTitleId = 0;
    u64 lastCaptureSample = 0;

    // Seed capture sampling number to avoid phantom trigger on boot
    {
        HidCaptureButtonState cs[4];
        size_t n = hidGetCaptureButtonStates(cs, 4);
        if (n > 0) lastCaptureSample = cs[0].sampling_number;
    }

    while (g_running) {
        // 1. Check config reload signal from overlay
        FILE* rf = fopen(RELOAD_PATH, "r");
        if (rf) {
            fclose(rf);
            remove(RELOAD_PATH);
            loadConfigFromFile();
        }
        // Backward compatibility with v1 reset trigger
        FILE* leg = fopen(LEGACY_RST, "r");
        if (leg) {
            fclose(leg);
            remove(LEGACY_RST);
            loadConfigFromFile();
        }

        // 2. Check live test trigger from overlay
        FILE* tf = fopen(TEST_PATH, "r");
        if (tf) {
            char tb[32] = {0};
            if (fgets(tb, sizeof(tb), tf)) {
                tb[strcspn(tb, "\r\n")] = 0;
                if (strcmp(tb, "home") == 0)         { testKind = 1; testTicks = 12; }
                else if (strcmp(tb, "capture") == 0) { testKind = 2; testTicks = 6; }
                else if (strcmp(tb, "wake") == 0)    { testKind = 3; wakeStep = 1; wakeStepTicks = 8; }
                else if (strcmp(tb, "lowbat") == 0)  { testKind = 4; testTicks = 28; }
                else if (strcmp(tb, "thermal") == 0) { testKind = 5; testTicks = 28; }
            }
            fclose(tf);
            remove(TEST_PATH);
        }

        // 3. Slow telemetry polling (every ~1.0s)
        if (slowPollCounter == 0) {
            cachedTempC = readSocTempC();
            cachedQuiet = isQuietHourNow();
            cachedTitleId = getRunningGameTitleId();
            if (g_lblReady) {
                float bl = 1.0f;
                if (R_SUCCEEDED(lblGetCurrentBrightnessSetting(&bl))) {
                    if (bl < 0.0f) bl = 0.0f;
                    if (bl > 1.0f) bl = 1.0f;
                    cachedBacklight = bl;
                }
            }
            slowPollCounter = 10;
        } else {
            slowPollCounter--;
        }

        // 4. Screen backlight / SC7 wake detection
        bool screenOff = false;
        if (g_lblReady) {
            LblBacklightSwitchStatus blSt = LblBacklightSwitchStatus_Enabled;
            if (R_SUCCEEDED(lblGetBacklightSwitchStatus(&blSt))) {
                if (blSt == LblBacklightSwitchStatus_Disabled || blSt == LblBacklightSwitchStatus_Disabling) {
                    screenOff = true;
                }
            }
        }

        u64 nowTick = armGetSystemTick();
        u64 deltaNs = armTicksToNs(nowTick - lastTick);
        lastTick = nowTick;
        if (deltaNs > 1500000000ULL) {
            wasSleeping = true;
        }

        // Base scaled brightness
        int scaledPct = g_cfg.brightness;
        if (g_cfg.autoDim && !screenOff) {
            float mult = 0.25f + 0.75f * cachedBacklight;
            scaledPct = (int)(scaledPct * mult + 0.5f);
            if (scaledPct < 5) scaledPct = 5;
        }
        u8 baseBright = (u8)((scaledPct * 255) / 100);
        if (cachedQuiet && baseBright > 38) {
            baseBright = 38; // Soft night cap (~15%)
        }

        // Screen off behavior (keeps charging pulse alive during soft screen-off)
        if (screenOff) {
            wasSleeping = true;
            PsmChargerType charger = PsmChargerType_Unconnected;
            psmGetChargerType(&charger);
            if (g_cfg.trigCharge && charger != PsmChargerType_Unconnected && !cachedQuiet) {
                u32 pct = 0;
                psmGetBatteryChargePercentage(&pct);
                if (pct >= 100) {
                    setAnim(Anim_Solid, 75, 100, false);
                } else {
                    u32 spd = (pct < 30) ? 140 : (pct >= 80 ? 65 : 95);
                    setAnim(Anim_Breathe, 100, spd, false);
                }
            } else {
                setAnim(Anim_Off, 0, 100, false);
            }
            svcSleepThread(100000000ULL);
            continue;
        } else if (wasSleeping) {
            wasSleeping = false;
            g_gpioReinitReq = true;
            if (g_cfg.trigWake && !cachedQuiet) {
                wakeStep = 1;
                wakeStepTicks = 8;
            }
        }

        // 5. Capture & Home button detection
        bool homePressed = false;
        if (g_homeEventReady && R_SUCCEEDED(eventWait(&g_homeEvent, 0))) homePressed = true;
        HidHomeButtonState hs;
        if (hidGetHomeButtonStates(&hs, 1) > 0 && hs.buttons != 0) homePressed = true;
        if (homePressed && g_cfg.trigHome) {
            homeTicks = 8;
        }

        if (g_cfg.trigCapture) {
            HidCaptureButtonState cs[4];
            size_t cn = hidGetCaptureButtonStates(cs, 4);
            u64 newestSample = lastCaptureSample;
            bool capTriggered = false;
            for (size_t i = 0; i < cn; i++) {
                if (cs[i].sampling_number > lastCaptureSample) {
                    if (cs[i].sampling_number > newestSample) newestSample = cs[i].sampling_number;
                    if (cs[i].buttons != 0) capTriggered = true;
                }
            }
            lastCaptureSample = newestSample;
            if (capTriggered) {
                captureTicks = 4;
                g_animResetPhase = true;
            }
        }

        // 6. Priority Matrix Execution
        bool thermalHot = (g_cfg.trigThermal && cachedTempC >= g_cfg.thermalLimit);

        if (testTicks > 0) {
            testTicks--;
            if (testKind == 1)      setAnim(Anim_Solid, 140, 100, false);
            else if (testKind == 2) setAnim(Anim_ShutterFlash, 255, 300, false);
            else if (testKind == 4) setAnim(Anim_Heartbeat, 220, 140, false);
            else if (testKind == 5) setAnim(Anim_ThermalAlert, 255, 160, false);
            svcSleepThread(100000000ULL);
            continue;
        }

        if (thermalHot) {
            // P0: Thermal Guard overrides everything (safety first)
            setAnim(Anim_ThermalAlert, 255, 160, false);
        } else if (captureTicks > 0) {
            // P1: Camera shutter flash on screenshot
            captureTicks--;
            setAnim(Anim_ShutterFlash, 255, 300, false);
        } else if (homeTicks > 0) {
            // P2: Home button tactile pulse
            homeTicks--;
            wakeStep = 0;
            setAnim(Anim_Solid, baseBright < 90 ? 90 : baseBright, 100, false);
        } else if (wakeStep > 0) {
            // P3: Double wake greeting pulse
            wakeStepTicks--;
            if (wakeStep == 1) {
                setAnim(Anim_Solid, baseBright, 100, false);
                if (wakeStepTicks <= 0) { wakeStep = 2; wakeStepTicks = 3; }
            } else if (wakeStep == 2) {
                setAnim(Anim_Off, 0, 100, false);
                if (wakeStepTicks <= 0) { wakeStep = 3; wakeStepTicks = 8; }
            } else {
                setAnim(Anim_Solid, baseBright, 100, false);
                if (wakeStepTicks <= 0) wakeStep = 0;
            }
        } else {
            // Determine effective profile (per-game override > global)
            int gameMode = findGameOverrideMode(cachedTitleId);
            int effectiveMode = (gameMode >= 0) ? gameMode : g_cfg.mode;

            PsmChargerType charger = PsmChargerType_Unconnected;
            psmGetChargerType(&charger);
            u32 battPct = 100;
            psmGetBatteryChargePercentage(&battPct);

            bool lowBatAlert = (g_cfg.trigLowBat && charger == PsmChargerType_Unconnected && battPct <= 15);

            if (lowBatAlert) {
                // P4: Low battery heartbeat (faster below 5%)
                u32 hbSpeed = (battPct <= 5) ? 200 : 120;
                setAnim(Anim_Heartbeat, baseBright < 130 ? 130 : baseBright, hbSpeed, false);
            } else if (g_cfg.gameMute && cachedTitleId != 0 && gameMode < 0) {
                // Mute ambient LED in games unless overridden per-game
                setAnim(Anim_Off, 0, 100, false);
            } else if (cachedQuiet && effectiveMode == ProfileMode_Smart) {
                setAnim(Anim_Off, 0, 100, false);
            } else {
                switch ((ProfileMode)effectiveMode) {
                    case ProfileMode_Smart:
                        if (g_cfg.trigCharge && charger != PsmChargerType_Unconnected) {
                            if (battPct >= 100) {
                                setAnim(Anim_Solid, (u8)(baseBright / 2 + 20), 100, false);
                            } else {
                                u32 chSpd = (battPct < 30) ? 145 : (battPct >= 80 ? 60 : 95);
                                setAnim(Anim_Breathe, baseBright, chSpd, false);
                            }
                        } else {
                            setAnim(Anim_Off, 0, 100, false);
                        }
                        break;

                    case ProfileMode_Solid:
                        setAnim(Anim_Solid, baseBright, (u32)g_cfg.speed, false);
                        break;

                    case ProfileMode_Breathe:
                        setAnim(Anim_Breathe, baseBright, (u32)g_cfg.speed, false);
                        break;

                    case ProfileMode_Heartbeat:
                        setAnim(Anim_Heartbeat, baseBright, (u32)g_cfg.speed, false);
                        break;

                    case ProfileMode_Glitch:
                        setAnim(Anim_Glitch, baseBright, (u32)g_cfg.speed, false);
                        break;

                    case ProfileMode_Comet:
                        setAnim(Anim_Comet, baseBright, (u32)g_cfg.speed, false);
                        break;

                    case ProfileMode_Off:
                    default:
                        setAnim(Anim_Off, 0, 100, false);
                        break;
                }
            }
        }

        svcSleepThread(100000000ULL); // 100 ms control loop
    }

    return 0;
}
