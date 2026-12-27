#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include <string>
#include <fstream>
#include <cstdio>
#include <sys/stat.h>

static bool g_psmReady = false;

class GuiLiteLed : public tsl::Gui {
private:
    std::string modeString = "custom";
    u32 batteryPercent = 0;
    bool isCharging = false;
    u32 updateCounter = 0;

    tsl::elm::ListItem* smartItem = nullptr;
    tsl::elm::ListItem* solidItem = nullptr;
    tsl::elm::ListItem* dimItem   = nullptr;
    tsl::elm::ListItem* fadeItem  = nullptr;
    tsl::elm::ListItem* offItem   = nullptr;

    void loadMode() {
        std::ifstream tf("sdmc:/config/lite-led/type");
        if (tf.good()) {
            std::getline(tf, modeString);
            while (!modeString.empty() && (modeString.back() == '\r' || modeString.back() == '\n'))
                modeString.pop_back();
        }
        if (modeString.empty())
            modeString = "custom";
    }

    void pollPowerStatus() {
        if (!g_psmReady) return;
        psmGetBatteryChargePercentage(&batteryPercent);
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&charger))) {
            isCharging = (charger != PsmChargerType_Unconnected);
        }
    }

    void refreshItemBadges() {
        if (smartItem) smartItem->setValue(modeString == "custom" ? "Active" : "");
        if (solidItem) solidItem->setValue(modeString == "solid"  ? "Active" : "");
        if (dimItem)   dimItem->setValue(modeString == "dim"      ? "Active" : "");
        if (fadeItem)  fadeItem->setValue(modeString == "fade"    ? "Active" : "");
        if (offItem)   offItem->setValue(modeString == "off"      ? "Active" : "");
    }

    void applyMode(const std::string& newMode) {
        mkdir("sdmc:/config", 0777);
        mkdir("sdmc:/config/lite-led", 0777);

        // Сначала полностью записываем type, и только потом создаём reset
        {
            std::ofstream tf("sdmc:/config/lite-led/type", std::ios::trunc);
            tf << newMode;
        }
        {
            std::ofstream rf("sdmc:/config/lite-led/reset", std::ios::trunc);
        }

        modeString = newMode;
        refreshItemBadges();
    }

    std::string modeDescription() const {
        if (modeString == "custom") {
            if (!isCharging) return "Smart: standby (wake & Home pulse)";
            return (batteryPercent >= 100) ? "Smart: charged (solid low)" : "Smart: charging (breathing)";
        }
        if (modeString == "solid") return "Manual: constant 100% brightness";
        if (modeString == "dim")   return "Manual: constant 33% brightness";
        if (modeString == "fade")  return "Manual: continuous breathing";
        return "Manual: LED output disabled";
    }

public:
    GuiLiteLed() = default;

    virtual tsl::elm::Element* createUI() override {
        loadMode();
        pollPowerStatus();

        auto frame = new tsl::elm::OverlayFrame("Lite-LED+", "v" APP_VERSION);
        auto list = new tsl::elm::List();

        list->addItem(new tsl::elm::CategoryHeader("Auto Profile", true));

        smartItem = new tsl::elm::ListItem("Smart Mode", "");
        smartItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                applyMode("custom");
                return true;
            }
            return false;
        });
        list->addItem(smartItem);

        list->addItem(new tsl::elm::CategoryHeader("Manual Override", true));

        solidItem = new tsl::elm::ListItem("Solid (100%)", "");
        solidItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                applyMode("solid");
                return true;
            }
            return false;
        });
        list->addItem(solidItem);

        dimItem = new tsl::elm::ListItem("Solid (33%)", "");
        dimItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                applyMode("dim");
                return true;
            }
            return false;
        });
        list->addItem(dimItem);

        fadeItem = new tsl::elm::ListItem("Breathing", "");
        fadeItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                applyMode("fade");
                return true;
            }
            return false;
        });
        list->addItem(fadeItem);

        offItem = new tsl::elm::ListItem("Turn Off", "");
        offItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                applyMode("off");
                return true;
            }
            return false;
        });
        list->addItem(offItem);

        refreshItemBadges();

        // Компактная живая телеметрия без лишнего заголовка — помещается без скролла
        auto statusDrawer = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* renderer, s32 x, s32 y, s32 w, s32 h) {
            char powerLine[64];
            if (g_psmReady) {
                const char* state = isCharging ? (batteryPercent >= 100 ? "Full" : "Charging") : "On Battery";
                std::snprintf(powerLine, sizeof(powerLine), "Battery: %u%%  •  %s", batteryPercent, state);
            } else {
                std::snprintf(powerLine, sizeof(powerLine), "Power telemetry unavailable");
            }
            std::string desc = modeDescription();
            renderer->drawString(powerLine, false, x + 10, y + 22, 16, renderer->a(0xFFFF));
            renderer->drawString(desc.c_str(), false, x + 10, y + 44, 15, renderer->a(0xFAAA));
        });
        list->addItem(statusDrawer, 56);

        frame->setContent(list);
        return frame;
    }

    virtual void update() override {
        if (++updateCounter >= 60) {
            updateCounter = 0;
            pollPowerStatus();
        }
    }
};

class OverlayLiteLed : public tsl::Overlay {
public:
    virtual void initServices() override {
        fsdevMountSdmc();
        if (R_SUCCEEDED(psmInitialize())) {
            g_psmReady = true;
        }
    }

    virtual void exitServices() override {
        if (g_psmReady) {
            psmExit();
            g_psmReady = false;
        }
        fsdevUnmountDevice("sdmc");
    }

    virtual std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return initially<GuiLiteLed>();
    }
};

int main(int argc, char** argv) {
    return tsl::loop<OverlayLiteLed>(argc, argv);
}
