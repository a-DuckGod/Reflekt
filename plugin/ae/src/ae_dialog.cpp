#include "ae_dialog.h"

#include "ae_host.h"

#include <reflekt/product_config.h>

#include <windows.h>

#include <string>
#include <vector>

namespace rfx::ae {

namespace {

enum : int {
    kCombo = 101,
    kSummary = 102,
    kStudio = 103,
    kRefresh = 104,
};

// ---- an in-memory dialog template (DLGTEMPLATE + DLGITEMTEMPLATEs, DWORD-aligned items)

struct Tmpl {
    std::vector<WORD> w;
    void align() {
        if (w.size() % 2) w.push_back(0);
    }
    void str(const wchar_t* s) {
        for (; *s; ++s) w.push_back((WORD)*s);
        w.push_back(0);
    }
    void dword(DWORD d) {
        w.push_back(LOWORD(d));
        w.push_back(HIWORD(d));
    }
    void item(DWORD style, short x, short y, short cx, short cy, WORD id, WORD cls, const wchar_t* text) {
        align();
        dword(style | WS_CHILD | WS_VISIBLE);
        dword(0);  // exstyle
        w.push_back((WORD)x);
        w.push_back((WORD)y);
        w.push_back((WORD)cx);
        w.push_back((WORD)cy);
        w.push_back(id);
        w.push_back(0xFFFF);
        w.push_back(cls);  // 0x80 button, 0x81 edit, 0x82 static, 0x85 combobox
        str(text);
        w.push_back(0);  // no creation data
    }
};

std::vector<WORD> build_template(int& count_out) {
    Tmpl t;
    const DWORD style = DS_MODALFRAME | DS_SETFONT | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    t.dword(style);
    t.dword(0);
    t.w.push_back(7);  // number of items
    t.w.push_back(0);
    t.w.push_back(0);
    t.w.push_back(300);
    t.w.push_back(150);
    t.w.push_back(0);  // no menu
    t.w.push_back(0);  // default class
    t.str(L"Reflekt Output Options");
    t.w.push_back(9);
    t.str(L"Segoe UI");
    t.item(SS_LEFT, 8, 10, 40, 10, 0xFFFF, 0x82, L"Scene:");
    t.item(CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 50, 8, 186, 160, kCombo, 0x85, L"");
    t.item(BS_PUSHBUTTON | WS_TABSTOP, 242, 7, 50, 14, kRefresh, 0x80, L"Refresh");
    t.item(SS_LEFT | SS_NOPREFIX, 8, 28, 284, 88, kSummary, 0x82, L"");
    t.item(BS_PUSHBUTTON | WS_TABSTOP, 8, 128, 110, 14, kStudio, 0x80, L"Open in Studio");
    t.item(BS_DEFPUSHBUTTON | WS_TABSTOP, 188, 128, 50, 14, IDOK, 0x80, L"OK");
    t.item(BS_PUSHBUTTON | WS_TABSTOP, 242, 128, 50, 14, IDCANCEL, 0x80, L"Cancel");
    count_out = 7;
    return t.w;
}

// ---- state

struct Row {
    std::string id, label;
    bool saved_copy = false;  // not in the store any more: the copy kept with the render item
};

struct State {
    Options* opts = nullptr;
    std::vector<Row> rows;
    std::string current;  // selected scene id
};

std::string describe(const SceneInfo& si, bool saved_copy) {
    std::string s;
    if (!core().ok()) return "The Reflekt core is not available: " + core().error;
    if (!si.valid) return si.firstError.empty() ? "Pick a scene." : "This scene can't be read: " + si.firstError;
    s = si.summary;
    s += "\n\nWrites ." + si.extension + " files";
    if (si.alpha()) s += ", with alpha";
    if (si.hdr() != "none") s += ", HDR (" + si.hdr() + ": set the output module's colour profile to Rec.2100)";
    else if (si.deep()) s += ", more than 8 bits per channel";
    s += si.audio_used() ? ", with audio." : ", without audio.";
    if (si.errors) s += "\n\nThis scene has a problem: " + si.firstError;
    else if (si.warnings) s += "\n\n" + std::to_string(si.warnings) + " warning(s): Reflekt Studio shows them.";
    if (saved_copy) s += "\n\nThis scene is no longer in Reflekt; the copy saved with this render is used.";
    return s;
}

std::string scene_json_for(const State& st, const std::string& id) {
    for (auto& r : st.rows)
        if (r.id == id && r.saved_copy) return st.opts->scene_json;
    return read_scene_json(id);
}

void show_summary(HWND dlg, State& st) {
    bool saved = false;
    for (auto& r : st.rows)
        if (r.id == st.current) saved = r.saved_copy;
    SceneInfo si = inspect(scene_json_for(st, st.current));
    SetDlgItemTextW(dlg, kSummary, widen(describe(si, saved)).c_str());
    EnableWindow(GetDlgItem(dlg, IDOK), !st.current.empty());
    EnableWindow(GetDlgItem(dlg, kStudio), !st.current.empty() && !saved);
}

void fill(HWND dlg, State& st) {
    st.rows.clear();
    for (auto& s : scenes()) st.rows.push_back({s.id, s.name, false});
    // The scene this render was set up with, if it's gone from the store.
    if (!st.opts->scene_id.empty()) {
        bool found = false;
        for (auto& r : st.rows) found |= r.id == st.opts->scene_id;
        if (!found && !st.opts->scene_json.empty()) {
            SceneInfo si = inspect(st.opts->scene_json);
            st.rows.push_back({st.opts->scene_id, (si.name.empty() ? st.opts->scene_id : si.name) + " (saved copy)", true});
        }
    }
    HWND combo = GetDlgItem(dlg, kCombo);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    int sel = -1;
    for (size_t i = 0; i < st.rows.size(); ++i) {
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)widen(st.rows[i].label).c_str());
        if (st.rows[i].id == st.current) sel = (int)i;
    }
    if (sel < 0 && !st.rows.empty()) sel = 0;
    st.current = sel >= 0 ? st.rows[sel].id : std::string();
    SendMessageW(combo, CB_SETCURSEL, sel, 0);
    show_summary(dlg, st);
}

INT_PTR CALLBACK proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<State*>(GetWindowLongPtrW(dlg, DWLP_USER));
    switch (msg) {
        case WM_INITDIALOG:
            SetWindowLongPtrW(dlg, DWLP_USER, lp);
            st = reinterpret_cast<State*>(lp);
            st->current = st->opts->scene_id;
            SetDlgItemTextW(dlg, kStudio, widen("Open in " REFLEKT_EDITOR_NAME "\xE2\x80\xA6").c_str());  // "…"
            fill(dlg, *st);
            return TRUE;
        case WM_COMMAND:
            if (!st) return FALSE;
            switch (LOWORD(wp)) {
                case kCombo:
                    if (HIWORD(wp) == CBN_SELCHANGE) {
                        int i = (int)SendDlgItemMessageW(dlg, kCombo, CB_GETCURSEL, 0, 0);
                        if (i >= 0 && i < (int)st->rows.size()) st->current = st->rows[i].id;
                        show_summary(dlg, *st);
                    }
                    return TRUE;
                case kRefresh:
                    fill(dlg, *st);
                    return TRUE;
                case kStudio:
                    open_in_studio(dlg, st->current);
                    return TRUE;
                case IDOK: {
                    std::string json = scene_json_for(*st, st->current);
                    if (st->current.empty() || json.empty()) {
                        MessageBeep(MB_ICONWARNING);
                        return TRUE;
                    }
                    st->opts->scene_id = st->current;
                    st->opts->scene_json = std::move(json);
                    EndDialog(dlg, IDOK);
                    return TRUE;
                }
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

HINSTANCE self_module() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&self_module), &m);
    return m;
}

}  // namespace

bool options_dialog(void* parent, Options& opts) {
    int n = 0;
    std::vector<WORD> t = build_template(n);
    State st;
    st.opts = &opts;
    INT_PTR r = DialogBoxIndirectParamW(self_module(), reinterpret_cast<LPCDLGTEMPLATEW>(t.data()), static_cast<HWND>(parent),
                                        proc, reinterpret_cast<LPARAM>(&st));
    return r == IDOK;
}

}  // namespace rfx::ae
