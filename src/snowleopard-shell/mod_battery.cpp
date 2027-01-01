// Snow Leopard Modernized — Native C++17 GTK4 Battery, Power Profiles, Brightness & Auto-Suspend
// Hosted inside snowleopard-shell (0 Python processes, < 1ms Waybar CLI status, instant popover).
// Automatically stays hidden on desktops without a battery (/sys/class/power_supply/BAT*).

#include "popover_style.hpp"

#include <iostream>
#include <pango/pango.h>

namespace {

using namespace sl;

struct BatteryInfo {
    bool        present      = false;
    int         percent      = 0;
    std::string status       = "Unknown"; // Charging | Discharging | Full | Not charging | Unknown
    double      watts        = 0.0;
    int         minutesLeft  = -1; // >0 when estimable
    int         healthPct    = -1; // 1..100 when available
    int         cycles       = -1; // >0 when available
    bool        acOnline     = false;
};

struct BacklightInfo {
    bool        present = false;
    std::string path;
    int         percent = 100;
};

struct PowerBackend {
    std::string kind; // "ppd" | "tuned" | "acpi" | "cpufreq" | "none"
    std::string current = "balanced"; // "power-saver" | "balanced" | "performance"
    std::string driver;
    std::string governor;
    std::string epp;
    std::vector<std::string> available;
};

static std::string readTrimmedFile(const fs::path& p) {
    std::ifstream in(p);
    if (!in) return "";
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    return s.substr(start);
}

static long long readIntFile(const fs::path& p, long long fallback = -1) {
    std::string s = readTrimmedFile(p);
    if (s.empty()) return fallback;
    try {
        return std::stoll(s);
    } catch (...) {
        return fallback;
    }
}

static std::string runCapture(const std::string& cmd) {
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return "";
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    pclose(fp);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return out;
}

static bool hasCommand(const char* name) {
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return false;
    std::stringstream ss(pathEnv);
    std::string dir;
    while (std::getline(ss, dir, ':')) {
        if (dir.empty()) continue;
        std::string full = dir + "/" + name;
        if (access(full.c_str(), X_OK) == 0) return true;
    }
    return false;
}

static BatteryInfo readBatteryInfo() {
    BatteryInfo info;
    fs::path psDir("/sys/class/power_supply");
    std::error_code ec;
    if (!fs::is_directory(psDir, ec)) return info;

    double totalNowWh    = 0.0;
    double totalFullWh   = 0.0;
    double totalDesignWh = 0.0;
    double totalWatts    = 0.0;
    int    capSum        = 0;
    int    batCount      = 0;
    bool   anyCharging   = false;
    bool   anyDischarging = false;
    bool   anyFull       = false;
    int    maxCycles     = -1;

    for (const auto& ent : fs::directory_iterator(psDir, ec)) {
        std::string name = ent.path().filename().string();
        std::string type = readTrimmedFile(ent.path() / "type");

        if (type == "Mains" || name.rfind("AC", 0) == 0 || name.rfind("ADP", 0) == 0) {
            if (readIntFile(ent.path() / "online", 0) == 1) info.acOnline = true;
            continue;
        }
        if (type != "Battery" && name.rfind("BAT", 0) != 0) continue;
        // Ignora baterias de periféricos (mouse/teclado/fones Bluetooth via HID)
        std::string scope = readTrimmedFile(ent.path() / "scope");
        if (scope == "Device") continue;
        if (name.rfind("hid", 0) == 0 || name.rfind("hidpp", 0) == 0) continue;
        if (readIntFile(ent.path() / "present", 1) == 0) continue;

        batCount++;
        std::string st = readTrimmedFile(ent.path() / "status");
        if (st == "Charging") anyCharging = true;
        else if (st == "Discharging") anyDischarging = true;
        else if (st == "Full") anyFull = true;

        long long cap = readIntFile(ent.path() / "capacity", -1);
        if (cap >= 0) capSum += static_cast<int>(cap);

        long long voltUv = readIntFile(ent.path() / "voltage_now", -1);
        if (voltUv <= 0) voltUv = readIntFile(ent.path() / "voltage_min_design", -1);
        double voltV = (voltUv > 0) ? (static_cast<double>(voltUv) / 1e6) : 11.4;

        long long eNow    = readIntFile(ent.path() / "energy_now", -1);
        long long eFull   = readIntFile(ent.path() / "energy_full", -1);
        long long eDesign = readIntFile(ent.path() / "energy_full_design", -1);
        if (eNow >= 0 && eFull > 0) {
            totalNowWh += static_cast<double>(eNow) / 1e6;
            totalFullWh += static_cast<double>(eFull) / 1e6;
            if (eDesign > 0) totalDesignWh += static_cast<double>(eDesign) / 1e6;
        } else {
            long long cNow    = readIntFile(ent.path() / "charge_now", -1);
            long long cFull   = readIntFile(ent.path() / "charge_full", -1);
            long long cDesign = readIntFile(ent.path() / "charge_full_design", -1);
            if (cNow >= 0 && cFull > 0) {
                totalNowWh += (static_cast<double>(cNow) / 1e6) * voltV;
                totalFullWh += (static_cast<double>(cFull) / 1e6) * voltV;
                if (cDesign > 0) totalDesignWh += (static_cast<double>(cDesign) / 1e6) * voltV;
            }
        }

        long long pNow = readIntFile(ent.path() / "power_now", -1);
        if (pNow > 0) {
            totalWatts += static_cast<double>(pNow) / 1e6;
        } else {
            long long iNow = readIntFile(ent.path() / "current_now", -1);
            if (iNow > 0 && voltV > 0.0) {
                totalWatts += (static_cast<double>(iNow) / 1e6) * voltV;
            }
        }

        long long cyc = readIntFile(ent.path() / "cycle_count", -1);
        if (cyc > maxCycles) maxCycles = static_cast<int>(cyc);
    }

    if (batCount == 0) return info;

    info.present = true;
    if (totalFullWh > 0.1) {
        info.percent = std::clamp(static_cast<int>(std::round((totalNowWh / totalFullWh) * 100.0)), 0, 100);
    } else {
        info.percent = std::clamp(capSum / batCount, 0, 100);
    }

    if (anyCharging) info.status = "Charging";
    else if (anyDischarging) info.status = "Discharging";
    else if (anyFull || info.percent >= 99) info.status = "Full";
    else if (info.acOnline) info.status = "Not charging";
    else info.status = "Unknown";

    info.watts = totalWatts;
    if (totalWatts > 0.3 && totalFullWh > 0.1) {
        double hrs = -1.0;
        if (info.status == "Discharging") {
            hrs = totalNowWh / totalWatts;
        } else if (info.status == "Charging" && totalFullWh > totalNowWh) {
            hrs = (totalFullWh - totalNowWh) / totalWatts;
        }
        if (hrs > 0.0 && hrs < 72.0) {
            info.minutesLeft = static_cast<int>(std::round(hrs * 60.0));
        }
    }

    if (totalFullWh > 0.1 && totalDesignWh > 0.1) {
        info.healthPct = std::clamp(static_cast<int>(std::round((totalFullWh / totalDesignWh) * 100.0)), 1, 100);
    }
    if (maxCycles > 0) info.cycles = maxCycles;
    return info;
}

static BacklightInfo readBacklightInfo() {
    BacklightInfo bl;
    fs::path dir("/sys/class/backlight");
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return bl;

    fs::path chosen;
    int bestPrio = -1;
    for (const auto& ent : fs::directory_iterator(dir, ec)) {
        if (!fs::exists(ent.path() / "max_brightness", ec)) continue;
        std::string nm = ent.path().filename().string();
        int prio = 1;
        if (nm.find("intel") != std::string::npos || nm.find("amdgpu") != std::string::npos) prio = 3;
        else if (nm.find("nvidia") != std::string::npos || nm.find("acpi") != std::string::npos) prio = 2;
        if (prio > bestPrio) {
            bestPrio = prio;
            chosen = ent.path();
        }
    }
    if (chosen.empty()) return bl;

    long long cur = readIntFile(chosen / "brightness", -1);
    long long mx  = readIntFile(chosen / "max_brightness", -1);
    if (cur < 0 || mx <= 0) return bl;

    bl.present = true;
    bl.path    = chosen.string();
    bl.percent = std::clamp(static_cast<int>(std::round((static_cast<double>(cur) / static_cast<double>(mx)) * 100.0)), 1, 100);
    return bl;
}

static void setBacklightPercent(const BacklightInfo& bl, int pct) {
    if (!bl.present) return;
    pct = std::clamp(pct, 5, 100);
    if (hasCommand("brightnessctl")) {
        spawnArgv({"brightnessctl", "-q", "set", std::to_string(pct) + "%"});
        return;
    }
    long long mx = readIntFile(fs::path(bl.path) / "max_brightness", -1);
    if (mx > 0) {
        long long val = std::max(1LL, static_cast<long long>(std::round((pct / 100.0) * static_cast<double>(mx))));
        std::ofstream out(fs::path(bl.path) / "brightness");
        if (out) out << val << "\n";
    }
}

static std::string batteryIconFor(int pct, const std::string& status) {
    if (status == "Charging") {
        if (pct >= 95) return "󰂅";
        if (pct >= 80) return "󰂋";
        if (pct >= 65) return "󰂊";
        if (pct >= 50) return "󰢞";
        if (pct >= 35) return "󰂉";
        if (pct >= 20) return "󰢝";
        return "󰂄";
    }
    if (status == "Full" || status == "Not charging") return "󰁹";
    if (pct >= 95) return "󰁹";
    if (pct >= 85) return "󰂂";
    if (pct >= 75) return "󰂁";
    if (pct >= 65) return "󰂀";
    if (pct >= 55) return "󰁿";
    if (pct >= 45) return "󰁾";
    if (pct >= 35) return "󰁽";
    if (pct >= 25) return "󰁼";
    if (pct >= 15) return "󰁻";
    if (pct >= 8)  return "󰁺";
    return "󰂎";
}

static bool hasToken(const std::string& listStr, const std::string& tok) {
    std::stringstream ss(listStr);
    std::string item;
    while (ss >> item) {
        if (item == tok) return true;
    }
    return false;
}

static bool isSafeSysfsToken(const std::string& s) {
    if (s.empty() || s.size() > 48) return false;
    for (char c : s) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
    }
    return true;
}

static PowerBackend readPowerBackend() {
    PowerBackend pb;
    if (hasCommand("powerprofilesctl")) {
        std::string cur = runCapture("powerprofilesctl get 2>/dev/null");
        if (cur == "power-saver" || cur == "balanced" || cur == "performance") {
            pb.kind = "ppd";
            pb.current = cur;
            std::string listOut = runCapture("powerprofilesctl list 2>/dev/null");
            for (const char* p : {"power-saver", "balanced", "performance"}) {
                if (listOut.find(p) != std::string::npos) pb.available.push_back(p);
            }
            if (pb.available.empty()) pb.available = {"power-saver", "balanced", "performance"};
            return pb;
        }
    }

    fs::path acpiProf("/sys/firmware/acpi/platform_profile");
    if (fs::exists(acpiProf)) {
        std::string cur = readTrimmedFile(acpiProf);
        pb.kind = "acpi";
        if (cur == "low-power" || cur == "quiet") pb.current = "power-saver";
        else if (cur == "performance") pb.current = "performance";
        else pb.current = "balanced";
        pb.available = {"power-saver", "balanced", "performance"};
        return pb;
    }

    if (hasCommand("tuned-adm")) {
        std::string cur = runCapture("tuned-adm active 2>/dev/null");
        if (!cur.empty()) {
            pb.kind = "tuned";
            if (cur.find("powersave") != std::string::npos) pb.current = "power-saver";
            else if (cur.find("throughput") != std::string::npos || cur.find("latency") != std::string::npos)
                pb.current = "performance";
            else pb.current = "balanced";
            pb.available = {"power-saver", "balanced", "performance"};
            return pb;
        }
    }

    fs::path cpu0Gov("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor");
    if (fs::exists(cpu0Gov)) {
        pb.kind = "cpufreq";
        pb.governor = readTrimmedFile(cpu0Gov);
        pb.driver   = readTrimmedFile("/sys/devices/system/cpu/cpu0/cpufreq/scaling_driver");
        pb.epp      = readTrimmedFile("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference");
        if (pb.governor == "performance" || pb.epp == "performance") {
            pb.current = "performance";
        } else if (!pb.epp.empty()) {
            if (pb.epp == "power" || pb.epp == "balance_power") pb.current = "power-saver";
            else pb.current = "balanced";
        } else {
            if (pb.governor == "powersave" || pb.governor == "conservative") pb.current = "power-saver";
            else pb.current = "balanced";
        }
        pb.available = {"power-saver", "balanced", "performance"};
        return pb;
    }

    pb.kind = "none";
    json cfg = loadSettingsJson();
    pb.current = cfg.value("power_profile_preference", "balanced");
    pb.available = {"power-saver", "balanced", "performance"};
    return pb;
}

static void saveSettingsJson(const json& cfg) {
    fs::path p = fs::path(homeDir()) / ".config" / "snowleopard" / "settings.json";
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p);
    if (out) out << cfg.dump(2) << "\n";
}

static void signalWaybarBattery() {
    spawnDetached("pkill -RTMIN+11 -x waybar 2>/dev/null || true");
}

static void ensurePolkitAgent() {
    if (std::system("pgrep -f 'polkit.*authentication-agent|lxpolkit|mate-polkit|xfce-polkit|hyprpolkitagent' >/dev/null 2>&1") == 0) {
        return;
    }
    const char* candidates[] = {
        "/usr/lib/polkit-gnome/polkit-gnome-authentication-agent-1",
        "/usr/libexec/polkit-gnome-authentication-agent-1",
        "/usr/lib/polkit-kde-authentication-agent-1",
        "/usr/libexec/polkit-kde-authentication-agent-1",
    };
    for (const char* p : candidates) {
        if (access(p, X_OK) == 0) {
            spawnArgv({p});
            usleep(350000);
            break;
        }
    }
}

// Aplica governor/EPP no sysfs (com suporte a amd-pstate-epp, intel_pstate e acpi-cpufreq).
static void applyCpufreqProfile(const std::string& profile, bool allowPkexec) {
    std::string availGovs = readTrimmedFile("/sys/devices/system/cpu/cpu0/cpufreq/scaling_available_governors");
    std::string availEpps = readTrimmedFile("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_available_preferences");
    bool hasEpp = !availEpps.empty();

    std::string targetGov;
    std::string targetEpp;

    if (hasEpp) {
        if (profile == "power-saver") {
            targetGov = hasToken(availGovs, "powersave") ? "powersave" : "";
            targetEpp = hasToken(availEpps, "power") ? "power"
                      : hasToken(availEpps, "balance_power") ? "balance_power" : "";
        } else if (profile == "performance") {
            targetGov = hasToken(availGovs, "performance") ? "performance"
                      : hasToken(availGovs, "powersave") ? "powersave" : "";
            targetEpp = hasToken(availEpps, "performance") ? "performance" : "";
        } else {
            targetGov = hasToken(availGovs, "powersave") ? "powersave" : "";
            targetEpp = hasToken(availEpps, "balance_performance") ? "balance_performance"
                      : hasToken(availEpps, "default") ? "default" : "";
        }
    } else {
        if (profile == "power-saver") {
            targetGov = hasToken(availGovs, "powersave") ? "powersave"
                      : hasToken(availGovs, "conservative") ? "conservative" : "";
        } else if (profile == "performance") {
            targetGov = hasToken(availGovs, "performance") ? "performance" : "";
        } else {
            targetGov = hasToken(availGovs, "schedutil") ? "schedutil"
                      : hasToken(availGovs, "ondemand") ? "ondemand"
                      : hasToken(availGovs, "powersave") ? "powersave" : "";
        }
    }

    if (!targetGov.empty() && !isSafeSysfsToken(targetGov)) targetGov.clear();
    if (!targetEpp.empty() && !isSafeSysfsToken(targetEpp)) targetEpp.clear();
    if (targetGov.empty() && targetEpp.empty()) return;

    bool directWritable = (access("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", W_OK) == 0);
    if (directWritable) {
        std::error_code ec;
        for (const auto& ent : fs::directory_iterator("/sys/devices/system/cpu", ec)) {
            std::string nm = ent.path().filename().string();
            if (nm.rfind("cpu", 0) != 0 || nm.size() <= 3 || !std::isdigit(static_cast<unsigned char>(nm[3]))) continue;
            if (!targetGov.empty()) {
                std::ofstream out(ent.path() / "cpufreq" / "scaling_governor");
                if (out) out << targetGov << "\n";
            }
            if (!targetEpp.empty()) {
                std::ofstream out(ent.path() / "cpufreq" / "energy_performance_preference");
                if (out) out << targetEpp << "\n";
            }
        }
        return;
    }

    if (allowPkexec && hasCommand("pkexec")) {
        ensurePolkitAgent();
        std::string cmd;
        if (!targetGov.empty()) {
            cmd += "for f in /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor; do [ -w \"$f\" ] && echo "
                + targetGov + " > \"$f\" 2>/dev/null || true; done";
        }
        if (!targetEpp.empty()) {
            if (!cmd.empty()) cmd += "; ";
            cmd += "for f in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do [ -w \"$f\" ] && echo "
                + targetEpp + " > \"$f\" 2>/dev/null || true; done";
        }
        spawnArgv({"pkexec", "sh", "-c", cmd});
    }
}

// Modo econômico inteligente no blur e FPS das animações:
// - blur: configurável via power_saver_blur_action ("keep" | "static" | "off")
// - FPS:  configurável via power_saver_fps_limit (-1 = manter, >0 = limite em FPS)
// Ao sair de "power-saver", restaura automaticamente os valores anteriores salvos.
static void syncEcoBlurForProfile(const std::string& profile) {
    json cfg = loadSettingsJson();
    std::string blurMode   = cfg.value("blur_mode", "static");
    std::string blurAction = cfg.value("power_saver_blur_action", "static");
    if (blurAction != "keep" && blurAction != "static" && blurAction != "off") blurAction = "static";
    std::string prevBlur   = cfg.value("power_saver_prev_blur", "");
    int animFps            = cfg.value("anim_fps_limit", 0);
    int saverFps           = cfg.value("power_saver_fps_limit", -1);
    bool hasPrevFps        = cfg.contains("power_saver_prev_fps") && cfg["power_saver_prev_fps"].is_number_integer();
    int prevFps            = hasPrevFps ? cfg["power_saver_prev_fps"].get<int>() : 0;
    bool changedBlur = false;
    bool changedFps  = false;

    cfg["power_profile_preference"] = profile;

    if (profile == "power-saver") {
        if (blurAction == "off") {
            if (blurMode != "off") {
                if (prevBlur.empty()) cfg["power_saver_prev_blur"] = blurMode;
                cfg["blur_mode"] = "off";
                changedBlur = true;
            }
        } else if (blurAction == "static") {
            if (blurMode == "dynamic") {
                cfg["power_saver_prev_blur"] = "dynamic";
                cfg["blur_mode"] = "static";
                changedBlur = true;
            } else if (blurMode == "off" && !prevBlur.empty()) {
                cfg["blur_mode"] = "static";
                if (prevBlur == "static") cfg.erase("power_saver_prev_blur");
                changedBlur = true;
            }
        } else {
            // "keep": restaura caso estivesse sob override anterior
            if ((prevBlur == "dynamic" || prevBlur == "static") && blurMode != prevBlur) {
                cfg["blur_mode"] = prevBlur;
                changedBlur = true;
            }
            if (cfg.contains("power_saver_prev_blur")) cfg.erase("power_saver_prev_blur");
        }

        if (saverFps > 0) {
            if (animFps != saverFps) {
                if (!hasPrevFps) cfg["power_saver_prev_fps"] = animFps;
                cfg["anim_fps_limit"] = saverFps;
                changedFps = true;
            }
        } else if (hasPrevFps) {
            if (animFps != prevFps) {
                cfg["anim_fps_limit"] = prevFps;
                changedFps = true;
            }
            cfg.erase("power_saver_prev_fps");
        }
    } else {
        if ((prevBlur == "dynamic" || prevBlur == "static") && blurMode != prevBlur) {
            cfg["blur_mode"] = prevBlur;
            changedBlur = true;
        }
        if (cfg.contains("power_saver_prev_blur")) {
            cfg.erase("power_saver_prev_blur");
        }
        if (hasPrevFps) {
            if (animFps != prevFps) {
                cfg["anim_fps_limit"] = prevFps;
                changedFps = true;
            }
            cfg.erase("power_saver_prev_fps");
        }
    }

    saveSettingsJson(cfg);
    std::string applyBin = homeDir() + "/.local/bin/snowleopard-apply-theme";
    if (changedBlur) {
        spawnArgv({applyBin, "--apply-blur"});
    } else if (changedFps) {
        spawnArgv({applyBin});
    }
}

static void applyPowerProfile(const PowerBackend& pb, const std::string& profile, bool allowPkexec = true) {
    if (pb.kind == "ppd") {
        spawnArgv({"powerprofilesctl", "set", profile});
    } else if (pb.kind == "tuned") {
        std::string tp = (profile == "power-saver") ? "powersave"
                       : (profile == "performance") ? "throughput-performance"
                                                    : "balanced";
        spawnArgv({"tuned-adm", "profile", tp});
    } else if (pb.kind == "acpi") {
        std::string val = (profile == "power-saver") ? "low-power"
                        : (profile == "performance") ? "performance"
                                                     : "balanced";
        if (access("/sys/firmware/acpi/platform_profile", W_OK) == 0) {
            std::ofstream out("/sys/firmware/acpi/platform_profile");
            if (out) out << val << "\n";
        } else if (allowPkexec && hasCommand("pkexec")) {
            ensurePolkitAgent();
            spawnArgv({"pkexec", "sh", "-c", "echo " + val + " > /sys/firmware/acpi/platform_profile"});
        }
    } else if (pb.kind == "cpufreq") {
        applyCpufreqProfile(profile, allowPkexec);
    }
    syncEcoBlurForProfile(profile);
    signalWaybarBattery();
}

// Atualiza dpms_timeout na seção [idle] de ~/.config/wayfire.ini
static void updateWayfireIdleDpms(int dpmsSec) {
    fs::path iniPath = fs::path(homeDir()) / ".config" / "wayfire.ini";
    std::ifstream in(iniPath);
    if (!in) return;
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();

    std::vector<std::string> lines;
    std::stringstream ss(raw);
    std::string ln;
    while (std::getline(ss, ln)) lines.push_back(ln);

    bool inIdle = false;
    bool foundIdle = false;
    bool updatedKey = false;
    std::vector<std::string> out;

    for (size_t i = 0; i < lines.size(); ++i) {
        std::string t = lines[i];
        while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(t.begin());
        while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\r')) t.pop_back();

        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            if (inIdle && !updatedKey) {
                out.push_back("dpms_timeout = " + std::to_string(dpmsSec));
                updatedKey = true;
            }
            inIdle = (t == "[idle]");
            if (inIdle) foundIdle = true;
            out.push_back(lines[i]);
            continue;
        }
        if (inIdle && t.rfind("dpms_timeout", 0) == 0 && t.find('=') != std::string::npos) {
            out.push_back("dpms_timeout = " + std::to_string(dpmsSec));
            updatedKey = true;
            continue;
        }
        out.push_back(lines[i]);
    }
    if (inIdle && !updatedKey) {
        out.push_back("dpms_timeout = " + std::to_string(dpmsSec));
    } else if (!foundIdle) {
        out.push_back("");
        out.push_back("[idle]");
        out.push_back("dpms_timeout = " + std::to_string(dpmsSec));
        out.push_back("disable_on_fullscreen = true");
    }

    std::ofstream f(iniPath);
    if (f) {
        for (size_t i = 0; i < out.size(); ++i) {
            f << out[i] << "\n";
        }
    }
}

static void stopSwayidle() {
    spawnDetached("pkill -f 'swayidle.*snowleopard-lock' 2>/dev/null || true");
}

static void applyAutoSuspendMinutes(int minutes, bool isLaptop) {
    if (!isLaptop) return;
    stopSwayidle();

    std::string lockCmd = homeDir() + "/.local/bin/snowleopard-lock";

    if (minutes <= 0) {
        updateWayfireIdleDpms(-1);
        // Mesmo sem suspensão automática por inatividade, bloqueia ao acordar da suspensão (botão/tampa)
        // sem bloquear antes de suspender.
        if (hasCommand("swayidle")) {
            spawnDetached("swayidle after-resume " + shellQuote(lockCmd));
        }
        return;
    }

    int suspendSec = minutes * 60;
    int dpmsSec    = std::max(120, std::min(300, suspendSec / 2));
    int lockSec    = std::max(60, suspendSec - 30);
    updateWayfireIdleDpms(dpmsSec);

    if (hasCommand("swayidle")) {
        // Suspende imediatamente ao acionar o botão/tampa e exibe o bloqueio somente ao acordar (after-resume)
        std::string cmd = "swayidle"
                          " timeout " + std::to_string(lockSec) + " " + shellQuote(lockCmd) +
                          " timeout " + std::to_string(suspendSec) + " 'systemctl suspend'" +
                          " after-resume " + shellQuote(lockCmd);
        spawnDetached(cmd);
    }
}

struct BatteryPopoverState {
    GtkApplication* app     = nullptr;
    GtkWindow*      win     = nullptr;
    GtkWidget*      card    = nullptr;
    GtkWidget*      content = nullptr;
    GtkCssProvider* cssProv = nullptr;

    bool            dark     = false;
    bool            blurOff  = false;
    AccentPal       pal      = buildAccentPal("#2080eb");
    std::string     langCode = "pt_BR";
    std::map<std::string, std::string> loc;

    bool            isOpen        = false;
    bool            isLaptop      = false;
    bool            lastAcOnline  = false;
    int             sockFd        = -1;
    guint           refreshTimer  = 0;
    guint           brightTimer   = 0;
    guint           acWatchTimer  = 0;
    int             pendingBright = -1;
    BacklightInfo   cachedBl;
};

static BatteryPopoverState* g_bat = nullptr;

static std::string batSockPath() {
    return runtimeDir() + "/snowleopard-battery.sock";
}

static std::string trBat(BatteryPopoverState* st, const std::string& key, const std::string& fallback) {
    if (!st) return fallback;
    auto it = st->loc.find(key);
    return (it != st->loc.end() && !it->second.empty()) ? it->second : fallback;
}

static std::string formatDuration(int mins, bool isPt) {
    if (mins <= 0) return "";
    int h = mins / 60;
    int m = mins % 60;
    if (h > 0 && m > 0) return std::to_string(h) + "h " + std::to_string(m) + "min";
    if (h > 0) return std::to_string(h) + "h";
    return std::to_string(m) + (isPt ? " min" : "m");
}

static void applyBatteryCss(BatteryPopoverState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    st->dark = cfg.value("dark_mode", false);
    st->blurOff = (cfg.value("blur_mode", "static") == "off");
    st->pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));
    st->langCode = getLocaleCode(cfg);
    st->loc = loadLocaleMap(st->langCode);

    std::string accBg = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.18)";
    std::string accBd = "rgba(" + std::to_string(st->pal.r) + ", " + std::to_string(st->pal.g) + ", " +
                        std::to_string(st->pal.b) + ", 0.45)";

    std::ostringstream css;
    if (st->dark) {
        // Grafite Neutro Puro obrigatório (R == G == B) — fonte única em popover_style.hpp
        const char* cardBg = popoverCardBg(true, st->blurOff);
        css << "window.sl-bat-win { background: transparent; color: #f0f0f0; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-bat-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid " << popoverCardBorder(true) << "; "
            << "box-shadow: " << popoverCardShadow(true) << "; "
            << "padding: 14px 16px; min-width: 318px; }\n"
            << ".sl-bat-title { font-size: 14px; font-weight: 700; color: #f0f0f0; }\n"
            << ".sl-bat-pct { font-size: 20px; font-weight: 700; color: #f0f0f0; }\n"
            << ".sl-bat-big-ico { font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; "
            << "font-size: 26px; color: #f0f0f0; }\n"
            << ".sl-bat-big-ico.charging { color: #4cc36b; }\n"
            << ".sl-bat-big-ico.low { color: #e5a50a; }\n"
            << ".sl-bat-big-ico.critical { color: #e5534b; }\n"
            << ".sl-bat-sub { font-size: 11.5px; color: #9a9a9a; }\n"
            << ".sl-bat-sec { font-size: 11px; font-weight: 700; color: #9a9a9a; letter-spacing: 0.4px; margin-top: 2px; }\n"
            << "separator.sl-bat-sep { background: rgba(255, 255, 255, 0.12); min-height: 1px; margin: 7px 0; }\n"
            << "button.sl-bat-row { background: transparent; border: 1px solid transparent; border-radius: 9px; "
            << "padding: 7px 9px; color: #f0f0f0; }\n"
            << "button.sl-bat-row:hover { background: rgba(255, 255, 255, 0.08); border-color: rgba(255, 255, 255, 0.10); }\n"
            << "button.sl-bat-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-bat-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(255, 255, 255, 0.12); color: #dcdcdc; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; font-size: 14px; }\n"
            << ".sl-bat-badge.active { background: " << st->pal.base << "; color: #ffffff; }\n"
            << ".sl-bat-row-title { font-size: 12.5px; font-weight: 600; color: #f0f0f0; }\n"
            << ".sl-bat-row-desc { font-size: 11px; color: #9a9a9a; }\n"
            << "button.sl-bat-pill { background: rgba(54, 54, 54, 0.72); color: #cccccc; "
            << "border: 1px solid rgba(255, 255, 255, 0.14); border-radius: 7px; padding: 4px 8px; "
            << "font-size: 11.5px; font-weight: 600; min-height: 24px; }\n"
            << "button.sl-bat-pill:hover { background: rgba(64, 64, 64, 0.88); color: #f0f0f0; }\n"
            << "button.sl-bat-pill.active { background: " << st->pal.base << "; color: #ffffff; border-color: " << st->pal.base << "; }\n"
            << "scale.sl-bat-scale trough { background: rgba(255, 255, 255, 0.16); border-radius: 99px; min-height: 6px; }\n"
            << "scale.sl-bat-scale highlight { background: " << st->pal.base << "; border-radius: 99px; min-height: 6px; }\n"
            << "scale.sl-bat-scale slider { background: #f0f0f0; border-radius: 99px; min-width: 16px; min-height: 16px; "
            << "margin: -5px 0; box-shadow: 0 1px 4px rgba(0, 0, 0, 0.45); }\n"
            << "switch { background: rgba(255, 255, 255, 0.16); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "switch:checked { background: " << st->pal.base << "; }\n"
            << "switch slider { background: #f0f0f0; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << ".sl-bat-ico { font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; "
            << "font-size: 16px; color: #cccccc; }\n"
            << ".sl-bat-hint { font-size: 11px; color: #9a9a9a; }\n";
    } else {
        const char* cardBg = st->blurOff
            ? "linear-gradient(to bottom, #f7f9fc 0%, #eaedf3 100%)"
            : "linear-gradient(to bottom, rgba(247, 249, 253, 0.86) 0%, rgba(235, 240, 248, 0.84) 100%)";
        css << "window.sl-bat-win { background: transparent; color: #161b22; "
            << "font-family: \"Inter\", \"SF Pro Text\", \"JetBrainsMono Nerd Font Propo\", sans-serif; font-size: 13px; }\n"
            << ".sl-bat-card { background: " << cardBg << "; border-radius: 14px; "
            << "border: 1px solid rgba(255, 255, 255, 0.78); "
            << "box-shadow: 0 12px 32px rgba(0, 0, 0, 0.22), inset 0 1px 0 rgba(255, 255, 255, 0.88); "
            << "padding: 14px 16px; min-width: 318px; }\n"
            << ".sl-bat-title { font-size: 14px; font-weight: 700; color: #141820; }\n"
            << ".sl-bat-pct { font-size: 20px; font-weight: 700; color: #141820; }\n"
            << ".sl-bat-big-ico { font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; "
            << "font-size: 26px; color: #1b222c; }\n"
            << ".sl-bat-big-ico.charging { color: #1b7f37; }\n"
            << ".sl-bat-big-ico.low { color: #b26a00; }\n"
            << ".sl-bat-big-ico.critical { color: #c62828; }\n"
            << ".sl-bat-sub { font-size: 11.5px; color: #525d6d; }\n"
            << ".sl-bat-sec { font-size: 11px; font-weight: 700; color: #525d6d; letter-spacing: 0.4px; margin-top: 2px; }\n"
            << "separator.sl-bat-sep { background: rgba(25, 38, 56, 0.14); min-height: 1px; margin: 7px 0; }\n"
            << "button.sl-bat-row { background: transparent; border: 1px solid transparent; border-radius: 9px; "
            << "padding: 7px 9px; color: #141820; }\n"
            << "button.sl-bat-row:hover { background: rgba(255, 255, 255, 0.62); border-color: rgba(30, 42, 60, 0.12); }\n"
            << "button.sl-bat-row.active { background: " << accBg << "; border-color: " << accBd << "; }\n"
            << ".sl-bat-badge { min-width: 28px; min-height: 28px; border-radius: 99px; "
            << "background: rgba(20, 30, 46, 0.10); color: #2b3442; "
            << "font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; font-size: 14px; }\n"
            << ".sl-bat-badge.active { background: " << st->pal.base << "; color: #ffffff; }\n"
            << ".sl-bat-row-title { font-size: 12.5px; font-weight: 600; color: #141820; }\n"
            << ".sl-bat-row-desc { font-size: 11px; color: #525d6d; }\n"
            << "button.sl-bat-pill { background: linear-gradient(to bottom, #ffffff 0%, #e4e8f0 100%); color: #1f2530; "
            << "border: 1px solid rgba(30, 42, 60, 0.20); border-radius: 7px; padding: 4px 8px; "
            << "font-size: 11.5px; font-weight: 600; min-height: 24px; }\n"
            << "button.sl-bat-pill:hover { background: linear-gradient(to bottom, #ffffff 0%, #dce3ef 100%); }\n"
            << "button.sl-bat-pill.active { background: linear-gradient(to bottom, " << st->pal.light << " 0%, " << st->pal.base << " 100%); "
            << "color: #ffffff; border-color: " << st->pal.dark << "; }\n"
            << "scale.sl-bat-scale trough { background: rgba(20, 30, 46, 0.16); border-radius: 99px; min-height: 6px; }\n"
            << "scale.sl-bat-scale highlight { background: " << st->pal.base << "; border-radius: 99px; min-height: 6px; }\n"
            << "scale.sl-bat-scale slider { background: #ffffff; border: 1px solid rgba(20, 30, 46, 0.24); border-radius: 99px; "
            << "min-width: 16px; min-height: 16px; margin: -5px 0; box-shadow: 0 1px 3px rgba(0, 0, 0, 0.22); }\n"
            << "switch { background: rgba(20, 30, 46, 0.18); border-radius: 99px; min-width: 38px; min-height: 20px; }\n"
            << "switch:checked { background: " << st->pal.base << "; }\n"
            << "switch slider { background: #ffffff; border-radius: 99px; min-width: 16px; min-height: 16px; margin: 2px; }\n"
            << ".sl-bat-ico { font-family: \"JetBrainsMono Nerd Font Propo\", \"JetBrainsMono Nerd Font\", monospace; "
            << "font-size: 16px; color: #2b3442; }\n"
            << ".sl-bat-hint { font-size: 11px; color: #525d6d; }\n";
    }

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(),
            GTK_STYLE_PROVIDER(st->cssProv),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
    }
    std::string cssStr = css.str();
    gtk_css_provider_load_from_string(st->cssProv, cssStr.c_str());
}

static void closeBatteryPopover(BatteryPopoverState* st) {
    if (!st || !st->isOpen) return;
    st->isOpen = false;
    if (st->refreshTimer) {
        g_source_remove(st->refreshTimer);
        st->refreshTimer = 0;
    }
    if (st->win) gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
}

static void rebuildBatteryPopover(BatteryPopoverState* st);

static void rebuildBatteryPopover(BatteryPopoverState* st) {
    if (!st || !st->content) return;
    while (GtkWidget* ch = gtk_widget_get_first_child(st->content)) {
        gtk_box_remove(GTK_BOX(st->content), ch);
    }

    BatteryInfo bat = readBatteryInfo();
    BacklightInfo bl = readBacklightInfo();
    st->cachedBl = bl;
    PowerBackend pb = readPowerBackend();
    json cfg = loadSettingsJson();
    bool isPt = (st->langCode == "pt_BR");

    // 1. Cabeçalho: Ícone + Bateria + Porcentagem + Status / Tempo / Watts / Saúde
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    std::string icoStr = bat.present ? batteryIconFor(bat.percent, bat.status) : "󰁹";
    GtkWidget* icoLbl = gtk_label_new(icoStr.c_str());
    gtk_widget_add_css_class(icoLbl, "sl-bat-big-ico");
    if (bat.status == "Charging") gtk_widget_add_css_class(icoLbl, "charging");
    else if (bat.percent <= 10) gtk_widget_add_css_class(icoLbl, "critical");
    else if (bat.percent <= 20) gtk_widget_add_css_class(icoLbl, "low");
    gtk_box_append(GTK_BOX(hdr), icoLbl);

    GtkWidget* hdrMid = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(hdrMid, TRUE);

    GtkWidget* titleLbl = gtk_label_new(trBat(st, "bat.title", "Bateria e Energia").c_str());
    gtk_widget_add_css_class(titleLbl, "sl-bat-title");
    gtk_label_set_xalign(GTK_LABEL(titleLbl), 0.0f);
    gtk_box_append(GTK_BOX(hdrMid), titleLbl);

    std::string statusText;
    if (!bat.present) {
        statusText = trBat(st, "bat.no_battery", "Sem bateria detectada");
    } else if (bat.status == "Charging") {
        statusText = trBat(st, "bat.charging", "Carregando");
        if (bat.minutesLeft > 0) {
            statusText += " • " + formatDuration(bat.minutesLeft, isPt) + " " + trBat(st, "bat.until_full", "até 100%");
        }
    } else if (bat.status == "Full" || bat.status == "Not charging") {
        statusText = trBat(st, "bat.full", "Carregada (na tomada)");
    } else {
        statusText = trBat(st, "bat.discharging", "Na bateria");
        if (bat.minutesLeft > 0) {
            statusText += " • " + formatDuration(bat.minutesLeft, isPt) + " " + trBat(st, "bat.remaining", "restantes");
        }
    }
    GtkWidget* subLbl = gtk_label_new(statusText.c_str());
    gtk_widget_add_css_class(subLbl, "sl-bat-sub");
    gtk_label_set_xalign(GTK_LABEL(subLbl), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(subLbl), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(hdrMid), subLbl);

    if (bat.present) {
        std::vector<std::string> meta;
        if (bat.watts > 0.2) {
            char wb[32];
            std::snprintf(wb, sizeof(wb), "%.1f W", bat.watts);
            meta.push_back(wb);
        }
        if (bat.healthPct > 0) {
            meta.push_back(trBat(st, "bat.health", "Saúde") + " " + std::to_string(bat.healthPct) + "%");
        }
        if (bat.cycles > 0) {
            meta.push_back(std::to_string(bat.cycles) + " " + trBat(st, "bat.cycles", "ciclos"));
        }
        if (!meta.empty()) {
            std::string metaStr;
            for (size_t i = 0; i < meta.size(); ++i) {
                if (i) metaStr += " • ";
                metaStr += meta[i];
            }
            GtkWidget* metaLbl = gtk_label_new(metaStr.c_str());
            gtk_widget_add_css_class(metaLbl, "sl-bat-sub");
            gtk_label_set_xalign(GTK_LABEL(metaLbl), 0.0f);
            gtk_box_append(GTK_BOX(hdrMid), metaLbl);
        }
    }
    gtk_box_append(GTK_BOX(hdr), hdrMid);

    if (bat.present) {
        std::string pctTxt = std::to_string(bat.percent) + "%";
        GtkWidget* pctLbl = gtk_label_new(pctTxt.c_str());
        gtk_widget_add_css_class(pctLbl, "sl-bat-pct");
        gtk_widget_set_valign(pctLbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(hdr), pctLbl);
    }
    gtk_box_append(GTK_BOX(st->content), hdr);

    // 2. Slider de Brilho (somente notebooks com /sys/class/backlight/*)
    if (bl.present) {
        GtkWidget* sep1 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep1, "sl-bat-sep");
        gtk_box_append(GTK_BOX(st->content), sep1);

        GtkWidget* brTitle = gtk_label_new(trBat(st, "bat.brightness", "BRILHO DA TELA").c_str());
        gtk_widget_add_css_class(brTitle, "sl-bat-sec");
        gtk_label_set_xalign(GTK_LABEL(brTitle), 0.0f);
        gtk_box_append(GTK_BOX(st->content), brTitle);

        GtkWidget* brRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_top(brRow, 2);

        GtkWidget* brIco = gtk_label_new("󰃠");
        gtk_widget_add_css_class(brIco, "sl-bat-ico");
        gtk_box_append(GTK_BOX(brRow), brIco);

        GtkWidget* scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 5.0, 100.0, 1.0);
        gtk_widget_add_css_class(scale, "sl-bat-scale");
        gtk_scale_set_draw_value(GTK_SCALE(scale), FALSE);
        gtk_range_set_value(GTK_RANGE(scale), static_cast<double>(bl.percent));
        gtk_widget_set_hexpand(scale, TRUE);
        gtk_box_append(GTK_BOX(brRow), scale);

        GtkWidget* brPct = gtk_label_new((std::to_string(bl.percent) + "%").c_str());
        gtk_widget_add_css_class(brPct, "sl-bat-sub");
        gtk_label_set_width_chars(GTK_LABEL(brPct), 4);
        gtk_label_set_xalign(GTK_LABEL(brPct), 1.0f);
        gtk_box_append(GTK_BOX(brRow), brPct);

        g_object_set_data(G_OBJECT(scale), "pct-lbl", brPct);
        g_signal_connect(scale, "value-changed", G_CALLBACK(+[](GtkRange* r, gpointer d) {
            auto* s = static_cast<BatteryPopoverState*>(d);
            int val = std::clamp(static_cast<int>(std::round(gtk_range_get_value(r))), 5, 100);
            if (auto* lbl = GTK_LABEL(g_object_get_data(G_OBJECT(r), "pct-lbl"))) {
                gtk_label_set_text(lbl, (std::to_string(val) + "%").c_str());
            }
            s->pendingBright = val;
            if (!s->brightTimer) {
                s->brightTimer = g_timeout_add(45, +[](gpointer dd) -> gboolean {
                    auto* ss = static_cast<BatteryPopoverState*>(dd);
                    ss->brightTimer = 0;
                    if (ss->pendingBright >= 5) {
                        setBacklightPercent(ss->cachedBl, ss->pendingBright);
                        ss->pendingBright = -1;
                    }
                    return G_SOURCE_REMOVE;
                }, s);
            }
        }), st);

        gtk_box_append(GTK_BOX(st->content), brRow);
    }

    // 3. Planos de Energia
    GtkWidget* sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "sl-bat-sep");
    gtk_box_append(GTK_BOX(st->content), sep2);

    GtkWidget* ppTitle = gtk_label_new(trBat(st, "bat.power_profile", "PLANO DE ENERGIA").c_str());
    gtk_widget_add_css_class(ppTitle, "sl-bat-sec");
    gtk_label_set_xalign(GTK_LABEL(ppTitle), 0.0f);
    gtk_box_append(GTK_BOX(st->content), ppTitle);

    struct ProfSpec {
        const char* id;
        const char* icon;
        std::string title;
        std::string desc;
    };
    std::string blurAction = cfg.value("power_saver_blur_action", "static");
    std::string saverDesc = (blurAction == "off")
        ? trBat(st, "bat.prof.saver_desc_off", "Reduz consumo da CPU e desliga o blur")
        : (blurAction == "keep")
            ? trBat(st, "bat.prof.saver_desc_keep", "Reduz consumo da CPU (mantém o blur)")
            : trBat(st, "bat.prof.saver_desc", "Reduz consumo da CPU e pausa blur dinâmico");

    std::vector<ProfSpec> specs = {
        {"power-saver", "󰌪", trBat(st, "bat.prof.saver", "Economia de Energia"), saverDesc},
        {"balanced", "󰗑", trBat(st, "bat.prof.balanced", "Equilibrado"),
         trBat(st, "bat.prof.balanced_desc", "Equilíbrio ideal entre bateria e fluidez")},
        {"performance", "󰓅", trBat(st, "bat.prof.perf", "Alto Desempenho"),
         trBat(st, "bat.prof.perf_desc", "Prioriza potência máxima do processador")},
    };

    GtkWidget* ppList = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
    gtk_widget_set_margin_top(ppList, 3);
    for (const auto& sp : specs) {
        if (std::find(pb.available.begin(), pb.available.end(), sp.id) == pb.available.end()) continue;
        bool isAct = (pb.current == sp.id);

        GtkWidget* btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "sl-bat-row");
        if (isAct) gtk_widget_add_css_class(btn, "active");

        GtkWidget* row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        GtkWidget* badge = gtk_label_new(sp.icon);
        gtk_widget_add_css_class(badge, "sl-bat-badge");
        if (isAct) gtk_widget_add_css_class(badge, "active");
        gtk_box_append(GTK_BOX(row), badge);

        GtkWidget* txtBox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(txtBox, TRUE);
        GtkWidget* tLbl = gtk_label_new(sp.title.c_str());
        gtk_widget_add_css_class(tLbl, "sl-bat-row-title");
        gtk_label_set_xalign(GTK_LABEL(tLbl), 0.0f);
        gtk_box_append(GTK_BOX(txtBox), tLbl);

        GtkWidget* dLbl = gtk_label_new(sp.desc.c_str());
        gtk_widget_add_css_class(dLbl, "sl-bat-row-desc");
        gtk_label_set_xalign(GTK_LABEL(dLbl), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(dLbl), TRUE);
        gtk_box_append(GTK_BOX(txtBox), dLbl);
        gtk_box_append(GTK_BOX(row), txtBox);

        if (isAct) {
            GtkWidget* chk = gtk_label_new("✓");
            gtk_widget_add_css_class(chk, "sl-bat-row-title");
            gtk_box_append(GTK_BOX(row), chk);
        }
        gtk_button_set_child(GTK_BUTTON(btn), row);

        struct ProfClick { BatteryPopoverState* st; std::string profile; };
        auto* payload = new ProfClick{st, sp.id};
        auto onProfClick = +[](GtkButton*, gpointer d) {
            auto* p = static_cast<ProfClick*>(d);
            PowerBackend curPb = readPowerBackend();
            applyPowerProfile(curPb, p->profile);
            // Reconstroi após pequeno atraso para o daemon refletir o novo estado
            g_timeout_add(160, +[](gpointer s) -> gboolean {
                auto* stp = static_cast<BatteryPopoverState*>(s);
                if (stp && stp->isOpen) rebuildBatteryPopover(stp);
                return G_SOURCE_REMOVE;
            }, p->st);
        };
        auto onProfFree = +[](gpointer d, GClosure*) { delete static_cast<ProfClick*>(d); };
        g_signal_connect_data(
            btn, "clicked",
            G_CALLBACK(onProfClick),
            payload,
            onProfFree,
            G_CONNECT_DEFAULT);

        gtk_box_append(GTK_BOX(ppList), btn);
    }
    gtk_box_append(GTK_BOX(st->content), ppList);

    if (pb.kind == "none") {
        GtkWidget* hint = gtk_label_new(
            trBat(st, "bat.ppd_missing", "Dica: instale power-profiles-daemon para controle de CPU pelo kernel.").c_str());
        gtk_widget_add_css_class(hint, "sl-bat-hint");
        gtk_label_set_xalign(GTK_LABEL(hint), 0.0f);
        gtk_label_set_wrap(GTK_LABEL(hint), TRUE);
        gtk_widget_set_margin_top(hint, 4);
        gtk_box_append(GTK_BOX(st->content), hint);
    }

    // 4. Suspensão Automática (somente notebooks)
    if (bat.present) {
        GtkWidget* sep3 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep3, "sl-bat-sep");
        gtk_box_append(GTK_BOX(st->content), sep3);

        GtkWidget* susTitle = gtk_label_new(trBat(st, "bat.auto_suspend", "SUSPENSÃO AUTOMÁTICA").c_str());
        gtk_widget_add_css_class(susTitle, "sl-bat-sec");
        gtk_label_set_xalign(GTK_LABEL(susTitle), 0.0f);
        gtk_box_append(GTK_BOX(st->content), susTitle);

        int curMins = cfg.value("auto_suspend_minutes", 0);
        GtkWidget* pillRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
        gtk_box_set_homogeneous(GTK_BOX(pillRow), TRUE);
        gtk_widget_set_margin_top(pillRow, 4);

        const std::pair<int, std::string> opts[] = {
            {0,  trBat(st, "bat.suspend.never", "Nunca")},
            {5,  "5m"},
            {10, "10m"},
            {15, "15m"},
            {30, "30m"},
        };
        for (const auto& [mins, lbl] : opts) {
            GtkWidget* pbBtn = gtk_button_new_with_label(lbl.c_str());
            gtk_widget_add_css_class(pbBtn, "sl-bat-pill");
            if (curMins == mins) gtk_widget_add_css_class(pbBtn, "active");

            struct SuspendClick { BatteryPopoverState* st; int mins; };
            auto* pay = new SuspendClick{st, mins};
            auto onSuspClick = +[](GtkButton*, gpointer d) {
                auto* p = static_cast<SuspendClick*>(d);
                json c = loadSettingsJson();
                c["auto_suspend_minutes"] = p->mins;
                saveSettingsJson(c);
                applyAutoSuspendMinutes(p->mins, true);
                rebuildBatteryPopover(p->st);
            };
            auto onSuspFree = +[](gpointer d, GClosure*) { delete static_cast<SuspendClick*>(d); };
            g_signal_connect_data(
                pbBtn, "clicked",
                G_CALLBACK(onSuspClick),
                pay,
                onSuspFree,
                G_CONNECT_DEFAULT);
            gtk_box_append(GTK_BOX(pillRow), pbBtn);
        }
        gtk_box_append(GTK_BOX(st->content), pillRow);

        if (!hasCommand("swayidle") && curMins > 0) {
            GtkWidget* sh = gtk_label_new(
                trBat(st, "bat.swayidle_missing", "Instale 'swayidle' (sudo pacman -S swayidle) para ativar suspensão automática.").c_str());
            gtk_widget_add_css_class(sh, "sl-bat-hint");
            gtk_label_set_xalign(GTK_LABEL(sh), 0.0f);
            gtk_label_set_wrap(GTK_LABEL(sh), TRUE);
            gtk_widget_set_margin_top(sh, 3);
            gtk_box_append(GTK_BOX(st->content), sh);
        }
    }

    // 5. Rodapé: Toggle de porcentagem na barra
    if (bat.present) {
        GtkWidget* sep4 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep4, "sl-bat-sep");
        gtk_box_append(GTK_BOX(st->content), sep4);

        GtkWidget* foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* pctSwLbl = gtk_label_new(trBat(st, "bat.show_pct", "Mostrar porcentagem na barra").c_str());
        gtk_widget_add_css_class(pctSwLbl, "sl-bat-row-title");
        gtk_label_set_xalign(GTK_LABEL(pctSwLbl), 0.0f);
        gtk_widget_set_hexpand(pctSwLbl, TRUE);
        gtk_box_append(GTK_BOX(foot), pctSwLbl);

        GtkWidget* sw = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(sw), cfg.value("show_battery_percentage", true));
        g_signal_connect(sw, "state-set", G_CALLBACK(+[](GtkSwitch*, gboolean active, gpointer) -> gboolean {
            json c = loadSettingsJson();
            c["show_battery_percentage"] = static_cast<bool>(active);
            saveSettingsJson(c);
            signalWaybarBattery();
            return FALSE;
        }), nullptr);
        gtk_box_append(GTK_BOX(foot), sw);
        gtk_box_append(GTK_BOX(st->content), foot);
    }

    // 6. Atalho para Ajustes de Energia
    {
        GtkWidget* sep5 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep5, "sl-bat-sep");
        gtk_box_append(GTK_BOX(st->content), sep5);

        GtkWidget* cfgBtn = gtk_button_new_with_label(
            trBat(st, "bat.open_settings", "Ajustes de Energia...").c_str());
        gtk_widget_add_css_class(cfgBtn, "sl-bat-row");
        g_signal_connect(cfgBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
            auto* s = static_cast<BatteryPopoverState*>(d);
            closeBatteryPopover(s);
            spawnArgv({homeDir() + "/.local/bin/snowleopard-settings", "--tab", "power"});
        }), st);
        gtk_box_append(GTK_BOX(st->content), cfgBtn);
    }
}

static void toggleBatteryPopover(BatteryPopoverState* st) {
    if (!st || !st->win) return;
    if (st->isOpen) {
        closeBatteryPopover(st);
        return;
    }

    closeOtherPopovers("battery");
    applyBatteryCss(st);

    if (GdkMonitor* mon = activeMonitorForPopover()) {
        gtk_layer_set_monitor(st->win, mon);
        g_object_unref(mon);
    }

    rebuildBatteryPopover(st);
    st->isOpen = true;
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "battery\n";
    }
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);

    // Atualiza dados ao vivo a cada 4s enquanto o popover estiver aberto
    if (st->refreshTimer) g_source_remove(st->refreshTimer);
    st->refreshTimer = g_timeout_add_seconds(4, +[](gpointer d) -> gboolean {
        auto* s = static_cast<BatteryPopoverState*>(d);
        if (!s || !s->isOpen) return G_SOURCE_REMOVE;
        rebuildBatteryPopover(s);
        return G_SOURCE_CONTINUE;
    }, st);
}

static gboolean onBatSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<BatteryPopoverState*>(d);
    char buf[128];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();

    if (msg == "close") closeBatteryPopover(st);
    else if (msg == "reload") {
        applyBatteryCss(st);
        if (st->isOpen) rebuildBatteryPopover(st);
    } else if (msg == "sync-suspend") {
        if (st->isLaptop) {
            json cfg = loadSettingsJson();
            applyAutoSuspendMinutes(cfg.value("auto_suspend_minutes", 0), true);
        }
        if (st->isOpen) rebuildBatteryPopover(st);
    } else if (msg == "toggle") toggleBatteryPopover(st);
    return G_SOURCE_CONTINUE;
}

} // namespace

extern "C" int sl_battery_cli_status() {
    json cfg = loadSettingsJson();
    if (!cfg.value("show_battery_menubar", true)) {
        std::cout << "{\"text\":\"\",\"class\":\"hidden\"}\n";
        return 0;
    }

    BatteryInfo bat = readBatteryInfo();
    if (!bat.present) {
        std::cout << "{\"text\":\"\",\"class\":\"hidden\"}\n";
        return 0;
    }

    bool showPct = cfg.value("show_battery_percentage", true);
    std::string ico = batteryIconFor(bat.percent, bat.status);
    std::string text = showPct ? (ico + " " + std::to_string(bat.percent) + "%") : ico;

    std::string cls = "high";
    if (bat.status == "Charging") cls = "charging";
    else if (bat.status == "Full" || bat.status == "Not charging") cls = "full";
    else if (bat.percent <= 10) cls = "critical";
    else if (bat.percent <= 20) cls = "low";
    else if (bat.percent <= 50) cls = "medium";

    json out = {{"text", text}, {"class", cls}};
    std::cout << out.dump() << "\n";
    return 0;
}

static void applyAutoPowerProfileForSource(bool acOnline) {
    json cfg = loadSettingsJson();
    std::string target = acOnline
        ? cfg.value("power_profile_on_ac", "none")
        : cfg.value("power_profile_on_battery", "none");
    if (target != "power-saver" && target != "balanced" && target != "performance") return;

    PowerBackend pb = readPowerBackend();
    if (pb.current != target) {
        // Em background não dispara pkexec interativo; aplica se PPD/tuned/gravável + blur
        applyPowerProfile(pb, target, false);
    }
}

extern "C" void sl_battery_init(GtkApplication* app) {
    if (g_bat) return;
    g_bat = new BatteryPopoverState();
    auto* st = g_bat;
    st->app = app;
    BatteryInfo initBat = readBatteryInfo();
    st->isLaptop = initBat.present;
    st->lastAcOnline = initBat.acOnline;
    applyBatteryCss(st);

    // Inicia suspensão automática / bloqueio ao acordar + monitor AC/Bateria (somente notebooks)
    if (st->isLaptop) {
        json cfg = loadSettingsJson();
        int mins = cfg.value("auto_suspend_minutes", 0);
        applyAutoSuspendMinutes(mins, true);

        applyAutoPowerProfileForSource(st->lastAcOnline);

        st->acWatchTimer = g_timeout_add_seconds(3, +[](gpointer d) -> gboolean {
            auto* s = static_cast<BatteryPopoverState*>(d);
            if (!s) return G_SOURCE_REMOVE;
            BatteryInfo cur = readBatteryInfo();
            if (cur.present && cur.acOnline != s->lastAcOnline) {
                s->lastAcOnline = cur.acOnline;
                applyAutoPowerProfileForSource(cur.acOnline);
                signalWaybarBattery();
                if (s->isOpen) rebuildBatteryPopover(s);
            }
            return G_SOURCE_CONTINUE;
        }, st);
    }

    GtkWidget* w = gtk_application_window_new(app);
    st->win = GTK_WINDOW(w);
    gtk_window_set_decorated(st->win, FALSE);
    gtk_window_set_resizable(st->win, TRUE);
    gtk_widget_add_css_class(w, "sl-bat-win");

    gtk_layer_init_for_window(st->win);
    gtk_layer_set_namespace(st->win, "snowleopard-popover");
    gtk_layer_set_layer(st->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(st->win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(st->win, GTK_LAYER_SHELL_EDGE_TOP, 30);
    gtk_layer_set_exclusive_zone(st->win, -1);
    gtk_layer_set_keyboard_mode(st->win, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkWidget* backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(backdrop, TRUE);
    gtk_widget_set_vexpand(backdrop, TRUE);
    gtk_window_set_child(st->win, backdrop);

    st->card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(st->card, "sl-bat-card");
    gtk_widget_set_halign(st->card, GTK_ALIGN_END);
    gtk_widget_set_valign(st->card, GTK_ALIGN_START);
    gtk_widget_set_margin_top(st->card, 6);
    gtk_widget_set_margin_end(st->card, 118);
    gtk_box_append(GTK_BOX(backdrop), st->card);

    st->content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_box_append(GTK_BOX(st->card), st->content);

    // Clique fora fecha o popover
    GtkGesture* gClick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gClick), 0);
    g_signal_connect(gClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, int, double x, double y, gpointer d) {
        auto* s = static_cast<BatteryPopoverState*>(d);
        GtkWidget* picked = gtk_widget_pick(GTK_WIDGET(s->win), x, y, GTK_PICK_DEFAULT);
        bool inside = (picked == s->card) || (picked && gtk_widget_is_ancestor(picked, s->card));
        if (!inside) closeBatteryPopover(s);
    }), st);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(gClick));

    GtkEventController* kCtrl = gtk_event_controller_key_new();
    g_signal_connect(kCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint keyval, guint, GdkModifierType, gpointer d) -> gboolean {
        if (keyval == GDK_KEY_Escape) {
            closeBatteryPopover(static_cast<BatteryPopoverState*>(d));
            return TRUE;
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(w, kCtrl);

    // Socket de controle
    std::string sp = batSockPath();
    unlink(sp.c_str());
    st->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (st->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(st->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(st->sockFd);
            g_io_add_watch(ch, G_IO_IN, onBatSocket, st);
            g_io_channel_unref(ch);
        }
    }
}

extern "C" void sl_battery_reload() {
    applyBatteryCss(g_bat);
}

extern "C" void sl_battery_shutdown() {
    if (!g_bat) return;
    if (g_bat->refreshTimer) g_source_remove(g_bat->refreshTimer);
    if (g_bat->brightTimer) g_source_remove(g_bat->brightTimer);
    if (g_bat->acWatchTimer) g_source_remove(g_bat->acWatchTimer);
    if (g_bat->isLaptop) stopSwayidle();
    if (g_bat->cssProv) g_object_unref(g_bat->cssProv);
    if (g_bat->sockFd >= 0) close(g_bat->sockFd);
    unlink(batSockPath().c_str());
    delete g_bat;
    g_bat = nullptr;
}
