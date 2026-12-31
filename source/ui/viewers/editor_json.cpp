#include "app.h"
#include "connection.h"
#include "doc_io.h"
#include "i18n.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>

namespace fx {

using namespace ui::viewers;
using namespace platform::connections;

// ================= JSON editor =================
static std::string jsonPathJoin(const std::string& base, const std::string& key) {
    if (base.empty()) return key;
    return base + std::string(1, '\x1f') + key;
}
static std::vector<std::string> jsonPathSplit(const std::string& path) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t sep = path.find('\x1f', pos);
        if (sep == std::string::npos) sep = path.size();
        out.push_back(path.substr(pos, sep - pos));
        if (sep == path.size()) break;
        pos = sep + 1;
    }
    return out;
}
Json* App::jsonFindPath(const std::string& path) {
    if (path.empty()) return &json_.root;
    Json* cur = &json_.root;
    for (auto& seg : jsonPathSplit(path)) {
        if (cur->type == Json::Obj) {
            Json* next = nullptr;
            for (auto& kv : cur->obj) if (kv.first == seg) { next = &kv.second; break; }
            if (!next) return nullptr;
            cur = next;
        } else if (cur->type == Json::Arr) {
            int idx = atoi(seg.c_str());
            if (idx < 0 || idx >= (int)cur->arr.size()) return nullptr;
            cur = &cur->arr[idx];
        } else return nullptr;
    }
    return cur;
}
static void buildRowsRec(JsonState& js, Json& node, const std::string& path, const std::string& key, int depth) {
    JsonState::Row row;
    row.depth = depth;
    row.key = key;
    row.path = path;
    row.kind = (int)node.type;
    if (node.type == Json::Obj) {
        row.hasChildren = !node.obj.empty();
        row.count = (long long)node.obj.size();
        row.collapsed = js.collapsed.count(path) > 0;
    } else if (node.type == Json::Arr) {
        row.hasChildren = !node.arr.empty();
        row.count = (long long)node.arr.size();
        row.collapsed = js.collapsed.count(path) > 0;
    }
    js.rows.push_back(row);
    if (row.collapsed || !row.hasChildren) return;
    if (node.type == Json::Obj) {
        for (auto& kv : node.obj)
            buildRowsRec(js, kv.second, jsonPathJoin(path, kv.first), kv.first, depth + 1);
    } else if (node.type == Json::Arr) {
        for (size_t i = 0; i < node.arr.size(); i++) {
            std::string k = std::to_string(i);
            buildRowsRec(js, node.arr[i], jsonPathJoin(path, k), k, depth + 1);
        }
    }
}
void App::buildJsonRows() {
    json_.rows.clear();
    if (!json_.rootValid) return;
    buildRowsRec(json_, json_.root, "", json_.root.type == Json::Obj || json_.root.type == Json::Arr ? "" : "(root)", 0);
}
void App::openJsonEditor(int paneIdx, int viewIdx) {
    Pane& p = panes_[paneIdx];
    const Entry* e = entryAt(paneIdx, viewIdx);
    if (!e) return;
    if (p.loc.src == Src::Trash) { openProperties(paneIdx, viewIdx); return; }
    Entry cur = *e;
    std::string localPath; bool isTemp = false; std::string content; std::string err;
    toast(tr("Opening…"));
    if (!readLocalOrRemote(p.loc, cur, store_, localPath, isTemp, content, err)) {
        toast(err.empty() ? tr("Could not open file") : err);
        return;
    }
    Json parsed = jsonParse(content);
    if (parsed.type == Json::Null) {
        // Distinguish truly-empty/null document from parse failure.
        std::string trimmed = trim(content);
        if (trimmed != "null") {
            if (isTemp) unlink(localPath.c_str());
            toast(tr("Invalid JSON"));
            return;
        }
    }
    closeTextViewer();
    json_.loc = p.loc;
    json_.entry = cur;
    json_.localPath = localPath;
    json_.isTemp = isTemp;
    json_.root = parsed;
    json_.rootValid = true;
    json_.dirty = false;
    json_.collapsed.clear();
    json_.scroll = json_.scrollT = 0;
    json_.open = true;
    json_.closing = false;
    json_.anim.snap(0);
    json_.anim.set(1);
    viewer_.open = false;
    buildJsonRows();
}
void App::closeJsonEditor(bool discard) {
    (void)discard;
    if (!json_.open || json_.closing) return;
    json_.closing = true;
    json_.anim.set(0);
}
void App::finishCloseJson() {
    if (json_.isTemp && !json_.localPath.empty()) unlink(json_.localPath.c_str());
    json_.open = false;
    json_.closing = false;
    json_.root = Json();
    json_.rootValid = false;
    json_.rows.clear();
    json_.collapsed.clear();
    json_.dirty = false;
    json_.isTemp = false;
}
void App::requestCloseJson() {
    if (json_.closing) return;
    if (sheet_.kind != SheetNone) return;
    if (json_.dirty) {
        openConfirm(tr("Discard Changes?"), tr("This JSON file has unsaved changes. Discard them?"),
                    "Discard", true, 9103, json_.loc, {}, activePane_);
    } else {
        closeJsonEditor(true);
    }
}
float App::jsonMaxScroll() const {
    float viewport = rend_.designH() - 56 - 44 - 16;
    float total = (float)json_.rows.size() * 40.0f;
    return std::max(0.0f, total - viewport);
}
void App::jsonScrollBy(float dy) {
    json_.scrollT = rubberizeScroll(json_.scrollT + dy, jsonMaxScroll());
    json_.lastScrollInput = timeSec_;
}
static std::string jsonValueText(const Json& v) {
    switch (v.type) {
        case Json::Str: return "\"" + v.s + "\"";
        case Json::Num: {
            if (v.n == (long long)v.n) return std::to_string((long long)v.n);
            char buf[32]; snprintf(buf, sizeof(buf), "%g", v.n); return buf;
        }
        case Json::Bool: return v.b ? tr("true") : tr("false");
        case Json::Obj: return "{ " + std::to_string(v.obj.size()) + " }";
        case Json::Arr: return "[ " + std::to_string(v.arr.size()) + " ]";
        default: return "null";
    }
}
void App::jsonActivateRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= (int)json_.rows.size()) return;
    JsonState::Row row = json_.rows[rowIdx];
    Json* node = jsonFindPath(row.path);
    if (!node) return;
    if (row.hasChildren) {
        if (json_.collapsed.count(row.path)) json_.collapsed.erase(row.path);
        else json_.collapsed.insert(row.path);
        buildJsonRows();
        return;
    }
    if (node->type == Json::Bool) {
        node->b = !node->b;
        json_.dirty = true;
        buildJsonRows();
        return;
    }
    if (node->type == Json::Str) {
        std::string out;
        if (showSwkbd(node->s, out, row.key.empty() ? tr("Value") : row.key, false, false, 1024, 0)) {
            node->s = out;
            json_.dirty = true;
            buildJsonRows();
        }
        return;
    }
    if (node->type == Json::Num) {
        std::string init = jsonValueText(*node);
        std::string out;
        if (showSwkbd(init, out, row.key.empty() ? tr("Value") : row.key, false, false, 64, 1)) {
            char* endp = nullptr;
            double v = strtod(out.c_str(), &endp);
            if (endp && *endp == '\0') {
                node->n = v;
                json_.dirty = true;
                buildJsonRows();
            } else {
                toast(tr("Not a valid number"));
            }
        }
        return;
    }
}
void App::jsonSave() {
    std::string pretty = jsonStringifyPretty(json_.root);
    std::string err;
    bool ok = false;
    if (json_.loc.src == Src::Remote) {
        const FtpConn* c = store_.findConn(json_.loc.conn);
        if (c && writeTextFile(json_.localPath, pretty)) {
            ok = providerForConn(*c)->upload(*c, store_.decryptPass(*c), json_.localPath, json_.entry.path, err, nullptr);
        } else if (!c) err = "Connection not found.";
    } else {
        ok = writeTextFile(json_.localPath, pretty);
        if (!ok) err = "Could not write file.";
    }
    if (ok) {
        json_.dirty = false;
        toast(tr("Saved"));
    } else {
        toast(err.empty() ? tr("Save failed") : err);
    }
}
void App::drawJsonEditor() {
    float W = rend_.designW(), H = rend_.designH();
    rend_.drawRect(0, 0, W, H, theme_.bgSecondary);
    rend_.drawRect(0, 0, W, 56, theme_.material);
    rend_.drawRect(0, 55, W, 1, theme_.separator);
    json_.backRect = {12, 8, 40, 40};
    rend_.drawRR(json_.backRect.x, json_.backRect.y, 40, 40, rad::medium, theme_.panelAlt);
    rend_.drawIcon(Icon::Back, json_.backRect.x + 20, 28, 20, theme_.label);
    float tfs = type::headline * textFactor_;
    rend_.drawText(json_.entry.name, W * 0.5f, 28 - tfs * 0.5f - 1, fw::semibold, tfs, theme_.label, 1, W * 0.45f);
    // save button
    {
        float bw = 92, bh = 38;
        json_.saveRect = {W - 12 - bw, 9, bw, bh};
        Color bgc = json_.dirty ? theme_.accent : theme_.bgTertiary;
        rend_.drawRR(json_.saveRect.x, json_.saveRect.y, bw, bh, rad::pill, bgc);
        float fs2 = type::label * textFactor_;
        rend_.drawText(tr("Save"), W - 12 - bw * 0.5f, 9 + bh * 0.5f - fs2 * 0.5f - 1, fw::semibold, fs2,
                       json_.dirty ? Color(255,255,255) : theme_.labelSecondary, 1);
    }
    float bodyY0 = 56, bodyY1 = H - 44;
    rend_.setClip(0, bodyY0, W, bodyY1 - bodyY0);
    float rowH = 40;
    float y = bodyY0 + 12 - json_.scroll;
    float kfs = type::body * textFactor_;
    for (size_t i = 0; i < json_.rows.size(); i++) {
        if (y + rowH < bodyY0 || y > bodyY1) { y += rowH; continue; }
        const auto& row = json_.rows[i];
        Json* node = jsonFindPath(row.path);
        float x = 24 + row.depth * 28;
        if (row.hasChildren) {
            rend_.drawIcon(row.collapsed ? Icon::ChevronRight : Icon::ChevronDown, x + 10, y + rowH * 0.5f, 16, theme_.labelSecondary);
            x += 28;
        } else {
            x += 28;
        }
        float keyW = 0;
        if (!row.key.empty()) {
            keyW = rend_.drawText(row.key, x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::semibold, kfs, theme_.label, 0, 260);
            x += keyW;
            rend_.drawText(":", x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::regular, kfs, theme_.labelTertiary);
            x += rend_.measure(fw::regular, kfs, ":") + 8;
        }
        if (node) {
            if (node->type == Json::Bool) {
                float bw = 76, bh = 26;
                float by = y + (rowH - bh) * 0.5f;
                rend_.drawRR(x, by, bw, bh, rad::pill, node->b ? theme_.accent : theme_.bgTertiary);
                rend_.drawText(node->b ? tr("true") : tr("false"), x + bw * 0.5f, by + bh * 0.5f - kfs * 0.5f - 1,
                               fw::semibold, kfs, node->b ? Color(255,255,255) : theme_.labelSecondary, 1);
            } else {
                Color vc = theme_.label;
                if (node->type == Json::Str) vc = theme_.success;
                else if (node->type == Json::Num) vc = theme_.accent;
                else if (node->type == Json::Null) vc = theme_.labelTertiary;
                else vc = theme_.labelSecondary;
                rend_.drawText(jsonValueText(*node), x, y + rowH * 0.5f - kfs * 0.5f - 1, fw::regular, kfs, vc, 0, W - x - 48);
            }
        }
        y += rowH;
    }
    rend_.clearClip();
    float maxS = jsonMaxScroll();
    if (maxS > 0.5f) {
        float trackH = bodyY1 - bodyY0 - 24;
        float thumbH = std::max(36.0f, trackH * (trackH / (trackH + maxS)));
        float thumbY = bodyY0 + 12 + (trackH - thumbH) * (json_.scroll / maxS);
        rend_.drawRR(W - 18, bodyY0 + 12, 6, trackH, 3, theme_.bgTertiary.withAlpha(140));
        rend_.drawRR(W - 18, thumbY, 6, thumbH, 3, theme_.accent.withAlpha(170));
    }
    rend_.drawRect(0, H - 44, W, 44, theme_.material);
    rend_.drawRect(0, H - 44, W, 1, theme_.separator);
    float hfs = type::caption * textFactor_;
    std::string hint = lastInput_ == LastInput::Pad ? "[A] toggle / edit    [B] back    D-Pad scroll"
                         : lastInput_ == LastInput::Touch ? "Tap values to edit · drag to scroll"
                         : "Click values to edit · wheel to scroll";
    rend_.drawText(hint, 16, H - 22 - hfs * 0.5f, fw::medium, hfs, theme_.labelSecondary);
    float fa = std::max(0.0f, std::min(1.0f, json_.anim.x));
    if (fa < 0.999f) rend_.drawRect(0, 0, W, H, theme_.bg.withAlpha((uint8_t)((1.0f - fa) * 255.0f)));
}

} // namespace fx
