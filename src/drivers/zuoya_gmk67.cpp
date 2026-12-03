// Zuoya GMK67 on its 2.4 GHz dongle (05AC:024F, product "USB Dongle"). No battery reading exists over
// the dongle (see gmk67_estimate.h), so the level shown is an estimate kept by a sampler thread:
//  * Cable: the keyboard plugged in by USB shows up as another 05AC:024F device whose bus-reported
//    description is not "USB Dongle" ("USB DEVICE"). Then it counts as charging.
//  * Typing: the dongle's vendor collection (usage page FFB5, report B5, 8-byte reports) answers the
//    read-only RAM query  B5 05 addr 04  with  B5 05 addr 04 d0 d1 d2 d3.  RAM 0x28-0x2B, 0x44-0x47
//    and 0xD8-0xDB change whenever key reports arrive. A change between two samples a minute apart is
//    one active minute, the same measure the drain rate was calibrated with. Only "changed or not" is
//    kept, never the bytes (they carry keycodes).
// Sampling runs once a minute on its own thread, so the estimate does not depend on the poll interval.
// State is kept in HKCU\Software\WirelessBattery\GMK67 (Milli, LastTick, LastActiveMinute).
#include "drivers.h"
#include "gmk67_estimate.h"

#include <cfgmgr32.h>
#include <devpkey.h>

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <thread>

namespace {

constexpr USHORT kVid = 0x05AC, kPid = 0x024F;
const wchar_t* kRegKey = L"Software\\WirelessBattery\\GMK67";
constexpr BYTE kReport = 0xB5, kReadRam = 0x05;
constexpr BYTE kWindows[] = { 0x28, 0x44, 0xD8 };

bool IsVendorCollection(const HidColl& c) {
    return c.page() == 0xFFB5 && c.usage() == 0x0001 && c.inLen() == 8 && c.outLen() == 8;
}

gmk67::State Load() {
    gmk67::State st;
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"Milli", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS &&
        v <= (DWORD)gmk67::kFull)
        st.milli = (int)v;
    ULONGLONG q = 0;
    sz = sizeof(q);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"LastTick", RRF_RT_REG_QWORD, nullptr, &q, &sz) == ERROR_SUCCESS)
        st.lastTick = q;
    sz = sizeof(q);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"LastActiveMinute", RRF_RT_REG_QWORD, nullptr, &q, &sz) == ERROR_SUCCESS)
        st.lastActiveMinute = q;
    return st;
}

void Save(const gmk67::State& st) {
    if (st.milli >= 0) {
        DWORD v = (DWORD)st.milli;
        RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, L"Milli", REG_DWORD, &v, sizeof(v));
    }
    ULONGLONG q = st.lastTick;
    RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, L"LastTick", REG_QWORD, &q, sizeof(q));
    q = st.lastActiveMinute;
    RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, L"LastActiveMinute", REG_QWORD, &q, sizeof(q));
}

// True when a present 05AC:024F USB device other than the dongle exists: the keyboard on its cable.
bool CablePresent() {
    const ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
    ULONG len = 0;
    if (CM_Get_Device_ID_List_SizeW(&len, L"USB", flags) != CR_SUCCESS || len < 2) return false;
    std::wstring list(len, L'\0');
    if (CM_Get_Device_ID_ListW(L"USB", &list[0], len, flags) != CR_SUCCESS) return false;
    for (const wchar_t* id = list.c_str(); *id; id += wcslen(id) + 1) {
        std::wstring s(id);
        for (auto& ch : s) ch = (wchar_t)towupper(ch);
        if (s.rfind(L"USB\\VID_05AC&PID_024F\\", 0) != 0) continue;  // the composite device, not its MI_xx
        DEVINST inst = 0;
        if (CM_Locate_DevNodeW(&inst, const_cast<wchar_t*>(id), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) continue;
        DEVPROPTYPE type = 0;
        wchar_t desc[128] = {};
        ULONG size = sizeof(desc);
        if (CM_Get_DevNode_PropertyW(inst, &DEVPKEY_Device_BusReportedDeviceDesc, &type, (PBYTE)desc, &size, 0) != CR_SUCCESS ||
            type != DEVPROP_TYPE_STRING)
            continue;
        if (_wcsicmp(desc, L"USB Dongle") != 0) return true;
    }
    return false;
}

// Reads the three RAM windows. Returns false when the dongle is missing or does not answer.
// Last outcome, kept in the registry for troubleshooting: 1 read, 2 no collection, 3 open, 4 write, 5 no reply.
DWORD g_diag = 0;

bool ReadActivityBytes(std::vector<BYTE>& out) {
    out.clear();
    g_diag = 2;
    std::vector<HidColl> colls = EnumHid();
    for (const HidColl& c : colls) {
        if (c.vid != kVid || c.pid != kPid || !IsVendorCollection(c)) continue;
        HidDev d;
        g_diag = 3;
        if (!d.Open(c)) continue;
        d.Flush();
        for (BYTE addr : kWindows) {
            g_diag = 4;
            if (!d.Write({ kReport, kReadRam, addr, 0x04 }, 200)) return false;
            g_diag = 5;
            bool got = false;
            std::vector<BYTE> r;
            const ULONGLONG deadline = GetTickCount64() + 500;
            for (ULONGLONG now = GetTickCount64(); now < deadline && !got; now = GetTickCount64()) {
                if (d.Read(r, (int)(deadline - now)) < 0) break;
                if (r.size() < 8 || r[0] != kReport || r[1] != kReadRam || r[2] != addr || r[3] != 0x04) continue;
                out.insert(out.end(), r.begin() + 4, r.begin() + 8);
                got = true;
            }
            if (!got) return false;
        }
        g_diag = 1;
        return true;
    }
    return false;
}

std::mutex g_mu;
gmk67::State g_state;
std::once_flag g_started;

// Journal for checking the estimate against reality (%LOCALAPPDATA%\WirelessBattery\gmk67.log): cable
// on / off, reaching 100%, and an hourly line with the typing minutes of that hour and the typing minutes
// since the last full charge. Counts only, never keys.
void Journal(const wchar_t* fmt, ...) {
    wchar_t dir[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    std::wstring path = std::wstring(dir) + L"\\WirelessBattery";
    CreateDirectoryW(path.c_str(), nullptr);
    path += L"\\gmk67.log";
    FILE* f = _wfopen(path.c_str(), L"a, ccs=UTF-8");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(f, L"%04d-%02d-%02d %02d:%02d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    va_list ap;
    va_start(ap, fmt);
    vfwprintf(f, fmt, ap);
    va_end(ap);
    fputwc(L'\n', f);
    fclose(f);
}

DWORD LoadDword(const wchar_t* name) {
    DWORD v = 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kRegKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v;
}

void SaveDword(const wchar_t* name, DWORD v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, name, REG_DWORD, &v, sizeof(v));
}

void Sampler() {
    {
        std::lock_guard<std::mutex> lock(g_mu);
        g_state = Load();
    }
    std::vector<BYTE> prev, cur;
    DWORD sinceFull = LoadDword(L"ActiveSinceFull");
    DWORD hourActive = 0;
    std::uint64_t hour = (std::uint64_t)std::time(nullptr) / 3600;
    int lastCable = -1;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        Journal(L"start estimate=%.1f%% sinceFull=%lu", g_state.milli / 1000.0, sinceFull);
    }
    for (;;) {
        bool cable = CablePresent();
        bool typed = false;
        if (cable) {
            prev.clear();
        } else if (ReadActivityBytes(cur)) {
            typed = !prev.empty() && cur != prev;
            prev.swap(cur);
        } else {
            prev.clear();
        }
        {
            std::lock_guard<std::mutex> lock(g_mu);
            const std::uint64_t now = (std::uint64_t)std::time(nullptr);
            const gmk67::State before = g_state;
            if (gmk67::Tick(g_state, now, cable, typed)) Save(g_state);
            const double pct = g_state.milli / 1000.0;
            if (g_state.lastActiveMinute != before.lastActiveMinute) {
                SaveDword(L"ActiveSinceFull", ++sinceFull);
                ++hourActive;
            }
            if (lastCable >= 0 && (int)cable != lastCable)
                Journal(cable ? L"cable on estimate=%.1f%% sinceFull=%lu" : L"cable off estimate=%.1f%% sinceFull=%lu", pct, sinceFull);
            lastCable = cable;
            if (g_state.milli == gmk67::kFull && before.milli != gmk67::kFull) {
                Journal(L"full (estimate reached 100%%) sinceFull was %lu", sinceFull);
                SaveDword(L"ActiveSinceFull", sinceFull = 0);
            }
            if (now / 3600 != hour) {
                Journal(L"hour typing=%lu estimate=%.1f%% sinceFull=%lu cable=%d", hourActive, pct, sinceFull, (int)cable);
                hour = now / 3600;
                hourActive = 0;
            }
            DWORD diag = cable ? 0 : g_diag;
            RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, L"LastRead", REG_DWORD, &diag, sizeof(diag));
        }
        Sleep(60 * 1000);
    }
}

}  // namespace

void PollZuoyaGmk67(PollContext& ctx) {
    if (ctx.IsClaimed(kVid, kPid)) return;
    bool present = false;
    for (const HidColl& c : ctx.colls)
        present |= c.vid == kVid && c.pid == kPid && IsVendorCollection(c) && HidProduct(c) == L"USB Dongle";
    if (!present) return;
    // Claimed so that the AULA / SONiX drivers, which also look at 05AC:024F, send nothing to this dongle.
    ctx.Claim(kVid, kPid);
    std::call_once(g_started, [] { std::thread(Sampler).detach(); });

    gmk67::State st;
    {
        std::lock_guard<std::mutex> lock(g_mu);
        st = g_state;
    }
    if (st.lastTick == 0) st = Load();  // sampler not done with its first round yet
    const bool cable = CablePresent();

    DeviceStatus s;
    s.key = L"zuoya:gmk67";
    s.name = L"Zuoya GMK67";
    s.kind = DeviceKind::Keyboard;
    s.via = cable ? L"USB cable" : L"2.4 GHz receiver";
    int pct = gmk67::Percent(st);
    if (pct >= 0) {
        s.percent = pct;
        s.charging = cable && pct < 100;
        s.full = cable && pct >= 100;
        s.detail = L"Estimate with ~15% slack; " + std::to_wstring(LoadDword(L"ActiveSinceFull")) +
                   L" typing minutes since the last full charge";
    } else {
        s.note = L"Plug the keyboard in by cable once to start the estimate";
    }
    ctx.out.push_back(s);
}
