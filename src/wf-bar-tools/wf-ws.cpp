#include <nlohmann/json.hpp>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <dirent.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using json = nlohmann::json;

static std::string find_socket() {
    const char* env = std::getenv("WAYFIRE_SOCKET");
    if (!env || !*env) env = std::getenv("_WAYFIRE_SOCKET");
    struct stat st{};
    if (env && *env && stat(env, &st) == 0) return env;

    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    std::string dir = (rt && *rt) ? rt : ("/run/user/" + std::to_string(getuid()));
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if (wd && *wd) {
        std::string cand = dir + "/wayfire-" + wd + "-.socket";
        if (stat(cand.c_str(), &st) == 0) return cand;
    }
    DIR* d = opendir(dir.c_str());
    if (!d) return "";
    std::string best;
    time_t best_m = 0;
    while (auto* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.rfind("wayfire-", 0) == 0 && n.size() > 7 && n.substr(n.size() - 7) == ".socket") {
            std::string p = dir + "/" + n;
            if (stat(p.c_str(), &st) == 0 && st.st_mtime >= best_m) {
                best_m = st.st_mtime;
                best = p;
            }
        }
    }
    closedir(d);
    return best;
}

static int connect_wf(const std::string& path, int timeout_sec) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (timeout_sec > 0) {
        timeval tv{timeout_sec, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool send_all(int fd, const void* buf, size_t n) {
    const char* p = static_cast<const char*>(buf);
    while (n > 0) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w <= 0) return false;
        p += w;
        n -= static_cast<size_t>(w);
    }
    return true;
}

static bool recv_all(int fd, void* buf, size_t n) {
    char* p = static_cast<char*>(buf);
    while (n > 0) {
        ssize_t r = recv(fd, p, n, 0);
        if (r <= 0) return false;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return true;
}

static bool send_json(int fd, const json& j) {
    std::string s = j.dump();
    uint32_t len = static_cast<uint32_t>(s.size());
    return send_all(fd, &len, 4) && send_all(fd, s.data(), s.size());
}

static bool recv_json(int fd, json& out) {
    uint32_t len = 0;
    if (!recv_all(fd, &len, 4) || len == 0 || len > 16 * 1024 * 1024) return false;
    std::string buf(len, '\0');
    if (!recv_all(fd, buf.data(), len)) return false;
    try {
        out = json::parse(buf);
        return true;
    } catch (...) {
        return false;
    }
}

static json ipc_call(const std::string& sock, const std::string& method, const json& data = json::object()) {
    int fd = connect_wf(sock, 2);
    if (fd < 0) return nullptr;
    json req = {{"method", method}, {"data", data}};
    json resp;
    bool ok = send_json(fd, req) && recv_json(fd, resp);
    close(fd);
    return ok ? resp : json(nullptr);
}

static std::pair<int, int> get_output_and_ws(const std::string& sock, bool prefer_cursor = false) {
    json outputs = ipc_call(sock, "window-rules/list-outputs");
    if (!outputs.is_array() || outputs.empty()) return {1, 0};

    const char* env_out = std::getenv("WAYBAR_OUTPUT_NAME");
    std::string target_name = (env_out && *env_out) ? env_out : "";

    auto extract = [](const json& o) -> std::pair<int, int> {
        int id = o.value("id", 1);
        int wx = o.contains("workspace") && o["workspace"].is_object() ? o["workspace"].value("x", 0) : 0;
        return {id, wx};
    };

    if (!target_name.empty() && !prefer_cursor) {
        for (const auto& o : outputs) {
            if (o.value("name", "") == target_name) return extract(o);
        }
    }

    json cp = ipc_call(sock, "window-rules/get_cursor_position");
    if (cp.is_object() && cp.contains("pos") && cp["pos"].is_object()) {
        double cx = cp["pos"].value("x", -1.0);
        double cy = cp["pos"].value("y", -1.0);
        for (const auto& o : outputs) {
            if (!o.contains("geometry")) continue;
            const auto& g = o["geometry"];
            double gx = g.value("x", 0.0), gy = g.value("y", 0.0);
            double gw = g.value("width", 0.0), gh = g.value("height", 0.0);
            if (cx >= gx && cx < gx + gw && cy >= gy && cy < gy + gh) return extract(o);
        }
    }

    if (!target_name.empty()) {
        for (const auto& o : outputs) {
            if (o.value("name", "") == target_name) return extract(o);
        }
    }

    for (const auto& o : outputs) {
        if (o.contains("geometry") && o["geometry"].value("x", 1.0) == 0.0 && o["geometry"].value("y", 1.0) == 0.0) {
            return extract(o);
        }
    }
    return extract(outputs[0]);
}

static void emit(int ws_num, int active_x) {
    bool act = (active_x == ws_num - 1);
    std::printf("{\"text\":\"%d\",\"class\":\"%s\"}\n", ws_num, act ? "active" : "inactive");
    std::fflush(stdout);
}

int main(int argc, char** argv) {
    if (argc < 2) return 1;
    std::string cmd = argv[1];

    if (cmd == "focused-output") {
        std::string sock = find_socket();
        if (sock.empty()) return 1;
        json outputs = ipc_call(sock, "window-rules/list-outputs");
        if (outputs.is_array() && !outputs.empty()) {
            json cp = ipc_call(sock, "window-rules/get_cursor_position");
            if (cp.is_object() && cp.contains("pos") && cp["pos"].is_object()) {
                double cx = cp["pos"].value("x", -1.0);
                double cy = cp["pos"].value("y", -1.0);
                for (const auto& o : outputs) {
                    if (!o.contains("geometry")) continue;
                    const auto& g = o["geometry"];
                    double gx = g.value("x", 0.0), gy = g.value("y", 0.0);
                    double gw = g.value("width", 0.0), gh = g.value("height", 0.0);
                    if (cx >= gx && cx < gx + gw && cy >= gy && cy < gy + gh) {
                        std::string nm = o.value("name", "");
                        if (!nm.empty()) {
                            std::printf("%s\n", nm.c_str());
                            return 0;
                        }
                    }
                }
            }
        }
        json foc = ipc_call(sock, "window-rules/get-focused-output");
        if (foc.is_object() && foc.contains("info") && foc["info"].is_object()) {
            std::string nm = foc["info"].value("name", "");
            if (!nm.empty()) {
                std::printf("%s\n", nm.c_str());
                return 0;
            }
        }
        if (outputs.is_array() && !outputs.empty()) {
            std::string nm = outputs[0].value("name", "");
            if (!nm.empty()) {
                std::printf("%s\n", nm.c_str());
                return 0;
            }
        }
        return 1;
    }

    if (cmd == "next" || cmd == "prev") {
        std::string sock = find_socket();
        if (sock.empty()) return 0;
        auto [oid, cur_x] = get_output_and_ws(sock, true);
        int nx = std::clamp(cur_x + (cmd == "next" ? 1 : -1), 0, 3);
        if (nx != cur_x) {
            ipc_call(sock, "vswitch/set-workspace", {{"x", nx}, {"y", 0}, {"output-id", oid}});
        }
        return 0;
    }

    if (argc < 3) return 1;
    int ws_num = std::atoi(argv[2]);

    if (cmd == "goto") {
        std::string sock = find_socket();
        if (sock.empty()) return 0;
        auto [oid, _] = get_output_and_ws(sock, true);
        ipc_call(sock, "vswitch/set-workspace", {{"x", ws_num - 1}, {"y", 0}, {"output-id", oid}});
        return 0;
    }

    if (cmd == "watch") {
        while (true) {
            std::string sock = find_socket();
            if (sock.empty()) {
                emit(ws_num, 0);
                sleep(1);
                continue;
            }
            auto [_, cur_x] = get_output_and_ws(sock, false);
            emit(ws_num, cur_x);

            int fd = connect_wf(sock, 0);
            if (fd < 0) {
                usleep(500000);
                continue;
            }
            json watch_req = {
                {"method", "window-rules/events/watch"},
                {"data", {{"events", {"wset-workspace-changed"}}}}
            };
            json ack;
            if (!send_json(fd, watch_req) || !recv_json(fd, ack) || ack.value("result", "") != "ok") {
                close(fd);
                usleep(500000);
                continue;
            }
            json ev;
            while (recv_json(fd, ev)) {
                if (ev.is_object() && ev.value("event", "") == "wset-workspace-changed") {
                    auto [_o, nx] = get_output_and_ws(sock, false);
                    emit(ws_num, nx);
                }
            }
            close(fd);
            usleep(500000);
        }
    }
    return 0;
}
