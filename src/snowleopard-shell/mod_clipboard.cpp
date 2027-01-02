// Snow Leopard Modernized — Native C++17 GTK4 Clipboard Manager (cliphist + wl-copy + wtype)
// Ultra-light resident module inside snowleopard-shell (< 0.3ms toggle via Super+V).

#include "shell.hpp"

#include <gtk4-layer-shell.h>
#include <set>

namespace {

using namespace sl;

static constexpr size_t MAX_UNPINNED_ITEMS = 10;

struct ClipItem {
    std::string rawLine;   // "<id>\t<preview>" (exato para passar ao cliphist decode/delete)
    std::string preview;
    std::string imagePath; // preenchido quando o item aponta para um arquivo de imagem local (ex.: copiado pelo Nemo)
    std::string videoPath; // preenchido quando o item aponta para um arquivo de vídeo local (ex.: copiado pelo Nemo)
    bool isImage  = false;
    bool isVideo  = false;
    bool isPinned = false;
};

struct ClipState {
    GtkApplication* app = nullptr;
    GtkWindow*      win = nullptr;
    GtkWindow*      dismissWin = nullptr;
    GtkCssProvider* cssProv = nullptr;
    GtkEntry*       searchEntry = nullptr;
    GtkListBox*     listBox = nullptr;
    GtkLabel*       countLbl = nullptr;
    int             sockFd = -1;
    bool            isOpen = false;
    std::set<std::string> pins;
    std::vector<ClipItem> allItems;
    std::vector<ClipItem> filtered;
};

static ClipState* g_clip = nullptr;

static const char* CLIP_BASE_CSS = R"CSS(
window.clip-window {
    background-color: transparent;
    background-image: none;
    color: #161b22;
    font-family: "Inter", "SF Pro Text", "Adwaita Sans", sans-serif;
}
window.clip-window box.clip-card {
    background-image: linear-gradient(
        to bottom,
        rgba(246, 248, 252, 0.88) 0%,
        rgba(236, 240, 248, 0.86) 100%
    );
    border: 1px solid rgba(255, 255, 255, 0.72);
    border-radius: 14px;
    box-shadow:
        0 18px 44px rgba(0, 0, 0, 0.28),
        inset 0 1px 0 rgba(255, 255, 255, 0.78);
    padding: 12px 14px 12px 14px;
}
window.clip-window label.clip-title {
    color: #1c2430;
    font-size: 13px;
    font-weight: 700;
}
window.clip-window label.clip-count {
    color: #5b6678;
    font-size: 11px;
    font-weight: 600;
}
window.clip-window entry.clip-search {
    background: rgba(255, 255, 255, 0.88);
    border: 1px solid rgba(120, 134, 154, 0.40);
    border-radius: 8px;
    padding: 5px 10px;
    min-height: 30px;
    color: #1c2430;
    font-size: 12.5px;
}
window.clip-window button.clip-pill {
    background-image: linear-gradient(to bottom, rgba(255, 255, 255, 0.88), rgba(232, 238, 246, 0.88));
    border: 1px solid rgba(120, 134, 154, 0.42);
    border-radius: 7px;
    padding: 3px 10px;
    min-height: 24px;
    color: #1c2430;
    font-size: 11.5px;
    font-weight: 600;
}
window.clip-window list.clip-list {
    background: transparent;
}
window.clip-window list.clip-list > row {
    background: rgba(255, 255, 255, 0.52);
    border: 1px solid rgba(120, 134, 154, 0.22);
    border-radius: 9px;
    padding: 7px 10px;
    margin: 3px 2px;
    color: #1c2430;
}
window.clip-window list.clip-list > row:hover {
    background: rgba(255, 255, 255, 0.86);
    border-color: rgba(120, 134, 154, 0.38);
}
window.clip-window label.clip-item-text {
    color: inherit;
    font-size: 12.5px;
}
window.clip-window label.clip-empty {
    color: #5b6678;
    font-size: 12px;
    padding: 24px 8px;
}
window.clip-window button.clip-del-btn {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 0 6px;
    min-width: 22px;
    min-height: 22px;
    color: #6b7688;
    font-size: 13px;
    font-weight: 700;
}
window.clip-window button.clip-del-btn:hover,
window.clip-window button.clip-pin-btn:hover {
    background: rgba(0, 0, 0, 0.10);
    color: #161b22;
}
window.clip-window button.clip-pin-btn {
    background: transparent;
    border: none;
    border-radius: 6px;
    padding: 0 5px;
    min-width: 24px;
    min-height: 22px;
    color: #6b7688;
    font-family: "JetBrainsMono Nerd Font Propo", "JetBrainsMono Nerd Font", sans-serif;
    font-size: 12px;
}
window.clip-window scrollbar,
window.clip-window scrollbar trough {
    background: transparent;
    border: none;
    box-shadow: none;
}
window.clip-window scrollbar slider {
    background: rgba(40, 48, 61, 0.26);
    border-radius: 999px;
    min-width: 6px;
    min-height: 28px;
    margin: 2px;
}
window.clip-window scrollbar slider:hover {
    background: rgba(40, 48, 61, 0.46);
    min-width: 7px;
}
)CSS";

static const char* CLIP_DARK_CSS = R"CSS(
window.clip-window {
    color: #f0f0f0;
}
window.clip-window box.clip-card {
    background-image: linear-gradient(
        to bottom,
        rgba(38, 38, 38, 0.90) 0%,
        rgba(24, 24, 24, 0.88) 100%
    );
    border: 1px solid rgba(255, 255, 255, 0.16);
    box-shadow:
        0 20px 48px rgba(0, 0, 0, 0.56),
        inset 0 1px 0 rgba(255, 255, 255, 0.10);
}
window.clip-window label.clip-title { color: #f0f0f0; }
window.clip-window label.clip-count { color: #9a9a9a; }
window.clip-window entry.clip-search {
    background: rgba(20, 20, 20, 0.86);
    border-color: rgba(255, 255, 255, 0.16);
    color: #f0f0f0;
}
window.clip-window button.clip-pill {
    background-image: linear-gradient(to bottom, rgba(62, 62, 62, 0.88), rgba(44, 44, 44, 0.88));
    border-color: rgba(255, 255, 255, 0.16);
    color: #f0f0f0;
}
window.clip-window list.clip-list > row {
    background: rgba(44, 44, 44, 0.72);
    border-color: rgba(255, 255, 255, 0.10);
    color: #f0f0f0;
}
window.clip-window list.clip-list > row:hover {
    background: rgba(62, 62, 62, 0.88);
    border-color: rgba(255, 255, 255, 0.18);
}
window.clip-window label.clip-empty { color: #9a9a9a; }
window.clip-window button.clip-del-btn,
window.clip-window button.clip-pin-btn { color: #9a9a9a; }
window.clip-window button.clip-del-btn:hover,
window.clip-window button.clip-pin-btn:hover {
    background: rgba(255, 255, 255, 0.14);
    color: #ffffff;
}
window.clip-window scrollbar slider {
    background: rgba(255, 255, 255, 0.22);
}
window.clip-window scrollbar slider:hover {
    background: rgba(255, 255, 255, 0.38);
}
)CSS";

static std::string clipSockPath() {
    return runtimeDir() + "/snowleopard-clipboard.sock";
}

static std::string toLowerUtf8(const std::string& s) {
    gchar* lo = g_utf8_strdown(s.c_str(), static_cast<gssize>(s.size()));
    std::string out = lo ? std::string(lo) : s;
    g_free(lo);
    return out;
}

static std::string runCapture(const std::string& cmd) {
    std::string out;
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) return out;
    char buf[4096];
    while (size_t n = std::fread(buf, 1, sizeof(buf), fp)) {
        out.append(buf, n);
        if (out.size() > 512 * 1024) break;
    }
    pclose(fp);
    return out;
}

static void pipeToCmd(const std::string& cmd, const std::string& input) {
    FILE* fp = popen(cmd.c_str(), "w");
    if (!fp) return;
    if (!input.empty()) {
        std::fwrite(input.data(), 1, input.size(), fp);
    }
    pclose(fp);
}

static void applyClipTheme(ClipState* st) {
    if (!st) return;
    json cfg = loadSettingsJson();
    bool dark = cfg.value("dark_mode", false);
    AccentPal pal = buildAccentPal(cfg.value("accent_color", "#2080eb"));

    if (!st->cssProv) {
        st->cssProv = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(st->cssProv), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }

    std::ostringstream css;
    css << CLIP_BASE_CSS;
    if (dark) css << "\n" << CLIP_DARK_CSS;
    css << "\nwindow.clip-dismiss-window, box.clip-dismiss-bg { background: rgba(0, 0, 0, 0.004); }\n"
        << "window.clip-window list.clip-list > row:selected {\n"
        << "  background-image: linear-gradient(to bottom, " << pal.light << " 0%, " << pal.base << " 100%);\n"
        << "  border-color: " << pal.rgba45 << "; color: #ffffff;\n}\n"
        << "window.clip-window list.clip-list > row:selected button.clip-del-btn,\n"
        << "window.clip-window list.clip-list > row:selected button.clip-pin-btn { color: rgba(255, 255, 255, 0.85); }\n"
        << "window.clip-window button.clip-pin-btn.pinned { color: " << pal.base << "; }\n"
        << "window.clip-window list.clip-list > row.clip-pinned { border-color: " << pal.rgba45 << "; }\n"
        << "window.clip-window list.clip-list > row:selected button.clip-pin-btn.pinned { color: #ffffff; }\n"
        << "window.clip-window button.clip-pill:hover {\n"
        << "  background-image: linear-gradient(to bottom, " << pal.light << " 0%, " << pal.base << " 100%);\n"
        << "  border-color: " << pal.rgba45 << "; color: #ffffff;\n}\n";

    gtk_css_provider_load_from_string(st->cssProv, css.str().c_str());
}

static void clipClose(ClipState* st) {
    if (!st) return;
    st->isOpen = false;
    unlink((runtimeDir() + "/snowleopard-overlay-open").c_str());
    if (st->dismissWin) gtk_widget_set_visible(GTK_WIDGET(st->dismissWin), FALSE);
    if (st->win) gtk_widget_set_visible(GTK_WIDGET(st->win), FALSE);
}

static void rebuildClipRows(ClipState* st);

static std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::string trimClip(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.pop_back();
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    return s.substr(i);
}

static std::string mimeForImageExt(const std::string& ext) {
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".webp") return "image/webp";
    if (ext == ".gif") return "image/gif";
    if (ext == ".bmp") return "image/bmp";
    if (ext == ".avif") return "image/avif";
    if (ext == ".tif" || ext == ".tiff") return "image/tiff";
    return "";
}

static std::string mimeForVideoExt(const std::string& ext) {
    if (ext == ".mp4" || ext == ".m4v") return "video/mp4";
    if (ext == ".webm") return "video/webm";
    if (ext == ".mkv") return "video/x-matroska";
    if (ext == ".mov") return "video/quicktime";
    if (ext == ".avi") return "video/x-msvideo";
    if (ext == ".wmv") return "video/x-ms-wmv";
    if (ext == ".flv") return "video/x-flv";
    if (ext == ".mpg" || ext == ".mpeg") return "video/mpeg";
    if (ext == ".ogv") return "video/ogg";
    if (ext == ".3gp") return "video/3gpp";
    return "";
}

static bool isSupportedImagePath(const std::string& p) {
    if (p.empty() || p[0] != '/') return false;
    std::string ext = toLowerAscii(fs::path(p).extension().string());
    if (mimeForImageExt(ext).empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

static bool isSupportedVideoPath(const std::string& p) {
    if (p.empty() || p[0] != '/') return false;
    std::string ext = toLowerAscii(fs::path(p).extension().string());
    if (mimeForVideoExt(ext).empty()) return false;
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

static std::string uriToLocalPath(const std::string& uri) {
    if (uri.rfind("file://", 0) != 0) return "";
    gchar* path = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
    if (!path) return "";
    std::string out(path);
    g_free(path);
    return out;
}

static std::string extractSingleLocalPath(const std::string& rawText) {
    std::string s = trimClip(rawText);
    if (s.empty()) return "";

    // 1. Tag HTML <img ... src="file:///..." ...>
    std::string low = toLowerAscii(s);
    if (low.find("<img") != std::string::npos) {
        size_t srcPos = low.find("src=");
        if (srcPos != std::string::npos) {
            size_t qPos = srcPos + 4;
            while (qPos < s.size() && (s[qPos] == ' ' || s[qPos] == '\t')) ++qPos;
            if (qPos < s.size() && (s[qPos] == '"' || s[qPos] == '\'')) {
                char quote = s[qPos];
                size_t endPos = s.find(quote, qPos + 1);
                if (endPos != std::string::npos) {
                    std::string val = s.substr(qPos + 1, endPos - qPos - 1);
                    std::string local = uriToLocalPath(val);
                    if (!local.empty()) return local;
                }
            }
        }
    }

    // 2. Linhas (ignora comentários e cabeçalho copy/cut de x-special/gnome-copied-files)
    std::istringstream iss(s);
    std::string line;
    std::vector<std::string> candidates;
    while (std::getline(iss, line)) {
        std::string t = trimClip(line);
        if (t.empty() || t[0] == '#') continue;
        std::string tl = toLowerAscii(t);
        if (tl == "copy" || tl == "cut") continue;
        candidates.push_back(t);
    }
    if (candidates.size() != 1) return "";

    std::string cand = candidates[0];
    if (cand.rfind("file://", 0) == 0) {
        return uriToLocalPath(cand);
    }
    if (cand.size() > 2 && cand[0] == '~' && cand[1] == '/') {
        cand = homeDir() + cand.substr(1);
    }
    return cand;
}

// Extrai o caminho local de uma única imagem quando o cliphist armazenou:
//  - tag HTML: <img src="file:///.../img.jpg"/>
//  - URI list / x-special/gnome-copied-files: [copy\n]file:///.../img.jpg
//  - caminho local puro: /home/.../img.jpg ou ~/.../img.jpg
static std::string extractLocalImagePath(const std::string& rawText) {
    std::string local = extractSingleLocalPath(rawText);
    return isSupportedImagePath(local) ? local : "";
}

static std::string extractLocalVideoPath(const std::string& rawText) {
    std::string local = extractSingleLocalPath(rawText);
    return isSupportedVideoPath(local) ? local : "";
}

static bool copyFileUriToClipboard(const std::string& path) {
    gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    if (!uri) return false;
    std::string payload = std::string(uri) + "\r\n";
    g_free(uri);
    FILE* fp = popen("wl-copy --type text/uri-list", "w");
    if (!fp) return false;
    std::fwrite(payload.data(), 1, payload.size(), fp);
    return pclose(fp) == 0;
}

static bool pipeFileToWlCopy(const std::string& path, const std::string& mime) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::string cmd = "wl-copy --type " + shellQuote(mime);
    FILE* fp = popen(cmd.c_str(), "w");
    if (!fp) return false;
    char buf[16384];
    while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
        std::fwrite(buf, 1, static_cast<size_t>(in.gcount()), fp);
    }
    return pclose(fp) == 0;
}

static bool copyImageFileToClipboard(const std::string& path) {
    std::string ext = toLowerAscii(fs::path(path).extension().string());
    std::string mime = mimeForImageExt(ext);
    if (mime.empty()) return false;

    // PNG e GIF vão direto (preserva transparência e animação)
    if (ext == ".png" || ext == ".gif") {
        return pipeFileToWlCopy(path, mime);
    }

    // Demais formatos (JPG/WebP/BMP/etc.) são convertidos para PNG para máxima
    // compatibilidade com Discord, Electron e navegadores.
    GError* err = nullptr;
    GdkPixbuf* pb = gdk_pixbuf_new_from_file(path.c_str(), &err);
    if (pb) {
        gchar* pngBuf = nullptr;
        gsize pngLen = 0;
        gboolean ok = gdk_pixbuf_save_to_buffer(pb, &pngBuf, &pngLen, "png", &err, nullptr);
        g_object_unref(pb);
        if (ok && pngBuf && pngLen > 0) {
            FILE* fp = popen("wl-copy --type image/png", "w");
            int rc = -1;
            if (fp) {
                std::fwrite(pngBuf, 1, static_cast<size_t>(pngLen), fp);
                rc = pclose(fp);
            }
            g_free(pngBuf);
            if (err) g_error_free(err);
            return rc == 0;
        }
        if (pngBuf) g_free(pngBuf);
    }
    if (err) g_error_free(err);
    return pipeFileToWlCopy(path, mime);
}

static std::string clipPinsPath() {
    return homeDir() + "/.cache/snowleopard-clipboard-pins.json";
}

static void loadPins(ClipState* st) {
    if (!st) return;
    st->pins.clear();
    std::ifstream in(clipPinsPath());
    if (!in) return;
    try {
        json j;
        in >> j;
        if (j.is_array()) {
            for (const auto& v : j) {
                if (v.is_string()) st->pins.insert(v.get<std::string>());
            }
        }
    } catch (...) {}
}

static void savePins(const ClipState* st) {
    if (!st) return;
    std::string p = clipPinsPath();
    std::error_code ec;
    fs::create_directories(fs::path(p).parent_path(), ec);
    json arr = json::array();
    for (const auto& line : st->pins) arr.push_back(line);
    std::string tmp = p + ".tmp";
    std::ofstream out(tmp);
    if (out) {
        out << arr.dump(2) << "\n";
        out.close();
        rename(tmp.c_str(), p.c_str());
    }
}

static ClipItem makeClipItem(const std::string& line, bool pinned) {
    size_t tab = line.find('\t');
    std::string prev = (tab != std::string::npos) ? line.substr(tab + 1) : line;
    ClipItem it;
    it.rawLine = line;
    it.isPinned = pinned;
    if (prev.rfind("[[ binary data ", 0) == 0) {
        it.isImage = true;
        std::string meta = prev.substr(15);
        if (meta.size() >= 3 && meta.substr(meta.size() - 3) == " ]]") {
            meta.resize(meta.size() - 3);
        }
        it.preview = "🖼  Imagem (" + meta + ")";
    } else {
        std::string imgPath = extractLocalImagePath(prev);
        std::string vidPath = imgPath.empty() ? extractLocalVideoPath(prev) : "";
        if (imgPath.empty() && vidPath.empty()) {
            // Caso o preview do cliphist tenha sido truncado ou contenha copy/file://<img
            std::string lowPrev = toLowerAscii(prev);
            if (lowPrev.find("<img") != std::string::npos ||
                lowPrev.find("file://") != std::string::npos ||
                lowPrev.rfind("copy", 0) == 0) {
                std::string decoded = runCapture(
                    "printf '%s\\n' " + shellQuote(line) + " | cliphist decode 2>/dev/null");
                imgPath = extractLocalImagePath(decoded);
                if (imgPath.empty()) {
                    vidPath = extractLocalVideoPath(decoded);
                }
            }
        }
        if (!imgPath.empty()) {
            it.isImage = true;
            it.imagePath = imgPath;
            it.preview = "🖼  Imagem (" + fs::path(imgPath).filename().string() + ")";
        } else if (!vidPath.empty()) {
            it.isVideo = true;
            it.videoPath = vidPath;
            it.preview = "🎬  Vídeo (" + fs::path(vidPath).filename().string() + ")";
        } else {
            it.preview = prev;
        }
    }
    return it;
}

static void loadClipHistory(ClipState* st) {
    if (!st) return;
    st->allItems.clear();
    std::string raw = runCapture("cliphist list 2>/dev/null");
    std::vector<std::string> pinnedLines;
    std::vector<std::string> unpinnedLines;
    std::vector<std::string> toDelete;
    std::set<std::string> seenLines;

    std::istringstream iss(raw);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        seenLines.insert(line);
        if (st->pins.count(line) > 0) {
            pinnedLines.push_back(line);
        } else if (unpinnedLines.size() < MAX_UNPINNED_ITEMS) {
            unpinnedLines.push_back(line);
        } else {
            toDelete.push_back(line);
        }
    }

    // Remove do cliphist os itens não-fixados mais antigos que excedem o limite de 10
    for (const auto& dl : toDelete) {
        pipeToCmd("cliphist delete", dl + "\n");
    }

    // Limpa referências de pins que já não existem mais no cliphist
    bool pinsDirty = false;
    for (auto it = st->pins.begin(); it != st->pins.end(); ) {
        if (seenLines.count(*it) == 0) {
            it = st->pins.erase(it);
            pinsDirty = true;
        } else {
            ++it;
        }
    }
    if (pinsDirty) savePins(st);

    for (const auto& l : pinnedLines)   st->allItems.push_back(makeClipItem(l, true));
    for (const auto& l : unpinnedLines) st->allItems.push_back(makeClipItem(l, false));
    rebuildClipRows(st);
}

static void togglePinItem(ClipState* st, const ClipItem& item) {
    if (!st) return;
    if (st->pins.count(item.rawLine) > 0) st->pins.erase(item.rawLine);
    else                                   st->pins.insert(item.rawLine);
    savePins(st);
    loadClipHistory(st);
}

static void selectAndPasteItem(ClipState* st, const ClipItem& item) {
    if (item.isImage && !item.imagePath.empty() && isSupportedImagePath(item.imagePath)) {
        if (!copyImageFileToClipboard(item.imagePath)) {
            std::string payload = item.rawLine + "\n";
            pipeToCmd("cliphist decode | wl-copy", payload);
        }
    } else if (item.isVideo && !item.videoPath.empty() && isSupportedVideoPath(item.videoPath)) {
        if (!copyFileUriToClipboard(item.videoPath)) {
            std::string payload = item.rawLine + "\n";
            pipeToCmd("cliphist decode | wl-copy", payload);
        }
    } else {
        std::string payload = item.rawLine + "\n";
        pipeToCmd("cliphist decode | wl-copy", payload);
    }
    clipClose(st);

    // Cola automaticamente na janela anterior após o foco retornar (~110ms)
    g_timeout_add(110, +[](gpointer) -> gboolean {
        spawnArgv({"/bin/sh", "-c", "command -v wtype >/dev/null 2>&1 && wtype -M ctrl -k v -m ctrl"});
        return G_SOURCE_REMOVE;
    }, nullptr);
}

static void deleteItem(ClipState* st, const ClipItem& item) {
    if (st->pins.erase(item.rawLine) > 0) savePins(st);
    std::string payload = item.rawLine + "\n";
    pipeToCmd("cliphist delete", payload);
    loadClipHistory(st);
}

static void rebuildClipRows(ClipState* st) {
    if (!st || !st->listBox) return;
    while (GtkWidget* ch = gtk_widget_get_first_child(GTK_WIDGET(st->listBox))) {
        gtk_list_box_remove(st->listBox, ch);
    }
    const char* qRaw = st->searchEntry ? gtk_editable_get_text(GTK_EDITABLE(st->searchEntry)) : "";
    std::string q = toLowerUtf8(qRaw ? std::string(qRaw) : "");

    st->filtered.clear();
    for (const auto& it : st->allItems) {
        if (!q.empty() && toLowerUtf8(it.preview).find(q) == std::string::npos) {
            continue;
        }
        st->filtered.push_back(it);
    }

    if (st->countLbl) {
        std::string cnt = std::to_string(st->filtered.size()) +
                          (st->filtered.size() == 1 ? " item" : " itens");
        gtk_label_set_text(st->countLbl, cnt.c_str());
    }

    if (st->filtered.empty()) {
        GtkWidget* em = gtk_label_new(
            st->allItems.empty()
                ? "Histórico vazio. Copie algo para aparecer aqui."
                : "Nenhum item encontrado.");
        gtk_widget_add_css_class(em, "clip-empty");
        gtk_widget_set_halign(em, GTK_ALIGN_CENTER);
        GtkWidget* row = gtk_list_box_row_new();
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), em);
        gtk_list_box_append(st->listBox, row);
        return;
    }

    for (size_t i = 0; i < st->filtered.size(); ++i) {
        const auto& it = st->filtered[i];
        GtkWidget* rowBox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget* lbl = gtk_label_new(it.preview.c_str());
        gtk_widget_add_css_class(lbl, "clip-item-text");
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_widget_set_hexpand(lbl, TRUE);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 52);
        gtk_label_set_single_line_mode(GTK_LABEL(lbl), FALSE);
        gtk_label_set_lines(GTK_LABEL(lbl), 2);
        gtk_box_append(GTK_BOX(rowBox), lbl);

        GtkWidget* pinBtn = gtk_button_new_with_label(it.isPinned ? "󰐃" : "󰤱");
        gtk_widget_add_css_class(pinBtn, "clip-pin-btn");
        if (it.isPinned) gtk_widget_add_css_class(pinBtn, "pinned");
        gtk_widget_set_valign(pinBtn, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(pinBtn, it.isPinned ? "Desafixar item" : "Fixar item");
        struct PinCtx { ClipState* st; ClipItem item; };
        auto* pctx = new PinCtx{st, it};
        g_signal_connect_data(
            pinBtn, "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* pc = static_cast<PinCtx*>(d);
                togglePinItem(pc->st, pc->item);
            }),
            pctx,
            +[](gpointer d, GClosure*) { delete static_cast<PinCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(rowBox), pinBtn);

        GtkWidget* delBtn = gtk_button_new_with_label("×");
        gtk_widget_add_css_class(delBtn, "clip-del-btn");
        gtk_widget_set_valign(delBtn, GTK_ALIGN_CENTER);
        gtk_widget_set_tooltip_text(delBtn, "Remover do histórico");
        struct DelCtx { ClipState* st; ClipItem item; };
        auto* dctx = new DelCtx{st, it};
        g_signal_connect_data(
            delBtn, "clicked",
            G_CALLBACK(+[](GtkButton*, gpointer d) {
                auto* dc = static_cast<DelCtx*>(d);
                deleteItem(dc->st, dc->item);
            }),
            dctx,
            +[](gpointer d, GClosure*) { delete static_cast<DelCtx*>(d); },
            static_cast<GConnectFlags>(0));
        gtk_box_append(GTK_BOX(rowBox), delBtn);

        GtkWidget* row = gtk_list_box_row_new();
        if (it.isPinned) gtk_widget_add_css_class(row, "clip-pinned");
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), rowBox);
        g_object_set_data(G_OBJECT(row), "clip-idx", GSIZE_TO_POINTER(i));
        gtk_list_box_append(st->listBox, row);
    }

    if (GtkListBoxRow* first = gtk_list_box_get_row_at_index(st->listBox, 0)) {
        gtk_list_box_select_row(st->listBox, first);
    }
}

static void clipOpen(ClipState* st) {
    if (!st || !st->win) return;
    closeOtherPopovers("clipboard");
    {
        std::ofstream f(runtimeDir() + "/snowleopard-overlay-open");
        f << "clipboard\n";
    }
    applyClipTheme(st);
    if (st->searchEntry) gtk_editable_set_text(GTK_EDITABLE(st->searchEntry), "");
    loadClipHistory(st);
    st->isOpen = true;
    if (st->dismissWin) gtk_widget_set_visible(GTK_WIDGET(st->dismissWin), TRUE);
    gtk_widget_set_visible(GTK_WIDGET(st->win), TRUE);
    gtk_window_present(st->win);
    if (st->searchEntry) gtk_widget_grab_focus(GTK_WIDGET(st->searchEntry));
}

static void clipToggle(ClipState* st) {
    if (!st) return;
    if (st->isOpen) clipClose(st);
    else clipOpen(st);
}

static gboolean onClipSocket(GIOChannel*, GIOCondition, gpointer d) {
    auto* st = static_cast<ClipState*>(d);
    char buf[256];
    ssize_t n = recv(st->sockFd, buf, sizeof(buf) - 1, MSG_DONTWAIT);
    if (n <= 0) return G_SOURCE_CONTINUE;
    buf[n] = '\0';
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' '))
        msg.pop_back();
    if (msg == "close") clipClose(st);
    else if (msg == "reload") applyClipTheme(st);
    else clipToggle(st);
    return G_SOURCE_CONTINUE;
}

static void buildClipUi(ClipState* st) {
    // Backdrop invisível para fechar ao clicar fora
    GtkWidget* dWin = gtk_application_window_new(st->app);
    st->dismissWin = GTK_WINDOW(dWin);
    gtk_widget_add_css_class(dWin, "clip-dismiss-window");
    gtk_window_set_decorated(st->dismissWin, FALSE);
    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->dismissWin);
        gtk_layer_set_namespace(st->dismissWin, "snowleopard-clipboard-dismiss");
        gtk_layer_set_layer(st->dismissWin, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
        gtk_layer_set_anchor(st->dismissWin, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_exclusive_zone(st->dismissWin, -1);
        gtk_layer_set_keyboard_mode(st->dismissWin, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    }
    GtkWidget* bg = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(bg, "clip-dismiss-bg");
    gtk_widget_set_hexpand(bg, TRUE);
    gtk_widget_set_vexpand(bg, TRUE);
    GtkGesture* bgClick = gtk_gesture_click_new();
    g_signal_connect(bgClick, "pressed", G_CALLBACK(+[](GtkGestureClick*, gint, gdouble, gdouble, gpointer d) {
        clipClose(static_cast<ClipState*>(d));
    }), st);
    gtk_widget_add_controller(bg, GTK_EVENT_CONTROLLER(bgClick));
    gtk_window_set_child(st->dismissWin, bg);

    // Janela principal do clipboard
    GtkWidget* win = gtk_application_window_new(st->app);
    st->win = GTK_WINDOW(win);
    gtk_window_set_title(st->win, "Área de Transferência");
    gtk_widget_add_css_class(win, "clip-window");
    gtk_window_set_decorated(st->win, FALSE);
    gtk_window_set_default_size(st->win, 460, 480);

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(st->win);
        gtk_layer_set_namespace(st->win, "snowleopard-clipboard");
        gtk_layer_set_layer(st->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_exclusive_zone(st->win, -1);
        gtk_layer_set_keyboard_mode(st->win, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    }

    GtkEventController* keyCtrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keyCtrl, GTK_PHASE_CAPTURE);
    g_signal_connect(keyCtrl, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey*, guint kv, guint, GdkModifierType, gpointer d) -> gboolean {
        auto* s = static_cast<ClipState*>(d);
        if (kv == GDK_KEY_Escape) {
            clipClose(s);
            return TRUE;
        }
        if (kv == GDK_KEY_Down || kv == GDK_KEY_Up) {
            if (!s->listBox || s->filtered.empty()) return FALSE;
            GtkListBoxRow* sel = gtk_list_box_get_selected_row(s->listBox);
            int cur = sel ? gtk_list_box_row_get_index(sel) : -1;
            int next = (kv == GDK_KEY_Down)
                           ? std::min<int>(cur + 1, static_cast<int>(s->filtered.size()) - 1)
                           : std::max<int>(cur - 1, 0);
            if (GtkListBoxRow* nr = gtk_list_box_get_row_at_index(s->listBox, next)) {
                gtk_list_box_select_row(s->listBox, nr);
            }
            return TRUE;
        }
        if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) {
            if (!s->listBox || s->filtered.empty()) return TRUE;
            GtkListBoxRow* sel = gtk_list_box_get_selected_row(s->listBox);
            int idx = sel ? gtk_list_box_row_get_index(sel) : 0;
            if (idx >= 0 && static_cast<size_t>(idx) < s->filtered.size()) {
                selectAndPasteItem(s, s->filtered[static_cast<size_t>(idx)]);
            }
            return TRUE;
        }
        if (kv == GDK_KEY_Delete) {
            if (!s->listBox || s->filtered.empty()) return FALSE;
            GtkListBoxRow* sel = gtk_list_box_get_selected_row(s->listBox);
            int idx = sel ? gtk_list_box_row_get_index(sel) : -1;
            if (idx >= 0 && static_cast<size_t>(idx) < s->filtered.size()) {
                deleteItem(s, s->filtered[static_cast<size_t>(idx)]);
                return TRUE;
            }
        }
        return FALSE;
    }), st);
    gtk_widget_add_controller(win, keyCtrl);

    GtkWidget* card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(card, "clip-card");
    gtk_widget_set_size_request(card, 460, 480);

    // Cabeçalho
    GtkWidget* hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget* ico = gtk_image_new_from_icon_name("edit-paste-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(ico), 16);
    GtkWidget* title = gtk_label_new("Área de Transferência");
    gtk_widget_add_css_class(title, "clip-title");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_hexpand(title, TRUE);

    GtkWidget* cnt = gtk_label_new("");
    st->countLbl = GTK_LABEL(cnt);
    gtk_widget_add_css_class(cnt, "clip-count");

    GtkWidget* wipeBtn = gtk_button_new_with_label("Limpar");
    gtk_widget_add_css_class(wipeBtn, "clip-pill");
    g_signal_connect(wipeBtn, "clicked", G_CALLBACK(+[](GtkButton*, gpointer d) {
        auto* s = static_cast<ClipState*>(d);
        if (s->pins.empty()) {
            runCapture("cliphist wipe 2>/dev/null");
        } else {
            for (const auto& it : s->allItems) {
                if (!it.isPinned) pipeToCmd("cliphist delete", it.rawLine + "\n");
            }
        }
        loadClipHistory(s);
    }), st);

    gtk_box_append(GTK_BOX(hdr), ico);
    gtk_box_append(GTK_BOX(hdr), title);
    gtk_box_append(GTK_BOX(hdr), cnt);
    gtk_box_append(GTK_BOX(hdr), wipeBtn);
    gtk_box_append(GTK_BOX(card), hdr);

    // Busca
    GtkWidget* search = gtk_entry_new();
    st->searchEntry = GTK_ENTRY(search);
    gtk_widget_add_css_class(search, "clip-search");
    gtk_entry_set_placeholder_text(st->searchEntry, "Pesquisar no histórico...");
    g_signal_connect(search, "changed", G_CALLBACK(+[](GtkEditable*, gpointer d) {
        rebuildClipRows(static_cast<ClipState*>(d));
    }), st);
    gtk_box_append(GTK_BOX(card), search);

    // Lista rolável
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);

    GtkWidget* lb = gtk_list_box_new();
    st->listBox = GTK_LIST_BOX(lb);
    gtk_widget_add_css_class(lb, "clip-list");
    gtk_list_box_set_selection_mode(st->listBox, GTK_SELECTION_SINGLE);
    gtk_list_box_set_activate_on_single_click(st->listBox, TRUE);
    g_signal_connect(lb, "row-activated", G_CALLBACK(+[](GtkListBox*, GtkListBoxRow* row, gpointer d) {
        auto* s = static_cast<ClipState*>(d);
        if (!row) return;
        size_t idx = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(row), "clip-idx"));
        if (idx < s->filtered.size()) {
            selectAndPasteItem(s, s->filtered[idx]);
        }
    }), st);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), lb);
    gtk_box_append(GTK_BOX(card), scroll);

    gtk_window_set_child(st->win, card);
    applyClipTheme(st);
}

} // namespace

extern "C" {

void sl_clipboard_init(GtkApplication* app) {
    if (g_clip) return;
    g_clip = new ClipState();
    g_clip->app = app;
    loadPins(g_clip);
    buildClipUi(g_clip);
    loadClipHistory(g_clip);

    std::string sp = clipSockPath();
    unlink(sp.c_str());
    g_clip->sockFd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (g_clip->sockFd >= 0) {
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, sp.c_str(), sizeof(addr.sun_path) - 1);
        if (bind(g_clip->sockFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            GIOChannel* ch = g_io_channel_unix_new(g_clip->sockFd);
            g_io_add_watch(ch, G_IO_IN, onClipSocket, g_clip);
            g_io_channel_unref(ch);
        }
    }
}

void sl_clipboard_toggle() {
    if (g_clip) clipToggle(g_clip);
}

void sl_clipboard_close() {
    if (g_clip) clipClose(g_clip);
}

void sl_clipboard_reload() {
    if (g_clip) applyClipTheme(g_clip);
}

void sl_clipboard_shutdown() {
    if (!g_clip) return;
    if (g_clip->sockFd >= 0) close(g_clip->sockFd);
    unlink(clipSockPath().c_str());
    if (g_clip->cssProv) g_object_unref(g_clip->cssProv);
    delete g_clip;
    g_clip = nullptr;
}

} // extern "C"
