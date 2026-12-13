// InputHistory - 全局输入历史：在任意输入框按 ↑/↓ 调出发送过的消息
// 单文件 Win32 + UI Automation，无运行时依赖。
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <shlobj.h>
#include <ole2.h>
#include <uiautomation.h>
#include <string>
#include <vector>
#include <deque>
#include <map>
#include <algorithm>
#include <wtsapi32.h>
#include <userenv.h>

using std::wstring;
using std::vector;

// ============================================================ 基础工具
static wstring g_dir;            // exe 所在目录（带 \）
static wstring g_dataDir;        // %APPDATA%/InputHistory/
static HWND g_hwnd = nullptr;
static HANDLE g_mutex = nullptr;

static double nowSec() { return GetTickCount64() / 1000.0; }

static wstring normalize(const wstring& s) {
    wstring o; o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'\r') { if (i + 1 < s.size() && s[i + 1] == L'\n') continue; c = L'\n'; }
        if (c == 0x200B || c == 0x200C || c == 0x200D || c == 0xFEFF) continue;
        o.push_back(c);
    }
    return o;
}
static bool isSpaceCh(wchar_t c) { return c == L' ' || c == L'\t' || c == L'\n' || c == 0x00A0 || c == 0x3000; }
static wstring trim(const wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && isSpaceCh(s[a])) ++a;
    while (b > a && isSpaceCh(s[b - 1])) --b;
    return s.substr(a, b - a);
}
static bool blank(const wstring& s) { return trim(normalize(s)).empty(); }
static wstring lower(wstring s) { CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }

static std::string toUtf8(const wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

struct Lock {
    CRITICAL_SECTION& cs;
    explicit Lock(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
    ~Lock() { LeaveCriticalSection(&cs); }
};

// ============================================================ 配置 (config.ini)
struct Config {
    int maxHistory = 1000;
    bool perApp = false;
    vector<wstring> excludes;
    int minLen = 1, maxLen = 5000;
    bool requireClear = true;
    int clearMs = 450, pollMs = 120;
    bool recordLines = true;
    bool dedupe = true;
} cfg;
static CRITICAL_SECTION g_cfgCs;
static volatile bool g_paused = false;
static volatile bool g_showTray = true;

static const wchar_t* DEFAULT_EXCLUDES =
    L"cmd.exe,powershell.exe,pwsh.exe,WindowsTerminal.exe,conhost.exe,OpenConsole.exe,"
    L"mintty.exe,wsl.exe,KeePass.exe,KeePassXC.exe,1Password.exe,Bitwarden.exe";

static int iniInt(const wstring& f, const wchar_t* k, int def) {
    wchar_t buf[64];
    GetPrivateProfileStringW(L"main", k, L"", buf, 64, f.c_str());
    if (!buf[0]) { WritePrivateProfileStringW(L"main", k, std::to_wstring(def).c_str(), f.c_str()); return def; }
    return _wtoi(buf);
}
static wstring iniStr(const wstring& f, const wchar_t* k, const wchar_t* def) {
    wchar_t buf[4096];
    GetPrivateProfileStringW(L"main", k, L"\x01", buf, 4096, f.c_str());
    if (buf[0] == 1) { WritePrivateProfileStringW(L"main", k, def, f.c_str()); return def; }
    return buf;
}
static void loadConfig() {
    Lock cl(g_cfgCs);
    wstring f = g_dataDir + L"config.ini";
    g_paused         = iniInt(f, L"Enabled", 1) == 0;
    g_showTray       = iniInt(f, L"ShowTray", 1) != 0;
    cfg.maxHistory   = iniInt(f, L"MaxHistory", 1000);
    cfg.perApp       = iniInt(f, L"PerAppHistory", 0) != 0;
    cfg.minLen       = iniInt(f, L"MinLength", 1);
    cfg.maxLen       = iniInt(f, L"MaxLength", 5000);
    cfg.requireClear = iniInt(f, L"RequireClearAfterEnter", 1) != 0;
    cfg.clearMs      = iniInt(f, L"ClearCheckMs", 450);
    cfg.pollMs       = std::max(30, iniInt(f, L"PollMs", 120));
    cfg.recordLines  = iniInt(f, L"RecordLines", 1) != 0;
    cfg.dedupe       = iniInt(f, L"Dedupe", 1) != 0;
    wstring ex = iniStr(f, L"Exclude", DEFAULT_EXCLUDES);
    cfg.excludes.clear();
    size_t p = 0;
    while (p <= ex.size()) {
        size_t q = ex.find(L',', p);
        if (q == wstring::npos) q = ex.size();
        wstring item = trim(ex.substr(p, q - p));
        if (!item.empty()) cfg.excludes.push_back(lower(item));
        p = q + 1;
    }
}
static bool excluded(const wstring& proc) {
    wstring p = lower(proc);
    Lock cl(g_cfgCs);
    for (auto& e : cfg.excludes) if (e == p) return true;
    return false;
}

// ============================================================ 历史存储 (history.txt, UTF-8, 一行一条: app\t文本)
struct Entry { wstring text, app; };
static vector<Entry> g_hist;     // 旧 → 新
static CRITICAL_SECTION g_histCs;

static wstring esc(const wstring& s) {
    wstring o;
    for (wchar_t c : s) {
        if (c == L'\\') o += L"\\\\"; else if (c == L'\n') o += L"\\n"; else if (c == L'\t') o += L"\\t"; else o.push_back(c);
    }
    return o;
}
static wstring unesc(const wstring& s) {
    wstring o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\\' && i + 1 < s.size()) {
            wchar_t n = s[++i];
            o.push_back(n == L'n' ? L'\n' : n == L't' ? L'\t' : n);
        } else o.push_back(s[i]);
    }
    return o;
}
static wstring histPath() { return g_dataDir + L"history.txt"; }

static void loadHistory() {
    Lock l(g_histCs);
    g_hist.clear();
    HANDLE h = CreateFileW(histPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD sz = GetFileSize(h, nullptr), rd = 0;
    std::string buf(sz, 0);
    if (sz) ReadFile(h, &buf[0], sz, &rd, nullptr);
    CloseHandle(h);
    wstring w = fromUtf8(buf);
    size_t p = 0;
    while (p < w.size()) {
        size_t q = w.find(L'\n', p);
        if (q == wstring::npos) q = w.size();
        wstring line = w.substr(p, q - p);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t t = line.find(L'\t');
        if (t != wstring::npos) g_hist.push_back({unesc(line.substr(t + 1)), line.substr(0, t)});
        p = q + 1;
    }
}
static void saveHistoryLocked() {
    std::string out;
    for (auto& e : g_hist) out += toUtf8(e.app + L"\t" + esc(e.text)) + "\n";
    wstring tmp = histPath() + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wr = 0;
    if (!out.empty()) WriteFile(h, out.data(), (DWORD)out.size(), &wr, nullptr);
    CloseHandle(h);
    MoveFileExW(tmp.c_str(), histPath().c_str(), MOVEFILE_REPLACE_EXISTING);
}
static void addHistory(const wstring& text, const wstring& app) {
    if ((int)text.size() < cfg.minLen || (int)text.size() > cfg.maxLen) return;
    Lock l(g_histCs);
    if (cfg.dedupe) {
        for (size_t i = 0; i < g_hist.size();) { if (g_hist[i].text == text) g_hist.erase(g_hist.begin() + i); else ++i; }
    } else if (!g_hist.empty() && g_hist.back().text == text) return;
    g_hist.push_back({text, app});
    if ((int)g_hist.size() > cfg.maxHistory) g_hist.erase(g_hist.begin(), g_hist.begin() + (g_hist.size() - cfg.maxHistory));
    saveHistoryLocked();
}
static vector<wstring> recentHistory(const wstring& app) {
    Lock l(g_histCs);
    vector<wstring> r;
    for (auto it = g_hist.rbegin(); it != g_hist.rend(); ++it)
        if (app.empty() || lower(it->app) == lower(app)) r.push_back(it->text);
    return r;
}
static void clearHistory() { Lock l(g_histCs); g_hist.clear(); saveHistoryLocked(); }

// ============================================================ UI Automation 读焦点
struct FocusState {
    wstring key, process, text, line;
    bool editable = false, password = false, readable = false, hasLine = false;
};

static wstring processName(DWORD pid) {
    static thread_local std::map<DWORD, wstring> cache;
    auto it = cache.find(pid);
    if (it != cache.end()) return it->second;
    wstring name;
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t buf[MAX_PATH]; DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, buf, &n)) { name = buf; size_t s = name.find_last_of(L'\\'); if (s != wstring::npos) name = name.substr(s + 1); }
        CloseHandle(h);
    }
    if (cache.size() > 500) cache.clear();
    cache[pid] = name;
    return name;
}
static wstring takeBstr(BSTR b) { wstring s = b ? wstring(b, SysStringLen(b)) : wstring(); if (b) SysFreeString(b); return s; }

static bool caretLine(IUIAutomationTextPattern* tp, wstring& out) {
    IUIAutomationTextRangeArray* arr = nullptr;
    bool ok = false;
    if (SUCCEEDED(tp->GetSelection(&arr)) && arr) {
        int len = 0; arr->get_Length(&len);
        IUIAutomationTextRange* r = nullptr;
        if (len > 0 && SUCCEEDED(arr->GetElement(0, &r)) && r) {
            if (SUCCEEDED(r->ExpandToEnclosingUnit(TextUnit_Line))) {
                BSTR b = nullptr;
                if (SUCCEEDED(r->GetText(5000, &b))) { out = normalize(takeBstr(b)); ok = true; }
            }
            r->Release();
        }
        arr->Release();
    }
    return ok;
}

static FocusState readFocus(IUIAutomation* uia, bool withLine) {
    FocusState st;
    IUIAutomationElement* el = nullptr;
    if (FAILED(uia->GetFocusedElement(&el)) || !el) return st;

    SAFEARRAY* rid = nullptr;
    if (SUCCEEDED(el->GetRuntimeId(&rid)) && rid) {
        LONG lo = 0, hi = -1;
        SafeArrayGetLBound(rid, 1, &lo); SafeArrayGetUBound(rid, 1, &hi);
        for (LONG i = lo; i <= hi; ++i) { int v = 0; SafeArrayGetElement(rid, &i, &v); st.key += std::to_wstring(v) + L"."; }
        SafeArrayDestroy(rid);
    }
    int pid = 0; el->get_CurrentProcessId(&pid);
    if (st.key.empty()) st.key = L"p" + std::to_wstring(pid);
    st.process = processName((DWORD)pid);
    CONTROLTYPEID ct = 0; el->get_CurrentControlType(&ct);
    BOOL pw = FALSE; el->get_CurrentIsPassword(&pw); st.password = pw != FALSE;

    bool readonly = false, hasVp = false;
    IUIAutomationValuePattern* vp = nullptr;
    if (SUCCEEDED(el->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern, (void**)&vp)) && vp) {
        hasVp = true;
        BSTR b = nullptr;
        if (SUCCEEDED(vp->get_CurrentValue(&b))) { st.text = normalize(takeBstr(b)); st.readable = true; }
        BOOL ro = FALSE; vp->get_CurrentIsReadOnly(&ro); readonly = ro != FALSE;
        vp->Release();
    }
    IUIAutomationTextPattern* tp = nullptr;
    el->GetCurrentPatternAs(UIA_TextPatternId, IID_IUIAutomationTextPattern, (void**)&tp);
    if (tp) {
        if (!st.readable) {
            IUIAutomationTextRange* r = nullptr;
            if (SUCCEEDED(tp->get_DocumentRange(&r)) && r) {
                BSTR b = nullptr;
                if (SUCCEEDED(r->GetText(20000, &b))) { st.text = normalize(takeBstr(b)); st.readable = true; }
                r->Release();
            }
        }
        if (withLine) st.hasLine = caretLine(tp, st.line);
        tp->Release();
    }
    if (withLine && !st.hasLine && st.readable) {
        wstring t = st.text;
        while (!t.empty() && t.back() == L'\n') t.pop_back();
        if (t.find(L'\n') == wstring::npos) { st.line = st.text; st.hasLine = true; }
    }
    st.editable = !readonly && (ct == UIA_EditControlTypeId || ct == UIA_DocumentControlTypeId || hasVp ||
                                (tp != nullptr && ct != UIA_DocumentControlTypeId));
    el->Release();
    return st;
}

static IUIAutomation* createUia() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* uia = nullptr;
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)&uia);
    return uia;
}

// ============================================================ 共享状态
static CRITICAL_SECTION g_stCs;       // 保护下面所有导航/焦点状态
static FocusState g_state;
static wstring g_ovKey, g_ovText; static double g_ovUntil = 0;

static wstring g_navKey; static int g_navMode = 0;  // 1=整框 2=单行
static vector<wstring> g_navList; static int g_navIndex = -1;
static wstring g_navText; static bool g_navHasText = false; static double g_navTime = 0; static bool g_navDirty = false;
static wstring g_afterEnterKey, g_imeKey;

static void resetNavLocked() { g_navKey.clear(); g_navMode = 0; g_navList.clear(); g_navIndex = -1; g_navText.clear(); g_navHasText = false; g_navDirty = false; }
static bool navActiveLocked(const FocusState& st) {
    if (g_navIndex < 0 || st.key != g_navKey || g_navDirty) return false;
    if (g_navMode == 1) return trim(st.text) == trim(normalize(g_navText)) || nowSec() - g_navTime < 0.6;
    return true;
}
static void overrideText(const wstring& key, const wstring& text) {
    Lock l(g_stCs);
    g_ovKey = key; g_ovText = normalize(text); g_ovUntil = nowSec() + 0.6;
    if (g_state.key == key) g_state.text = g_ovText;
}

// ============================================================ 模拟按键 / 剪贴板
static bool isExtKey(WORD vk) {
    switch (vk) { case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END:
                  case VK_DELETE: case VK_INSERT: case VK_PRIOR: case VK_NEXT: return true; }
    return false;
}
static void keyEv(WORD vk, bool up) {
    INPUT in{}; in.type = INPUT_KEYBOARD; in.ki.wVk = vk;
    in.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (isExtKey(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &in, sizeof(in));
}
static void tap(WORD vk) { keyEv(vk, false); keyEv(vk, true); }
static void combo(WORD mod, WORD vk) { keyEv(mod, false); tap(vk); keyEv(mod, true); }

static bool openClip() { for (int i = 0; i < 20; ++i) { if (OpenClipboard(g_hwnd)) return true; Sleep(10); } return false; }

// 直接用 Unicode 按键打字，不碰剪贴板（单行内容走这里）
static void typeText(const wstring& s) {
    vector<INPUT> v; v.reserve(s.size() * 2);
    for (wchar_t c : s) {
        INPUT d{}; d.type = INPUT_KEYBOARD; d.ki.wScan = c; d.ki.dwFlags = KEYEVENTF_UNICODE;
        INPUT u = d; u.ki.dwFlags |= KEYEVENTF_KEYUP;
        v.push_back(d); v.push_back(u);
    }
    for (size_t i = 0; i < v.size(); i += 200) {
        UINT n = (UINT)std::min<size_t>(200, v.size() - i);
        SendInput(n, &v[i], sizeof(INPUT));
        if (i + n < v.size()) Sleep(5);
    }
}

// 剪贴板完整备份（所有内存型格式：文字、图片 DIB、文件列表、HTML、RTF…）
struct ClipItem { UINT fmt; vector<char> data; };
static bool backupClip(vector<ClipItem>& out) {
    if (!openClip()) return false;
    UINT f = 0;
    while ((f = EnumClipboardFormats(f)) != 0) {
        if (f == CF_BITMAP || f == CF_METAFILEPICT || f == CF_ENHMETAFILE || f == CF_PALETTE ||
            f == CF_OWNERDISPLAY || f == CF_DSPBITMAP || f == CF_DSPMETAFILEPICT || f == CF_DSPENHMETAFILE ||
            (f >= CF_GDIOBJFIRST && f <= CF_GDIOBJLAST)) continue;   // GDI 句柄，DIB 会自动合成 BITMAP
        HANDLE h = GetClipboardData(f);
        if (!h) continue;
        SIZE_T n = GlobalSize(h);
        void* p = n ? GlobalLock(h) : nullptr;
        if (!p) continue;
        ClipItem it; it.fmt = f; it.data.assign((char*)p, (char*)p + n);
        GlobalUnlock(h);
        out.push_back(std::move(it));
    }
    CloseClipboard();
    return true;
}
static void putGlobal(UINT fmt, const void* d, size_t n) {
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n ? n : 1);
    if (!g) return;
    if (n) memcpy(GlobalLock(g), d, n), GlobalUnlock(g);
    if (!SetClipboardData(fmt, g)) GlobalFree(g);
}
// 标记“不进 Win+V 历史、不上传云剪贴板、剪贴板管理器忽略”
static void markPrivate() {
    static UINT a = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    static UINT b = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    static UINT c = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    DWORD zero = 0;
    putGlobal(a, &zero, sizeof(zero)); putGlobal(b, &zero, sizeof(zero)); putGlobal(c, &zero, sizeof(zero));
}
static void restoreClip(const vector<ClipItem>& items) {
    if (!openClip()) return;
    EmptyClipboard();
    for (auto& it : items) putGlobal(it.fmt, it.data.data(), it.data.size());
    markPrivate();   // 还原这一下也别再进历史
    CloseClipboard();
}
static void pasteViaClip(const wstring& text) {
    vector<ClipItem> backup; bool had = backupClip(backup);
    wstring t; for (wchar_t c : text) { if (c == L'\n') t += L"\r\n"; else t.push_back(c); }
    if (!openClip()) return;
    EmptyClipboard();
    putGlobal(CF_UNICODETEXT, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
    markPrivate();
    CloseClipboard();
    DWORD seq = GetClipboardSequenceNumber();
    Sleep(20);
    combo(VK_CONTROL, 'V');
    Sleep(250);
    // 期间用户自己又复制了东西就不覆盖
    if (had && GetClipboardSequenceNumber() == seq) restoreClip(backup);
}
static void pasteText(const wstring& text, bool selectAll) {
    if (selectAll) combo(VK_CONTROL, 'A');
    if (text.find(L'\n') == wstring::npos && text.size() <= 2000) typeText(text);   // 单行：直接打字
    else pasteViaClip(text);                                                       // 多行：剪贴板，用完原样还原
}
static void selectBack(const wstring& text) {
    int lines = 1; for (wchar_t c : text) if (c == L'\n') ++lines;
    keyEv(VK_SHIFT, false);
    tap(VK_HOME);
    for (int i = 1; i < lines; ++i) { tap(VK_UP); tap(VK_HOME); }
    keyEv(VK_SHIFT, true);
}

// ============================================================ 后台工作线程
struct Job { int kind; FocusState st; };   // 1=enter 2=up 3=down
struct Pending { double deadline; wstring text, line, before, process, key; };
static std::deque<Job> g_jobs;
static CRITICAL_SECTION g_jobCs;
static CONDITION_VARIABLE g_jobCv;

static void pushJob(int kind, const FocusState& st) {
    { Lock l(g_jobCs); g_jobs.push_back({kind, st}); }
    WakeConditionVariable(&g_jobCv);
}

static void doEnter(IUIAutomation* uia, const Job& j, vector<Pending>& pend) {
    FocusState fresh = readFocus(uia, true);
    bool same = fresh.key == j.st.key && fresh.readable;
    wstring text = same ? fresh.text : j.st.text;
    wstring line = same && fresh.hasLine ? fresh.line : L"";
    tap(VK_RETURN);
    { Lock l(g_stCs); resetNavLocked(); g_imeKey.clear(); g_afterEnterKey = j.st.key; }
    pend.push_back({nowSec() + cfg.clearMs / 1000.0, trim(text), trim(line), text,
                    fresh.process.empty() ? j.st.process : fresh.process, j.st.key});
}

static void checkPending(IUIAutomation* uia, vector<Pending>& pend) {
    if (pend.empty()) return;
    double t = nowSec();
    vector<Pending> due, rest;
    for (auto& p : pend) (p.deadline <= t ? due : rest).push_back(p);
    if (due.empty()) return;
    pend.swap(rest);
    FocusState cur = readFocus(uia, false);
    for (auto& p : due) {
        wstring rec;
        if (cur.key == p.key) {
            if (!p.text.empty() && cur.text.find(p.text) == wstring::npos) rec = p.text;              // 输入框被清空 → 发送成功
            else if (cfg.recordLines && !p.line.empty() && cur.text != p.before) rec = p.line;      // 多行编辑器换行
        } else if (cur.process == p.process && blank(cur.text) && !p.text.empty()) {
            rec = p.text;                                                                           // 网页发送后重建输入框
        }
        if (!cfg.requireClear && rec.empty() && !p.text.empty()) rec = p.line.empty() ? p.text : p.line;
        if (!rec.empty()) addHistory(rec, p.process);
    }
}

static void showEntry(const FocusState& st, const wstring& prev, bool hadPrev) {
    wstring text; int mode;
    { Lock l(g_stCs); text = g_navList[g_navIndex]; mode = g_navMode; g_navText = text; g_navHasText = true; g_navTime = nowSec(); }
    if (mode == 1) { pasteText(text, true); overrideText(st.key, text); }
    else { if (hadPrev) selectBack(prev); pasteText(text, false); }
    Lock l(g_stCs); g_navTime = nowSec();
}

static void doUp(IUIAutomation* uia, const Job& j) {
    bool active; wstring afterKey;
    { Lock l(g_stCs); active = navActiveLocked(j.st); afterKey = g_afterEnterKey; }
    if (!active) {
        FocusState fresh = readFocus(uia, true);
        if (fresh.key != j.st.key) { tap(VK_UP); return; }
        int mode;
        if (blank(fresh.text)) mode = 1;
        else if (afterKey == j.st.key && fresh.hasLine && blank(fresh.line)) mode = 2;
        else { { Lock l(g_stCs); g_afterEnterKey.clear(); } tap(VK_UP); return; }
        vector<wstring> list = recentHistory(cfg.perApp ? j.st.process : L"");
        if (list.empty()) { if (mode == 2) tap(VK_UP); return; }
        Lock l(g_stCs);
        resetNavLocked();
        g_navList.swap(list); g_navKey = j.st.key; g_navMode = mode;
    }
    wstring prev; bool hadPrev;
    {
        Lock l(g_stCs);
        if (g_navIndex + 1 >= (int)g_navList.size()) return;   // 已经是最早一条
        prev = g_navText; hadPrev = g_navHasText;
        ++g_navIndex;
    }
    showEntry(j.st, prev, hadPrev);
}

static void doDown(const Job& j) {
    wstring prev; bool hadPrev; int mode; bool clear = false;
    {
        Lock l(g_stCs);
        if (!navActiveLocked(j.st)) return;
        prev = g_navText; hadPrev = g_navHasText; mode = g_navMode;
        if (--g_navIndex < 0) { clear = true; resetNavLocked(); g_afterEnterKey = j.st.key; }
    }
    if (clear) {
        if (mode == 1) { combo(VK_CONTROL, 'A'); tap(VK_DELETE); overrideText(j.st.key, L""); }
        else if (hadPrev) { selectBack(prev); tap(VK_DELETE); }
        return;
    }
    showEntry(j.st, prev, hadPrev);
}

static DWORD WINAPI workerThread(LPVOID) {
    IUIAutomation* uia = createUia();
    if (!uia) return 1;
    vector<Pending> pend;
    for (;;) {
        Job j{}; bool has = false;
        {
            Lock l(g_jobCs);
            if (g_jobs.empty()) {
                DWORD wait = 200;
                if (!pend.empty()) {
                    double d = pend[0].deadline; for (auto& p : pend) d = std::min(d, p.deadline);
                    double ms = (d - nowSec()) * 1000; wait = ms < 5 ? 5 : (DWORD)ms;
                }
                SleepConditionVariableCS(&g_jobCv, &g_jobCs, wait);
            }
            if (!g_jobs.empty()) { j = g_jobs.front(); g_jobs.pop_front(); has = true; }
        }
        if (has) {
            if (j.kind == 1) doEnter(uia, j, pend);
            else if (j.kind == 2) doUp(uia, j);
            else doDown(j);
        }
        checkPending(uia, pend);
    }
}

// ============================================================ 焦点轮询线程
static DWORD WINAPI pollThread(LPVOID) {
    IUIAutomation* uia = createUia();
    if (!uia) return 1;
    for (;;) {
        FocusState n = readFocus(uia, false);
        {
            Lock l(g_stCs);
            if (n.key == g_ovKey && nowSec() < g_ovUntil && n.text != g_ovText) n.text = g_ovText;
            if (!g_imeKey.empty() && (n.key != g_imeKey || !blank(n.text))) g_imeKey.clear();
            if (n.key != g_state.key) g_afterEnterKey.clear();
            g_state = n;
        }
        Sleep(cfg.pollMs);
    }
}

// ============================================================ 低级键盘钩子（必须快）
static bool held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static bool isTypingKey(DWORD vk) { return (vk >= 0x30 && vk <= 0x5A) || (vk >= 0x60 && vk <= 0x6F) || (vk >= 0xBA && vk <= 0xE2); }
static bool isModifier(DWORD vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
           (vk >= VK_LSHIFT && vk <= VK_RMENU) || vk == VK_CAPITAL;
}

static bool decide(WPARAM msg, const KBDLLHOOKSTRUCT* k) {
    if (k->flags & LLKHF_INJECTED) return false;
    if ((msg != WM_KEYDOWN && msg != WM_SYSKEYDOWN) || g_paused) return false;
    DWORD vk = k->vkCode;
    if (isModifier(vk)) return false;

    Lock l(g_stCs);
    const FocusState& st = g_state;
    if (st.key.empty() || !st.editable || !st.readable || st.password || excluded(st.process)) return false;

    if (vk == VK_RETURN) {
        if (held(VK_SHIFT)) { g_afterEnterKey.clear(); g_navDirty = true; return false; }
        pushJob(1, st);
        return true;
    }
    if (vk == VK_UP || vk == VK_DOWN) {
        if (held(VK_SHIFT) || held(VK_CONTROL) || held(VK_MENU) || held(VK_LWIN) || held(VK_RWIN)) return false;
        bool take;
        if (vk == VK_DOWN) take = navActiveLocked(st);
        else take = navActiveLocked(st) || (blank(st.text) && g_imeKey != st.key) ||
                    (cfg.recordLines && g_afterEnterKey == st.key);
        if (take) pushJob(vk == VK_UP ? 2 : 3, st);
        else g_afterEnterKey.clear();
        return take;
    }
    g_navDirty = true;
    g_afterEnterKey.clear();
    if (vk == VK_ESCAPE) g_imeKey.clear();
    else if (isTypingKey(vk) && blank(st.text)) g_imeKey = st.key;
    return false;
}

static LRESULT CALLBACK llKeyboard(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && decide(wp, (KBDLLHOOKSTRUCT*)lp)) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}

// ============================================================ 通用
static wstring exePath() { wchar_t b[MAX_PATH]; GetModuleFileNameW(nullptr, b, MAX_PATH); return b; }
static const wchar_t* SVC = L"InputHistory";

static void initDataDir() {
    wstring exe = exePath();
    g_dir = exe.substr(0, exe.find_last_of(L'\\') + 1);
    wchar_t appdata[MAX_PATH] = {0};
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata);
    g_dataDir = wstring(appdata) + L"\\InputHistory\\";
    CreateDirectoryW(g_dataDir.c_str(), nullptr);
}
static void openFile(const wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    // 用系统默认的 .txt 程序打开（直接调 notepad.exe 会绕过新版记事本的应用包激活而报缺 DLL）
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) {
        wchar_t win[MAX_PATH]; GetWindowsDirectoryW(win, MAX_PATH);
        ShellExecuteW(nullptr, L"open", (wstring(win) + L"\\System32\\notepad.exe").c_str(), (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    }
}
static void killOthers() {
    HWND w = nullptr;
    while ((w = FindWindowExW(HWND_MESSAGE, w, L"InputHistoryWnd", nullptr)) != nullptr) PostMessageW(w, WM_CLOSE, 0, 0);
    w = nullptr;
    while ((w = FindWindowExW(nullptr, w, L"InputHistoryWnd", nullptr)) != nullptr) PostMessageW(w, WM_CLOSE, 0, 0);
}

// ============================================================ 后台进程：监视 config.ini（设置窗口保存后自动生效）
static ULONGLONG fileTime(const wstring& f) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(f.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((ULONGLONG)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
}
static wstring clearToken() {
    wchar_t b[64] = {0};
    GetPrivateProfileStringW(L"main", L"ClearToken", L"", b, 64, (g_dataDir + L"config.ini").c_str());
    return b;
}
static DWORD WINAPI configWatchThread(LPVOID) {
    wstring f = g_dataDir + L"config.ini";
    ULONGLONG last = fileTime(f);
    wstring tok = clearToken();
    for (;;) {
        Sleep(1000);
        ULONGLONG t = fileTime(f);
        if (t == last) continue;
        last = t;
        Sleep(100);
        loadConfig();
        wstring nt = clearToken();
        if (nt != tok) { tok = nt; clearHistory(); }
        last = fileTime(f);
        PostMessageW(g_hwnd, WM_APP + 2, 0, 0);   // 托盘状态刷新
    }
}
// ============================================================ 托盘（设置里可隐藏）
#define WM_TRAY (WM_APP + 1)
#define WM_TRAYSYNC (WM_APP + 2)
enum { ID_PAUSE = 1, ID_SETTINGS, ID_VIEW, ID_HIDE };
static NOTIFYICONDATAW g_nid{};
static UINT g_taskbarCreated = 0;
static bool g_trayShown = false;

static HICON makeIcon(bool paused) {   // 资源里的图标：1 正常，2 暂停（灰）
    HICON ic = nullptr;
    if (FAILED(LoadIconMetric(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(paused ? 2 : 1), LIM_SMALL, &ic)) || !ic)
        ic = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(paused ? 2 : 1), IMAGE_ICON,
                               GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    return ic;
}
static void syncTray(bool force) {
    bool want = g_showTray;
    if (!want) {
        if (g_trayShown) { Shell_NotifyIconW(NIM_DELETE, &g_nid); g_trayShown = false; }
        return;
    }
    if (g_nid.hIcon) DestroyIcon(g_nid.hIcon);
    g_nid.hIcon = makeIcon(g_paused);
    lstrcpynW(g_nid.szTip, g_paused ? L"\x8f93\x5165\x5386\x53f2\xff08\x5df2\x6682\x505c\xff09" : L"\x8f93\x5165\x5386\x53f2\xff08\x2191/\x2193 \x8c03\x51fa\xff09", 128);
    if (!g_trayShown || force) g_trayShown = Shell_NotifyIconW(NIM_ADD, &g_nid) != 0 || g_trayShown;
    else Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void writeIni(const wchar_t* k, const wchar_t* v) { WritePrivateProfileStringW(L"main", k, v, (g_dataDir + L"config.ini").c_str()); }
static void launchSettings() {
    wstring exe = exePath();
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static void trayMenu(HWND hwnd) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, ID_SETTINGS, L"\x8bbe\x7f6e...");
    AppendMenuW(m, MF_STRING, ID_VIEW, L"\x67e5\x770b\x5386\x53f2");
    AppendMenuW(m, MF_STRING, ID_PAUSE, g_paused ? L"\x7ee7\x7eed" : L"\x6682\x505c");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_HIDE, L"\x9690\x85cf\x6258\x76d8\x56fe\x6807");
    POINT p; GetCursorPos(&p);
    SetForegroundWindow(hwnd);
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, hwnd, nullptr);
    DestroyMenu(m);
    switch (cmd) {
    case ID_SETTINGS: launchSettings(); break;
    case ID_VIEW: openFile(g_dataDir + L"history.txt"); break;
    case ID_PAUSE: g_paused = !g_paused; writeIni(L"Enabled", g_paused ? L"0" : L"1"); syncTray(false); break;
    case ID_HIDE: g_showTray = false; writeIni(L"ShowTray", L"0"); syncTray(false); break;
    }
}
static LRESULT CALLBACK agentWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TRAY) {
        UINT ev = LOWORD(l);
        if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) trayMenu(h);
        else if (ev == WM_LBUTTONDBLCLK || ev == WM_LBUTTONUP) launchSettings();
        return 0;
    }
    if (m == WM_TRAYSYNC) { syncTray(false); return 0; }
    if (g_taskbarCreated && m == g_taskbarCreated) { g_trayShown = false; syncTray(true); return 0; }
    if (m == WM_CLOSE) { DestroyWindow(h); return 0; }
    if (m == WM_DESTROY) { if (g_trayShown) Shell_NotifyIconW(NIM_DELETE, &g_nid); PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static int runAgent(HINSTANCE inst, bool fromService) {
    g_mutex = CreateMutexW(nullptr, TRUE, L"Local\\InputHistory_Song");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!fromService) return 0;
        // 服务拉起的（管理员权限）版本优先：让旧的退出
        killOthers();
        DWORD r = WaitForSingleObject(g_mutex, 5000);
        if (r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) return 0;
    }
    initDataDir();
    InitializeCriticalSection(&g_histCs);
    InitializeCriticalSection(&g_stCs);
    InitializeCriticalSection(&g_jobCs);
    InitializeCriticalSection(&g_cfgCs);
    InitializeConditionVariable(&g_jobCv);
    loadConfig();
    loadHistory();

    WNDCLASSW wc{}; wc.lpfnWndProc = agentWndProc; wc.hInstance = inst; wc.lpszClassName = L"InputHistoryWnd";
    RegisterClassW(&wc);
    // 隐藏的顶层窗口（不显示）：接收托盘回调和资源管理器重启广播
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, L"InputHistoryWnd", L"InputHistory", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    // 后台进程是管理员权限，资源管理器发来的消息要放行
    ChangeWindowMessageFilterEx(g_hwnd, WM_CLOSE, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_hwnd, WM_TRAY, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_hwnd, g_taskbarCreated, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(g_hwnd, WM_COMMAND, MSGFLT_ALLOW, nullptr);
    g_nid.cbSize = sizeof(g_nid); g_nid.hWnd = g_hwnd; g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE; g_nid.uCallbackMessage = WM_TRAY;
    syncTray(true);

    CreateThread(nullptr, 0, pollThread, nullptr, 0, nullptr);
    CreateThread(nullptr, 0, workerThread, nullptr, 0, nullptr);
    CreateThread(nullptr, 0, configWatchThread, nullptr, 0, nullptr);
    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, llKeyboard, inst, 0);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    if (hook) UnhookWindowsHookEx(hook);
    return 0;
}

// ============================================================ 系统服务：在每个登录用户的桌面拉起后台进程
static SERVICE_STATUS_HANDLE g_svcHandle = nullptr;
static SERVICE_STATUS g_svcStatus{};
static HANDLE g_svcStop = nullptr;

struct AgentProc { HANDLE proc = nullptr; ULONGLONG lastStart = 0; };

static void setSvcState(DWORD st) {
    g_svcStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_svcStatus.dwCurrentState = st;
    g_svcStatus.dwControlsAccepted = st == SERVICE_RUNNING ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_SESSIONCHANGE) : 0;
    g_svcStatus.dwWin32ExitCode = 0;
    g_svcStatus.dwWaitHint = st == SERVICE_RUNNING ? 0 : 5000;
    SetServiceStatus(g_svcHandle, &g_svcStatus);
}
static DWORD WINAPI svcCtrl(DWORD ctrl, DWORD, LPVOID, LPVOID) {
    if (ctrl == SERVICE_CONTROL_STOP || ctrl == SERVICE_CONTROL_SHUTDOWN) {
        setSvcState(SERVICE_STOP_PENDING);
        SetEvent(g_svcStop);
    }
    return NO_ERROR;
}
static HANDLE launchInSession(DWORD sid) {
    HANDLE user = nullptr;
    if (!WTSQueryUserToken(sid, &user)) return nullptr;
    HANDLE useTok = user;
    // 管理员账户：用提升后的令牌，才能在管理员窗口里也生效
    TOKEN_LINKED_TOKEN linked{};
    DWORD len = 0;
    TOKEN_ELEVATION_TYPE et{};
    if (GetTokenInformation(user, TokenElevationType, &et, sizeof(et), &len) && et == TokenElevationTypeLimited &&
        GetTokenInformation(user, TokenLinkedToken, &linked, sizeof(linked), &len) && linked.LinkedToken) {
        HANDLE prim = nullptr;
        if (DuplicateTokenEx(linked.LinkedToken, MAXIMUM_ALLOWED, nullptr, SecurityImpersonation, TokenPrimary, &prim)) useTok = prim;
        CloseHandle(linked.LinkedToken);
    }
    void* env = nullptr;
    CreateEnvironmentBlock(&env, useTok, FALSE);
    wstring cmd = L"\"" + exePath() + L"\" --agent";
    vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    STARTUPINFOW si{ sizeof(si) };
    si.lpDesktop = (LPWSTR)L"winsta0\\default";
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessAsUserW(useTok, nullptr, buf.data(), nullptr, nullptr, FALSE,
                                   CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW, env, g_dir.c_str(), &si, &pi);
    if (env) DestroyEnvironmentBlock(env);
    if (useTok != user) CloseHandle(useTok);
    CloseHandle(user);
    if (!ok) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
static void WINAPI svcMain(DWORD, LPWSTR*) {
    g_svcHandle = RegisterServiceCtrlHandlerExW(SVC, svcCtrl, nullptr);
    if (!g_svcHandle) return;
    g_svcStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    { wstring exe = exePath(); g_dir = exe.substr(0, exe.find_last_of(L'\\') + 1); }
    setSvcState(SERVICE_RUNNING);
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {   // 安装包只能写英文，这里补上中文名和说明
        if (SC_HANDLE s = OpenServiceW(scm, SVC, SERVICE_CHANGE_CONFIG)) {
            ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                 L"InputHistory \x8f93\x5165\x5386\x53f2");
            SERVICE_DESCRIPTIONW d{ (LPWSTR)L"\x5728\x4efb\x610f\x8f93\x5165\x6846\x7528 \x2191/\x2193 \x8c03\x51fa\x53d1\x9001\x8fc7\x7684\x5185\x5bb9" };
            ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &d);
            SC_ACTION acts[3] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 30000}};
            SERVICE_FAILURE_ACTIONSW fa{ 86400, nullptr, nullptr, 3, acts };
            ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);
            CloseServiceHandle(s);
        }
        CloseServiceHandle(scm);
    }
    std::map<DWORD, AgentProc> agents;
    while (WaitForSingleObject(g_svcStop, 2000) == WAIT_TIMEOUT) {
        WTS_SESSION_INFOW* ss = nullptr; DWORD n = 0;
        if (!WTSEnumerateSessionsW(WTS_CURRENT_SERVER_HANDLE, 0, 1, &ss, &n)) continue;
        for (DWORD i = 0; i < n; ++i) {
            if (ss[i].State != WTSActive || ss[i].SessionId == 0) continue;
            AgentProc& a = agents[ss[i].SessionId];
            if (a.proc && WaitForSingleObject(a.proc, 0) == WAIT_TIMEOUT) continue;   // 还活着
            if (a.proc) { CloseHandle(a.proc); a.proc = nullptr; }
            ULONGLONG now = GetTickCount64();
            if (a.lastStart && now - a.lastStart < 10000) continue;                  // 崩溃保护：10 秒内不重复拉起
            a.lastStart = now;
            a.proc = launchInSession(ss[i].SessionId);
        }
        WTSFreeMemory(ss);
    }
    for (auto& kv : agents) if (kv.second.proc) { TerminateProcess(kv.second.proc, 0); CloseHandle(kv.second.proc); }
    setSvcState(SERVICE_STOPPED);
}

// 安装 / 卸载服务（需管理员；安装包会调用）
static bool installService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!scm) return false;
    wstring bin = L"\"" + exePath() + L"\" --service";
    SC_HANDLE s = CreateServiceW(scm, SVC, L"InputHistory \x8f93\x5165\x5386\x53f2", SERVICE_ALL_ACCESS,
                                 SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                                 bin.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!s && GetLastError() == ERROR_SERVICE_EXISTS) {
        s = OpenServiceW(scm, SVC, SERVICE_ALL_ACCESS);
        if (s) ChangeServiceConfigW(s, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE, bin.c_str(),
                                    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    if (!s) { CloseServiceHandle(scm); return false; }
    SERVICE_DESCRIPTIONW d{ (LPWSTR)L"\x5728\x4efb\x610f\x8f93\x5165\x6846\x7528 \x2191/\x2193 \x8c03\x51fa\x53d1\x9001\x8fc7\x7684\x5185\x5bb9" };
    ChangeServiceConfig2W(s, SERVICE_CONFIG_DESCRIPTION, &d);
    SC_ACTION acts[3] = {{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 30000}};
    SERVICE_FAILURE_ACTIONSW fa{ 86400, nullptr, nullptr, 3, acts };
    ChangeServiceConfig2W(s, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);
    StartServiceW(s, 0, nullptr);
    CloseServiceHandle(s); CloseServiceHandle(scm);
    return true;
}
static bool uninstallService() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE s = OpenServiceW(scm, SVC, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!s) { CloseServiceHandle(scm); return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST; }
    SERVICE_STATUS st{};
    ControlService(s, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 50; ++i) {
        if (!QueryServiceStatus(s, &st) || st.dwCurrentState == SERVICE_STOPPED) break;
        Sleep(200);
    }
    bool ok = DeleteService(s) != 0;
    CloseServiceHandle(s); CloseServiceHandle(scm);
    killOthers();
    return ok;
}
static int serviceState() {   // 0 未安装, 1 已停止, 2 运行中
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE s = OpenServiceW(scm, SVC, SERVICE_QUERY_STATUS);
    int r = 0;
    if (s) { SERVICE_STATUS st{}; r = (QueryServiceStatus(s, &st) && st.dwCurrentState == SERVICE_RUNNING) ? 2 : 1; CloseServiceHandle(s); }
    CloseServiceHandle(scm);
    return r;
}

// ============================================================ 设置窗口（开始菜单「输入历史」打开）
enum { IDC_ENABLE = 101, IDC_PERAPP, IDC_TRAY, IDC_EXCL, IDC_SAVE, IDC_VIEW, IDC_CLEAR, IDC_STATUS, IDC_CLOSE };
static HFONT g_font = nullptr;
static HWND g_set[16];

static HWND mk(HWND p, const wchar_t* cls, const wchar_t* txt, DWORD st, int x, int y, int w, int h, int id, UINT dpi) {
    auto S = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
    HWND c = CreateWindowExW(lstrcmpW(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, txt, WS_CHILD | WS_VISIBLE | st,
                             S(x), S(y), S(w), S(h), p, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)g_font, TRUE);
    return c;
}
static void settingsLoad(HWND h) {
    wstring f = g_dataDir + L"config.ini";
    InitializeCriticalSection(&g_cfgCs);
    loadConfig();
    CheckDlgButton(h, IDC_ENABLE, g_paused ? BST_UNCHECKED : BST_CHECKED);
    CheckDlgButton(h, IDC_PERAPP, cfg.perApp ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_TRAY, g_showTray ? BST_CHECKED : BST_UNCHECKED);
    wstring ex = iniStr(f, L"Exclude", DEFAULT_EXCLUDES), lines;
    for (wchar_t c : ex) { if (c == L',') lines += L"\r\n"; else lines += c; }
    SetDlgItemTextW(h, IDC_EXCL, lines.c_str());
    int st = serviceState();
    SetDlgItemTextW(h, IDC_STATUS, st == 2 ? L"\x540e\x53f0\x670d\x52a1\xff1a\x8fd0\x884c\x4e2d\xff08\x5f00\x673a\x81ea\x52a8\x542f\x52a8\xff09"
                                 : st == 1 ? L"\x540e\x53f0\x670d\x52a1\xff1a\x5df2\x505c\x6b62"
                                           : L"\x540e\x53f0\x670d\x52a1\xff1a\x672a\x5b89\x88c5");
}
static void settingsSave(HWND h) {
    wstring f = g_dataDir + L"config.ini";
    WritePrivateProfileStringW(L"main", L"Enabled", IsDlgButtonChecked(h, IDC_ENABLE) ? L"1" : L"0", f.c_str());
    WritePrivateProfileStringW(L"main", L"PerAppHistory", IsDlgButtonChecked(h, IDC_PERAPP) ? L"1" : L"0", f.c_str());
    WritePrivateProfileStringW(L"main", L"ShowTray", IsDlgButtonChecked(h, IDC_TRAY) ? L"1" : L"0", f.c_str());
    int n = GetWindowTextLengthW(GetDlgItem(h, IDC_EXCL));
    wstring t(n + 1, 0); GetDlgItemTextW(h, IDC_EXCL, &t[0], n + 1); t.resize(n);
    wstring out, cur;
    auto flush = [&]() { wstring x = trim(cur); if (!x.empty()) { if (!out.empty()) out += L","; out += x; } cur.clear(); };
    for (wchar_t c : t) { if (c == L'\r' || c == L'\n' || c == L',') flush(); else cur += c; }
    flush();
    WritePrivateProfileStringW(L"main", L"Exclude", out.c_str(), f.c_str());
}
static LRESULT CALLBACK settingsProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        UINT dpi = GetDpiForWindow(h); if (!dpi) dpi = 96;
        g_font = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
        mk(h, L"STATIC", L"\x5728\x4efb\x610f\x8f93\x5165\x6846\x6309 \x2191 / \x2193 \x8c03\x51fa\x53d1\x9001\x8fc7\x7684\x5185\x5bb9\x3002", 0, 16, 14, 400, 20, 0, dpi);
        mk(h, L"BUTTON", L"\x542f\x7528", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 42, 400, 22, IDC_ENABLE, dpi);
        mk(h, L"BUTTON", L"\x6bcf\x4e2a\x7a0b\x5e8f\x5355\x72ec\x8bb0\x5f55\xff08\x4e0d\x6df7\x5728\x4e00\x8d77\xff09", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 68, 400, 22, IDC_PERAPP, dpi);
        mk(h, L"BUTTON", L"\x663e\x793a\x53f3\x4e0b\x89d2\x6258\x76d8\x56fe\x6807", BS_AUTOCHECKBOX | WS_TABSTOP, 16, 94, 400, 22, IDC_TRAY, dpi);
        mk(h, L"STATIC", L"\x4e0d\x751f\x6548\x7684\x7a0b\x5e8f\xff08\x4e00\x884c\x4e00\x4e2a\xff0c\x5982 notepad.exe\xff09\xff1a", 0, 16, 126, 400, 20, 0, dpi);
        mk(h, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | ES_WANTRETURN | WS_TABSTOP, 16, 148, 400, 150, IDC_EXCL, dpi);
        mk(h, L"BUTTON", L"\x67e5\x770b\x5386\x53f2", BS_PUSHBUTTON | WS_TABSTOP, 16, 310, 96, 30, IDC_VIEW, dpi);
        mk(h, L"BUTTON", L"\x6e05\x7a7a\x5386\x53f2", BS_PUSHBUTTON | WS_TABSTOP, 120, 310, 96, 30, IDC_CLEAR, dpi);
        mk(h, L"BUTTON", L"\x4fdd\x5b58", BS_DEFPUSHBUTTON | WS_TABSTOP, 236, 310, 86, 30, IDC_SAVE, dpi);
        mk(h, L"BUTTON", L"\x5173\x95ed", BS_PUSHBUTTON | WS_TABSTOP, 330, 310, 86, 30, IDC_CLOSE, dpi);
        mk(h, L"STATIC", L"", 0, 16, 352, 400, 20, IDC_STATUS, dpi);
        settingsLoad(h);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_SAVE: settingsSave(h); SetDlgItemTextW(h, IDC_STATUS, L"\x5df2\x4fdd\x5b58\xff0c\x7acb\x5373\x751f\x6548\x3002"); return 0;
        case IDC_VIEW: openFile(g_dataDir + L"history.txt"); return 0;
        case IDC_CLEAR:
            if (MessageBoxW(h, L"\x786e\x5b9a\x6e05\x7a7a\x6240\x6709\x5386\x53f2\xff1f", L"\x8f93\x5165\x5386\x53f2", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                WritePrivateProfileStringW(L"main", L"ClearToken", std::to_wstring(GetTickCount64()).c_str(), (g_dataDir + L"config.ini").c_str());
                if (serviceState() != 2) DeleteFileW((g_dataDir + L"history.txt").c_str());
                SetDlgItemTextW(h, IDC_STATUS, L"\x5386\x53f2\x5df2\x6e05\x7a7a\x3002");
            }
            return 0;
        case IDC_CLOSE: case IDCANCEL: DestroyWindow(h); return 0;
        }
        break;
    case WM_CTLCOLORSTATIC: SetBkMode((HDC)w, TRANSPARENT); return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static int runSettings(HINSTANCE inst) {
    HWND ex = FindWindowW(L"InputHistorySettings", nullptr);
    if (ex) { ShowWindow(ex, SW_RESTORE); SetForegroundWindow(ex); return 0; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    initDataDir();
    WNDCLASSW wc{}; wc.lpfnWndProc = settingsProc; wc.hInstance = inst; wc.lpszClassName = L"InputHistorySettings";
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    UINT dpi = GetDpiForSystem();
    RECT r{0, 0, MulDiv(432, (int)dpi, 96), MulDiv(386, (int)dpi, 96)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    HWND h = CreateWindowW(L"InputHistorySettings", L"\x8f93\x5165\x5386\x53f2", style, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    ShowWindow(h, SW_SHOW);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(h, &msg)) continue;
        TranslateMessage(&msg); DispatchMessageW(&msg);
    }
    return 0;
}

// ============================================================ 入口
//   (无参数)      设置窗口（开始菜单快捷方式）
//   --agent      后台监听（由服务拉起）；--run 手动前台启动同样功能
//   --service    服务入口（SCM 调用）
//   --install / --uninstall   注册/删除系统服务（管理员）
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdLine, int) {
    wstring cmd = cmdLine ? cmdLine : L"";
    auto has = [&](const wchar_t* f) { return cmd.find(f) != wstring::npos; };
    if (has(L"--service")) {
        SERVICE_TABLE_ENTRYW t[] = {{(LPWSTR)SVC, svcMain}, {nullptr, nullptr}};
        return StartServiceCtrlDispatcherW(t) ? 0 : 1;
    }
    if (has(L"--install")) return installService() ? 0 : 1;
    if (has(L"--uninstall")) return uninstallService() ? 0 : 1;
    if (has(L"--agent")) return runAgent(inst, true);
    if (has(L"--run")) return runAgent(inst, false);
    if (has(L"--quit")) { killOthers(); return 0; }
    return runSettings(inst);
}
