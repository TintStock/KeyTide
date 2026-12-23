// KeyTide - Piano Autoplayer - Copyright (c) 2026 TintStock
// SPDX-License-Identifier: MIT

#define NOMINMAX
#include <windows.h>
#include <string>
#include <vector>
#include <map>
#include <cwctype>
#include <commctrl.h>
#include <random>
#include <algorithm>
#include <set>
#include <chrono>
#include <mmsystem.h>
#include <objidl.h>
#include <shellapi.h>
#include <cmath>
using std::min; using std::max;
#include <gdiplus.h>

#pragma comment(lib, "Comctl32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")

#define ID_EDIT_SHEET 101
#define ID_EDIT_NEXT 102
#define ID_BUTTON_TOGGLE 103
#define ID_TIMER_CHECK 104

static std::wstring DisplayMusic;
static size_t CurrentPos = 0;
static bool isPlaying = false;
static bool isKeyDown = false;

struct KeyEvent { WORD vk; bool up; };
struct Note { WORD vk; double downAt; wchar_t ch; };
static std::multimap<double, KeyEvent> Queue;   // eventos agendados (tempo em ms)
static std::wstring CurrentPressedPreview;           // últimas notas tocadas
static std::vector<Note> CurrentNotes;          // nota/acorde que você está segurando
static std::set<WORD> KeysDown;                 // teclas realmente abaixadas agora
static double BusyUntil = 0;                    // fim do último toque agendado
static double Pace = 1.0;                       // "humor" do pianista: varia devagar
static std::mt19937 Gen{ std::random_device{}() };
static HWND hEditSheet = nullptr;

// ---------- animação ----------
struct Spring {
    float x = 0, v = 0, to = 0, k = 260, c = 16;   // k = rigidez, c = atrito
    void step(float dt) {
        for (; dt > 0; dt -= 0.004f) { float h = std::min(dt, 0.004f); v += (k * (to - x) - c * v) * h; x += v * h; }
    }
};
struct Particle { float x, y, vx, vy, life; int tone; };
static Spring Slide{ 0, 0, 0, 220, 17 }, Progress{ 0, 0, 0, 90, 14 };
static Spring Thumb{ 1, 0, 1, 260, 19 };
static Spring Modal{ 0, 0, 0, 190, 22 }, Knob{ 0, 0, 0, 320, 17 }, Dock{ 0, 0, 0, 130, 21 };
static Spring TabIn{ 0, 0, 0, 260, 15 }, Pull{ 0, 0, 0, 320, 18 };
static int Page = 0, Dockstate = 0;          // Page: 1 Settings, 2 How to Play
static float PageT = 0;
static bool AutoHide = false;                // desligado por padrão
static double LastTouch = 0;
static HWND hTab = nullptr;
static POINT Home{};  // piano e seletor
static std::vector<Particle> Particles;
static bool RealNotes = true;
static int Combo = 0, Best = 0, Total = 0;          // Total de toques = experiência
static std::wstring ToastText;
static bool Animating = true;
static double LastHit = 0;
static float Toast = 0, Scale = 1;   // Scale = DPI da tela (texto nítido)
static float Intro = 0, Ripple = 1, RippleX = 0, RippleY = 0, Glow = 0;

static std::vector<WORD> HotKeys;                  // atalhos para tocar (configuráveis)
static std::vector<std::pair<std::wstring, std::wstring>> Songs;   // biblioteca: nome, partitura
static std::vector<size_t> History;                // para voltar trechos
static bool Capturing = false;
static int SongPage = 0, Confirm = -1;
static HWND hEditName = nullptr;
static Spring Tide{ 0, 0, 0, 60, 7 };
static float Energy = 0, Phase = 0;

static const wchar_t* Invalid = L"\":.,^~-=";
static std::wstring Clean(const std::wstring& in, int* removed = nullptr) {
    std::wstring out;
    for (wchar_t c : in) {
        if (c == L'\r') continue;
        if (c == L'\n') out += L"\r\n";
        else if (!wcschr(Invalid, c)) out += c;
        else if (removed) ++*removed;
    }
    return out;
}

static std::map<wchar_t, WORD> customKeyMap = {
    {L'-', VK_OEM_MINUS}, {L'=', VK_OEM_PLUS},
    {L'[', VK_OEM_4}, {L']', VK_OEM_6}
};

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && wParam == 'A') {
        SendMessageW(hwnd, EM_SETSEL, 0, -1);
        return 0;
    }
    if (msg == WM_CHAR && wParam && wcschr(Invalid, (wchar_t)wParam)) return 0;
    if (msg == WM_PASTE && OpenClipboard(hwnd)) {
        std::wstring text;
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
            if (const wchar_t* p = (const wchar_t*)GlobalLock(h)) { text = p; GlobalUnlock(h); }
        CloseClipboard();
        int removed = 0;
        text = Clean(text, &removed);
        SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)text.c_str());
        History.clear(); CurrentPos = 0;
        if (removed) { ToastText = L"Removed " + std::to_wstring(removed) + L" invalid characters"; Toast = 3; }
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static std::pair<WORD, bool> CharToVkShift(wchar_t ch) {
    auto it = customKeyMap.find(ch);
    if (it != customKeyMap.end()) return { it->second, false };
    SHORT vk = VkKeyScanW(ch);
    if (vk != -1) return { (WORD)(vk & 0xFF), (vk & 0x0100) != 0 };
    return { 0, false };
}

static void SendKey(WORD vk, bool up) {
    INPUT k = {};
    k.type = INPUT_KEYBOARD;
    k.ki.wScan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    k.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
    SendInput(1, &k, sizeof(INPUT));
}

static double NowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// Atraso em curva de sino: quase sempre perto da média, raramente nos extremos.
static double Human(double mean, double dev, double lo, double hi) {
    std::normal_distribution<> d(mean, dev);
    return std::clamp(d(Gen), lo, hi);
}

// Para tudo na hora (botão Stop ou fechar a janela).
static void ReleaseAllNotes() {
    Queue.clear();
    for (WORD vk : KeysDown) SendKey(vk, true);
    KeysDown.clear();
    CurrentNotes.clear();
    BusyUntil = 0;
}

// Você soltou o atalho: cada dedo levanta em um momento um pouco diferente.
static void ReleaseCurrentNotes() {
    double now = NowMs();
    for (const Note& n : CurrentNotes) {
        double t = now + Human(35, 15, 8, 80) * Pace;
        t = std::max(t, n.downAt + Human(65, 15, 40, 100)); // toque rápido ainda soa
        Queue.insert({ t, { n.vk, true } });
    }
    CurrentNotes.clear();
}

static std::wstring GetNextKeys(const std::wstring& text) {
    if (CurrentPos >= text.size()) CurrentPos = 0;
    while (CurrentPos < text.size()) {
        wchar_t c = text[CurrentPos];
        if (iswspace(c) || c == L'/' || c == L'^') { CurrentPos++; continue; }
        if (c == L'[') {
            size_t start = ++CurrentPos;
            size_t end = text.find(L']', start);
            if (end == std::wstring::npos) { CurrentPos = text.size(); return text.substr(start); }
            CurrentPos = end + 1;
            return text.substr(start, end - start);
        }
        CurrentPos++;
        return std::wstring(1, c);
    }
    return L"";
}

static const std::wstring Whites = L"1234567890qwertyuiopasdfghjklzxcvbnm";

static wchar_t BlackChar(int i) {
    int n = i % 7;
    if (i >= 35 || n == 2 || n == 6) return 0;
    wchar_t c = Whites[i];
    return iswdigit(c) ? L")!@#$%^&*("[c - L'0'] : (wchar_t)towupper(c);
}
// Piano virtual -> piano real: a tecla "1" é C2 e a última ("m") é C7.
static std::wstring NoteName(wchar_t ch) {
    for (int i = 0; i < 36; i++) {
        bool white = ch == Whites[i], black = BlackChar(i) && ch == BlackChar(i);
        if (white || black)
            return std::wstring(1, L"CDEFGAB"[i % 7]) + (black ? L"#" : L"") + std::to_wstring(2 + i / 7);
    }
    return L"";
}

static void Burst(float x, float y) {
    static std::uniform_real_distribution<float> vx(-80, 80), vy(-150, -40);
    for (int i = 0; i < 6; i++) Particles.push_back({ x, y, vx(Gen), vy(Gen), 1 });
}

// Chamado a cada nota/acorde: empurra as molas.
static void UpdateUI() {
    Slide.x = 60; Slide.v = 0;
    Glow = 1;
    double hit = NowMs();
    Combo = hit - LastHit < 2500 ? Combo + 1 : 1;   // sequência sem pausas longas
    LastHit = hit;
    Best = std::max(Best, Combo);
    Total++;
    Energy = 1;
    std::uniform_real_distribution<float> nx(60, 500), nv(-40, 40);
    Particles.push_back({ nx(Gen), 500, nv(Gen), -260, 1.5f, 2 });
    const wchar_t* cheer = Combo == 10 ? L"10 in a row. Keep going!" : Combo == 25 ? L"25 streak. You're on fire!"
        : Combo == 50 ? L"50 streak. Incredible!" : Combo == 100 ? L"100 streak. Legendary!" : nullptr;
    if (Total % 100 == 0) cheer = L"Level up!";
    if (cheer) {
        ToastText = cheer; Toast = 3;
        for (int i = 0; i < 40; i++) Burst(60 + 11.0f * i, 505);
    }
    if (DisplayMusic.find_first_not_of(L" \r\n\t/^", CurrentPos) == std::wstring::npos) {
        ToastText = L"Song complete. Nicely played!";
        Toast = 3;   // fim da música: confete
        std::uniform_real_distribution<float> px(20, 540), vx(-60, 60), vy(-420, -160);
        for (int i = 0; i < 90; i++) Particles.push_back({ px(Gen), 650, vx(Gen), vy(Gen), 1.6f, i % 2 });
    }
    for (size_t i = 0; i < CurrentPressedPreview.size(); i++) Burst(50 + 46.0f * i, 505);
}

static int Feel = 1;   // 0 = Tight, 1 = Natural, 2 = Loose

static int Pitch(wchar_t ch) {
    for (int i = 0; i < 36; i++) {
        if (ch == Whites[i]) return i * 2;
        if (BlackChar(i) && ch == BlackChar(i)) return i * 2 + 1;
    }
    return 36;
}

static void PressNextNote() {
    int len = GetWindowTextLengthW(hEditSheet);
    DisplayMusic.assign(len, L'\0');
    GetWindowTextW(hEditSheet, &DisplayMusic[0], len + 1);

    History.push_back(CurrentPos);
    std::wstring keys = GetNextKeys(DisplayMusic);
    if (keys.empty()) return;

    const std::wstring shown = keys;
    keys.erase(std::remove_if(keys.begin(), keys.end(), [](wchar_t c) { return iswspace(c) != 0; }), keys.end());
    // Um pianista costuma "rolar" o acorde do grave para o agudo.
    std::stable_sort(keys.begin(), keys.end(), [](wchar_t a, wchar_t b) { return Pitch(a) < Pitch(b); });
    if (keys.size() > 1 && Human(0, 1, -3, 3) > 1.3) {   // às vezes um dedo chega antes
        std::uniform_int_distribution<size_t> pick(0, keys.size() - 2);
        size_t i = pick(Gen);
        std::swap(keys[i], keys[i + 1]);
    }

    Pace = std::clamp(0.85 * Pace + 0.15 + Human(0, 0.06, -0.15, 0.15), 0.75, 1.3);

    // "Perceber": saltos grandes no teclado pedem mais tempo; trechos rápidos, menos.
    static double lastPress = 0, lastCenter = 36;
    double now = NowMs(), since = now - lastPress, center = 0;
    for (wchar_t c : keys) center += Pitch(c);
    center /= std::max<size_t>(1, keys.size());
    const double feel = Feel == 0 ? 0.35 : Feel == 1 ? 1.0 : 1.7;
    const double fast = std::clamp(since / 400.0, 0.4, 1.0);
    double react = (Human(11, 5, 2, 26) + std::min(std::abs(center - lastCenter), 30.0) * 0.35) * fast;
    if (since > 250 && Human(0, 1, -3, 3) > 1.8) react += Human(28, 10, 10, 50);   // leve hesitação
    lastPress = now; lastCenter = center;

    double t = std::max(now + react * feel, BusyUntil);
    int previous = -1;

    for (wchar_t ch : keys) {
        if (iswspace(ch)) continue;
        auto [vk, shift] = CharToVkShift(ch);
        if (vk == 0) continue;

        if (previous >= 0) {   // intervalo antes deste dedo
            bool otherHand = std::abs(Pitch(ch) - previous) >= 14;
            double gap = otherHand ? Human(6, 6, 0, 22) : Human(11, 5, 2, 28);
            if (Human(0, 1, -3, 3) > 1.7) gap += Human(15, 5, 6, 26);
            t += gap * feel * Pace;
        }
        previous = Pitch(ch);

        // Nota repetida ainda abaixada: levanta o dedo antes de tocar de novo.
        bool pending = false;
        for (auto it = Queue.begin(); it != Queue.end();) {
            if (it->second.vk == vk && it->second.up) { it = Queue.erase(it); pending = true; }
            else ++it;
        }
        if (pending) {
            Queue.insert({ t, { vk, true } });
            t += Human(25, 6, 15, 40);
        }

        if (shift) {
            Queue.insert({ t, { VK_SHIFT, false } });
            t += Human(6, 2, 3, 10);
        }
        Queue.insert({ t, { vk, false } });
        CurrentNotes.push_back({ vk, t, ch });
        if (shift) {
            t += Human(8, 3, 4, 14);
            Queue.insert({ t, { VK_SHIFT, true } });
        }

    }

    BusyUntil = t;
    CurrentPressedPreview = shown;
    UpdateUI();
}

static void ResetKeys() {
    HotKeys.clear();
    for (wchar_t ch : { L'-', L'=', L'[', L']' }) {
        SHORT vk = VkKeyScanW(ch);
        if (vk != -1) HotKeys.push_back(vk & 0xFF);
    }
}
static std::wstring KeyName(WORD vk) {
    wchar_t c = (wchar_t)MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR);
    bool special = c <= 32 || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE);
    if (!special) return std::wstring(1, c);
    wchar_t name[32] = L"?";
    GetKeyNameTextW(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16, name, 32);
    return name;
}
// Teclas de nota ficam de fora: o próprio programa as aperta.
static bool Allowed(WPARAM vk) {
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) return false;
    for (int no : { VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN, VK_ESCAPE, VK_PRIOR }) if (vk == no) return false;
    return true;
}
static bool IsAnyHotKeyDown() {
    if (Capturing) return false;
    for (WORD vk : HotKeys) if (GetAsyncKeyState(vk) & 0x8000) return true;
    return false;
}
static void GoBack() {
    for (int i = 0; i < 4 && !History.empty(); i++) { CurrentPos = History.back(); History.pop_back(); }
    Slide.x = -60;
}

static void Tick() {
    if (!isPlaying) return;

    static bool backHeld = false;
    bool back = (GetAsyncKeyState(VK_PRIOR) & 0x8000) != 0;   // Page Up volta um trecho
    if (back && !backHeld) GoBack();
    backHeld = back;
    bool down = IsAnyHotKeyDown();
    if (down && !isKeyDown) { isKeyDown = true; PressNextNote(); }
    else if (!down && isKeyDown) { isKeyDown = false; ReleaseCurrentNotes(); }

    double now = NowMs();
    while (!Queue.empty() && Queue.begin()->first <= now) {
        KeyEvent e = Queue.begin()->second;
        Queue.erase(Queue.begin());
        SendKey(e.vk, e.up);
        if (e.up) KeysDown.erase(e.vk); else KeysDown.insert(e.vk);
    }
}

using namespace Gdiplus;

static const Color Navy(20, 33, 61), Cream(244, 237, 224), Coral(255, 92, 77), Soft(33, 49, 84), Muted(160, 166, 184);

struct Btn { RectF r; Spring s{ 1, 0, 1, 420, 14 }; };
enum { PLAY, NOTATION, SAMPLE, SETTINGS, HELP, AUTOHIDE, CLOSE, LINK, BACK, RESTART, LIBRARY,
    SAVESONG, PREV, NEXT, ADDKEY, RESETKEYS, FEEL0, FEEL1, FEEL2, KEY0, ROW0 = KEY0 + 6, DEL0 = ROW0 + 5, COUNT = DEL0 + 5 };
static Btn Buttons[COUNT];
static void SetupButtons() {
    const RectF fixed[] = { { 24, 560, 160, 46 }, { 316, 560, 220, 46 }, { 246, 110, 140, 28 }, { 396, 24, 140, 34 },
        { 396, 66, 140, 34 }, { 422, 143, 84, 40 }, { 200, 570, 160, 44 }, { 300, 204, 220, 30 },
        { 120, 345, 70, 26 }, { 198, 345, 82, 26 }, { 396, 110, 140, 28 }, { 416, 98, 120, 42 },
        { 24, 514, 90, 34 }, { 446, 514, 90, 34 }, { 44, 374, 170, 40 }, { 230, 374, 130, 40 },
        { 44, 500, 148, 36 }, { 206, 500, 148, 36 }, { 368, 500, 148, 36 } };
    for (int i = 0; i < KEY0; i++) Buttons[i].r = fixed[i];
    for (int i = 0; i < 6; i++) Buttons[KEY0 + i].r = RectF(44 + i * 80.0f, 312, 70, 44);
    for (int i = 0; i < 5; i++) {
        Buttons[ROW0 + i].r = RectF(24, 160 + i * 70.0f, 440, 58);
        Buttons[DEL0 + i].r = RectF(474, 169 + i * 70.0f, 62, 40);
    }
}
static int Pressed = -1, Clicked = 0;

static void ReadSheet() {
    int len = GetWindowTextLengthW(hEditSheet);
    DisplayMusic.assign(len, L'\0');
    GetWindowTextW(hEditSheet, &DisplayMusic[0], len + 1);
}

static void Round(Graphics& g, RectF r, float rad, Color fill) {
    GraphicsPath p; float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
    SolidBrush b(fill); g.FillPath(&b, &p);
}

// Uma única fonte em tudo: Georgia (criada uma vez por tamanho).
static Font* Georgia(float size) {
    static std::map<int, Font*> cache;
    Font*& f = cache[(int)size];
    if (!f) { FontFamily fam(L"Georgia"); f = new Font(&fam, size, FontStyleRegular, UnitPixel); }
    return f;
}
static void Text(Graphics& g, const std::wstring& t, RectF r, float size, Color c, StringAlignment align = StringAlignmentNear) {
    SolidBrush b(c);
    StringFormat sf;
    sf.SetAlignment(align);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);
    g.DrawString(t.c_str(), -1, Georgia(size), r, &sf, &b);
}
static void Shadow(Graphics& g, RectF r, float rad) {
    for (int i = 3; i > 0; i--)
        Round(g, RectF(r.X - i, r.Y + i * 2, r.Width + i * 2, r.Height), rad + i, Color(22, 0, 0, 0));
}

static std::wstring Show(const std::wstring& keys) {
    if (!RealNotes) return keys;
    std::wstring out;
    for (wchar_t ch : keys) {
        std::wstring n = NoteName(ch);
        if (!n.empty()) out += (out.empty() ? L"" : L" ") + n;
    }
    return out.empty() ? keys : out;
}

// Entrada em cascata com "elastic out".
static float Enter(int order) {
    float p = std::clamp(Intro * 1.1f - order * 0.12f, 0.0f, 1.0f);
    float e = (p <= 0) ? 0 : (p >= 1) ? 1 : powf(2, -10 * p) * sinf((p * 10 - 0.75f) * 2.0944f) + 1;
    return (1 - e) * 60;
}

static RectF Scaled(const Btn& b, float dy) {
    float w = b.r.Width * b.s.x, h = b.r.Height * (2 - b.s.x); // squash & stretch
    return RectF(b.r.X + (b.r.Width - w) / 2, b.r.Y + dy + (b.r.Height - h) / 2, w, h);
}

static void DrawButton(Graphics& g, int id, const std::wstring& label, Color fill, Color text, float dy) {
    RectF r = Scaled(Buttons[id], dy);
    Round(g, r, r.Height / 2, fill);
    if (Ripple < 1 && Clicked == id) {
        GraphicsState st = g.Save(); g.SetClip(r);
        float rad = 170 * (1 - powf(1 - Ripple, 3));
        SolidBrush b(Color((BYTE)(90 * (1 - Ripple)), 255, 255, 255));
        g.FillEllipse(&b, RippleX - rad, RippleY - rad, rad * 2, rad * 2);
        g.Restore(st);
    }
    Text(g, label, r, 16, text, StringAlignmentCenter);
}

static float Elastic(float p) {
    p = std::clamp(p, 0.0f, 1.0f);
    return (p <= 0) ? 0 : (p >= 1) ? 1 : powf(2, -10 * p) * sinf((p * 10 - 0.75f) * 2.0944f) + 1;
}

static void Card(Graphics& g, float y, float h, float dx, const wchar_t* title, const wchar_t* body) {
    RectF r(24 + dx, y, 512, h);
    Round(g, r, 14, Cream);
    Text(g, title, RectF(r.X + 16, y + 8, 380, 24), 18, Coral);
    SolidBrush b(Navy);
    g.DrawString(body, -1, Georgia(14), RectF(r.X + 16, y + 36, r.Width - (Page == 1 ? 140 : 30), h - 38), NULL, &b);
}

// Settings e How to Play: cada peça chega de um lado e se encaixa.
static const wchar_t* Version = L"1.2.0";
static bool ShowLog = false;   // novidades: aparece uma vez por versão

static void DrawOverlay(Graphics& g) {
    float m = Modal.x;
    if (m < 0.01f) return;
    GraphicsState state = g.Save();
    GraphicsPath circle; float rad = m * 950;   // a tela se abre em círculo a partir do clique
    circle.AddEllipse(RippleX - rad, RippleY - rad, rad * 2, rad * 2);
    g.SetClip(&circle);
    SolidBrush veil(Navy); g.FillRectangle(&veil, 0, 0, 560, 644);
    Pen ring(Coral, 6); g.DrawPath(&ring, &circle);
    auto in = [&](int order) { return (1 - Elastic(PageT * 1.3f - order * 0.11f)) * 600; };
    Text(g, Page == 1 ? L"Settings" : Page == 2 ? L"How to Play?" : Page == 3 ? L"Library" : L"What's new", RectF(22 - in(0) * .3f, 26, 510, 46), 32, Cream);
    if (Page == 1) {
        Card(g, 110, 108, -in(1), L"Auto Hide", L"While you play without touching the window, it slides to the side. Pull the coral arrow to bring it back.");
        RectF t = Scaled(Buttons[AUTOHIDE], 0); t.X += in(2);
        Round(g, t, t.Height / 2, AutoHide ? Coral : Muted);
        Round(g, RectF(t.X + 4 + Knob.x * (t.Width - t.Height), t.Y + 4, t.Height - 8, t.Height - 8), (t.Height - 8) / 2, Cream);
        float dx = in(2);
        Round(g, RectF(24 + dx, 234, 512, 200), 14, Cream);
        Text(g, L"Play shortcuts", RectF(40 + dx, 242, 400, 24), 18, Coral);
        Text(g, L"Click a key to remove it. Keep at least one.", RectF(40 + dx, 272, 480, 22), 14, Navy);
        for (size_t i = 0; i < HotKeys.size(); i++) {
            RectF r = Scaled(Buttons[KEY0 + i], in(3 + (int)i * .5f));
            Round(g, r, 10, Navy);
            Text(g, KeyName(HotKeys[i]) + (HotKeys.size() > 1 ? L"  \u00d7" : L""), r, 16, Cream, StringAlignmentCenter);
        }
        DrawButton(g, ADDKEY, Capturing ? L"Press a key..." : L"+ Add key", Capturing ? Navy : Coral, Cream, in(4));
        DrawButton(g, RESETKEYS, L"Reset", Muted, Navy, in(4));
        Round(g, RectF(24 - in(4), 450, 512, 100), 14, Cream);
        Text(g, L"Human feel", RectF(40 - in(4), 462, 400, 24), 18, Coral);
        const wchar_t* names[3] = { L"Tight", L"Natural", L"Loose" };
        for (int i = 0; i < 3; i++) DrawButton(g, FEEL0 + i, names[i], Feel == i ? Coral : Navy, Cream, in(5));
    } else if (Page == 2) {
        Card(g, 86, 100, -in(1), L"Made for Roblox", L"This app was originally designed to play piano on Roblox. Roblox uses the same structure as virtual pianos, so it also works on websites and other games with the same QWERTY piano mechanic.");
        Card(g, 196, 76, in(2), L"Find sheets", L"Copy a song there and paste it into the Sheet box.");
        RectF link = Scaled(Buttons[LINK], 0); link.X += in(2);
        Round(g, link, link.Height / 2, Coral);
        Text(g, L"vp-sheets.arijan.dev \u2197", link, 15, Cream, StringAlignmentCenter);
        Card(g, 282, 146, -in(3), L"How it works", L"Click Play, then click on your game. Each press of a play shortcut (default - = [ ]) makes the program type the next note or chord of your sheet. Hold to sustain, release to lift. Page Up goes back a little. Keys inside [brackets] play together.");
        Card(g, 438, 112, in(4), L"You keep the rhythm", L"It does not play the song by itself. It types the right keys for you, but the song only sounds perfect if you press your shortcuts in time with the music.");
    } else if (Page == 4) {
        Text(g, L"Version 1.2.0, compared with 1.0.0", RectF(24 - in(1), 78, 500, 24), 15, Muted);
        Card(g, 112, 108, -in(1), L"Your music", L"Sheet library to save, load and delete songs. Invalid characters are now removed from sheets automatically.");
        Card(g, 230, 108, in(2), L"Your controls", L"Choose or remove play shortcuts. New Back and Restart buttons, Page Up to go back and a clickable progress bar.");
        Card(g, 348, 108, -in(3), L"More human", L"Reaction time, rolled chords, two-hand offsets and a Human feel setting: Tight, Natural or Loose.");
        Card(g, 466, 90, in(4), L"New look", L"Circular page reveals, wave title, card flips, floating notes and a coral tide.");
    } else {
        Round(g, RectF(24 - in(1), 98, 380, 42), 12, Cream);
        DrawButton(g, SAVESONG, L"Save", Coral, Cream, -in(1));
        if (Songs.empty()) Text(g, L"Type a name above and save the current sheet.", RectF(24, 180, 512, 40), 15, Muted, StringAlignmentCenter);
        for (int i = 0; i < 5 && SongPage * 5 + i < (int)Songs.size(); i++) {
            float e = Elastic(PageT * 1.5f - i * .12f);   // as linhas viram como cartas
            RectF r = Scaled(Buttons[ROW0 + i], 0);
            r.Y += r.Height * (1 - e) / 2; r.Height *= e;
            if (e < .05f) continue;
            Round(g, r, std::min(12.0f, r.Height / 2), Soft);
            Text(g, Songs[SongPage * 5 + i].first, RectF(r.X + 16, r.Y, r.Width - 24, r.Height), 18, Cream);
            DrawButton(g, DEL0 + i, Confirm == i ? L"Sure?" : L"\u00d7", Confirm == i ? Coral : Soft, Cream, 0);
        }
        if (SongPage > 0) DrawButton(g, PREV, L"Previous", Soft, Cream, 0);
        if ((SongPage + 1) * 5 < (int)Songs.size()) DrawButton(g, NEXT, L"Next", Soft, Cream, 0);
    }
    DrawButton(g, CLOSE, L"Done", Coral, Cream, in(5));
    g.Restore(state);
}

static std::wstring Hint() {
    std::wstring s = L"Hold ";
    for (WORD vk : HotKeys) s += L" " + KeyName(vk);
    return s + L"  to play. Release to lift.";
}

static void Draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Navy);
    LinearGradientBrush glow(PointF(0, 0), PointF(0, 260), Color(255, 30, 46, 82), Navy);
    g.FillRectangle(&glow, 0, 0, 560, 259);

    for (int layer = 0; layer < 2; layer++) {   // maré coral que sobe com a sequência
        PointF p[31]; float level = 644 - 12 - Tide.x;
        for (int i = 0; i < 30; i++) p[i] = PointF(i * 560.0f / 29, level + layer * 9 + sinf(i * .45f + Phase * (layer ? -1.3f : 1)) * (4 + 9 * Energy));
        GraphicsPath wave; wave.AddCurve(p, 30); wave.AddLine(560.0f, 644.0f, 0.0f, 644.0f); wave.CloseFigure();
        SolidBrush b(Color(layer ? 40 : 28, 255, 92, 77)); g.FillPath(&b, &wave);
    }

    float y = Enter(0);
    float tx = 20;
    for (int i = 0; i < 7; i++) {   // letras caem uma a uma e fazem onda ao tocar
        wchar_t c[2] = { L"KeyTide"[i], 0 };
        float drop = (1 - Elastic(Intro * 1.4f - i * .1f)) * -70;
        Text(g, c, RectF(tx, 24 + drop + sinf(Phase * 2 - i * .8f) * 4 * Energy, 44, 46), 32, Cream);
        RectF box; g.MeasureString(c, -1, Georgia(32), PointF(0, 0), StringFormat::GenericTypographic(), &box);
        tx += box.Width + 1;
    }
    Text(g, L"Piano Autoplayer", RectF(160, 31 - y, 220, 34), 18, Coral);
    Text(g, Hint(), RectF(22, 74 - y, 510, 22), 14, Muted);
    DrawButton(g, SETTINGS, L"Settings", Coral, Cream, -y);
    DrawButton(g, HELP, L"How to Play?", Coral, Cream, -y);

    y = Enter(1);
    Text(g, L"Sheet", RectF(22, 108 + y, 200, 26), 18, Cream);
    Shadow(g, RectF(24, 140 + y, 512, 190), 14);
    Round(g, RectF(24, 140 + y, 512, 190), 14, Cream);

    y = Enter(2);
    if (!DisplayMusic.empty())
        Text(g, std::to_wstring((int)(std::clamp(Progress.x, 0.0f, 1.0f) * 100 + .5f)) + L"% played", RectF(336, 344 + y, 200, 26), 14, Muted, StringAlignmentFar);
    Text(g, L"Up next", RectF(22, 344 + y, 200, 26), 18, Cream);
    size_t saved = CurrentPos;
    float x = 24 + Slide.x;
    int count = 0;
    while (count < 8 && CurrentPos < DisplayMusic.size()) {
        std::wstring k = GetNextKeys(DisplayMusic);
        if (k.empty()) break;
        k = Show(k);
        RectF box; g.MeasureString(k.c_str(), -1, Georgia(18), PointF(0, 0), &box);
        float w = std::max(46.0f, box.Width + 20);
        if (x + w > 540 && count > 0) break;
        w = std::min(w, 512.0f);
        float grow = count == 0 ? Glow * 4 : 0;
        Round(g, RectF(x - grow, 378 + y - grow, w + grow * 2, 46 + grow * 2), 12, count == 0 ? Coral : Soft);
        Text(g, k, RectF(x, 378 + y, w, 46), 18, Cream, StringAlignmentCenter);
        x += w + 8; count++;
    }
    CurrentPos = saved;
    if (!count)
        Text(g, DisplayMusic.empty() ? L"Paste a sheet above, then press Play." : L"End of song. The next hit starts over.", RectF(22, 378 + y, 514, 46), 15, Muted);

    DrawButton(g, LIBRARY, L"Library", Coral, Cream, Enter(1));
    DrawButton(g, BACK, L"Back", Soft, Cream, y);
    DrawButton(g, RESTART, L"Restart", Soft, Cream, y);
    y = Enter(3);
    Text(g, L"Level " + std::to_wstring(1 + Total / 100) + L"     Streak " + std::to_wstring(Combo) + L"     Best " + std::to_wstring(Best), RectF(236, 446 + y, 300, 26), Combo > 9 ? 16.0f : 14.0f, Combo > 9 ? Coral : Muted, StringAlignmentFar);
    Text(g, L"Now playing", RectF(22, 446 + y, 200, 26), 18, Cream);
    std::wstring now = Show(CurrentPressedPreview);
    Text(g, now.empty() ? L"\u2014" : now, RectF(22, 478 + y - Glow * 5, 514, 52), 34, CurrentNotes.empty() ? Muted : Coral);

    if (DisplayMusic.empty()) DrawButton(g, SAMPLE, L"Try a sample", Coral, Cream, Enter(1));
    y = Enter(4);
    Shadow(g, Scaled(Buttons[PLAY], y), 23);
    if (!isPlaying && !DisplayMusic.empty() && NowMs() - LastTouch < 8000) {
        float t = (float)fmod(NowMs() / 1400.0, 1.0);
        RectF r = Buttons[PLAY].r; r.Inflate(12 * t, 12 * t); r.Y += y;
        Round(g, r, r.Height / 2, Color((BYTE)(90 * (1 - t)), 255, 92, 77));
    }
    DrawButton(g, PLAY, isPlaying ? L"Stop" : L"Play", isPlaying ? Cream : Coral, isPlaying ? Navy : Cream, y);
    RectF seg = Scaled(Buttons[NOTATION], y);
    Round(g, seg, seg.Height / 2, Soft);
    float half = seg.Width / 2;
    Round(g, RectF(seg.X + 4 + Thumb.x * (half - 4), seg.Y + 4, half - 4, seg.Height - 8), (seg.Height - 8) / 2, Cream);
    Text(g, L"Keyboard", RectF(seg.X, seg.Y, half, seg.Height), 15, RealNotes ? Cream : Navy, StringAlignmentCenter);
    Text(g, L"Piano (C4)", RectF(seg.X + half, seg.Y, half, seg.Height), 15, RealNotes ? Navy : Cream, StringAlignmentCenter);
    Round(g, RectF(24, 624 + y, 512, 6), 3, Soft);
    float pw = std::clamp(Progress.x, 0.0f, 1.0f) * 512;
    if (pw > 6) Round(g, RectF(24, 624 + y, pw, 6), 3, Coral);

    DrawOverlay(g);
    if (Toast > 0) {
        RectF t(130, -40 + 48 * std::min(Elastic((3 - Toast) * 1.6f), Toast * 4), 300, 34);
        Round(g, t, 17, Cream);
        Text(g, ToastText, t, 15, Navy, StringAlignmentCenter);
    }
    for (const Particle& p : Particles) {
        BYTE a = (BYTE)(255 * std::clamp(p.life, 0.0f, 1.0f));
        SolidBrush b(p.tone ? Color(a, 244, 237, 224) : Color(a, 255, 92, 77));
        if (p.tone == 2) { Text(g, L"\u266a", RectF(p.x - 20 + sinf(p.life * 9) * 8, p.y - 20, 40, 40), 28, Color(a, 255, 92, 77), StringAlignmentCenter); continue; }
        float r = 1 + 2.5f * std::min(p.life, 1.0f);
        g.FillEllipse(&b, p.x - r, p.y - r, r * 2, r * 2);
    }
}

static RECT WorkArea(HWND hwnd) {
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}

static bool Dirty = true;
static RECT DockArea{};   // monitor de onde a janela saiu
static bool Moving(const Spring& s) { return fabsf(s.v) > 0.01f || fabsf(s.to - s.x) > 0.002f; }

static void HideToSide(HWND hwnd) {
    RECT r; GetWindowRect(hwnd, &r);
    Home = { r.left, r.top };
    DockArea = WorkArea(hwnd);
    Dockstate = 1; Dock.to = 1;
}

static void BringBack(HWND hwnd) {
    ShowWindow(hTab, SW_HIDE);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    Dockstate = 3; Dock.to = 0; Dirty = true;
    LastTouch = NowMs(); Combo = 0;
}

// Estados: 0 visível, 1 saindo, 2 escondida, 3 voltando.
static void Docking(HWND hwnd, float dt) {
    if (Dockstate == 0) return;
    RECT work = DockArea, r; GetWindowRect(hwnd, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    if (Dockstate == 2) {
        TabIn.step(dt); Pull.step(dt);
        int tw = (int)(30 * Scale), th = (int)(96 * Scale);
        int stretch = std::max(0, (int)Pull.x);   // a aba estica enquanto é puxada
        SetWindowPos(hTab, HWND_TOPMOST, work.right - (int)(tw * TabIn.x) - stretch, Home.y + (int)(200 * Scale), tw + stretch, th, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowRgn(hTab, CreateRoundRectRgn(0, 0, tw + stretch + (int)(30 * Scale), th, (int)(28 * Scale), (int)(28 * Scale)), TRUE);
        InvalidateRect(hTab, NULL, FALSE);
        return;
    }
    Dock.step(dt);
    int x = Home.x + (int)((work.right - Home.x) * Dock.x);
    SetWindowPos(hwnd, NULL, x, Home.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowRgn(hwnd, CreateRectRgn(0, 0, std::max(0, std::min(w, (int)work.right - x)), h), TRUE); // não vaza para outro monitor
    if (Dockstate == 1 && Dock.x > 0.99f) {
        ShowWindow(hwnd, SW_HIDE);
        SetWindowRgn(hwnd, NULL, FALSE);
        SetWindowPos(hwnd, NULL, Home.x, Home.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        Dockstate = 2; TabIn = { 0, 0, 1, 260, 15 }; Pull = { 0, 0, 0, 320, 18 };
    } else if (Dockstate == 3 && !Moving(Dock)) {
        Dock.x = 0; Dockstate = 0;
        SetWindowRgn(hwnd, NULL, TRUE);
        SetWindowPos(hwnd, NULL, Home.x, Home.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
}

LRESULT CALLBACK TabProc(HWND tab, UINT msg, WPARAM wParam, LPARAM lParam) {
    static bool drag = false;
    static POINT start;
    switch (msg) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN: drag = true; GetCursorPos(&start); SetCapture(tab); break;
    case WM_MOUSEMOVE:
        if (drag) {
            POINT p; GetCursorPos(&p);
            Pull.x = Pull.to = std::clamp((float)(start.x - p.x), 0.0f, 110 * Scale);
        }
        break;
    case WM_LBUTTONUP:
        if (!drag) break;
        drag = false; ReleaseCapture();
        Pull.to = 0;
        if (Pull.x > 45 * Scale) BringBack(GetWindow(tab, GW_OWNER)); // só volta se puxar
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(tab, &ps);
        { Graphics g(dc); g.SetSmoothingMode(SmoothingModeAntiAlias); g.Clear(Coral);
          Pen pen(Cream, 3 * Scale);
          PointF a[3] = { { 18 * Scale, 38 * Scale }, { 10 * Scale, 48 * Scale }, { 18 * Scale, 58 * Scale } };
          g.DrawLines(&pen, a, 3); }
        EndPaint(tab, &ps);
    } break;
    default: return DefWindowProcW(tab, msg, wParam, lParam);
    }
    return 0;
}

static void Frame(HWND hwnd) {
    static double last = NowMs(), born = last;
    double now = NowMs();
    static double period = 0;
    if (period == 0) {
        HDC dc = GetDC(NULL);
        period = 1000.0 / std::clamp(GetDeviceCaps(dc, VREFRESH), 60, 144);
        ReleaseDC(NULL, dc);
    }
    if (now - last < period - 0.7) return;
    float dt = (float)std::min((now - last) / 1000.0, 0.033);
    last = now;

    // Auto Hide: tocando há um tempo e sem mexer na janela.
    if (AutoHide && isPlaying && Dockstate == 0 && Page == 0 && !IsIconic(hwnd) && Combo >= 5
        && now - LastHit < 2500 && now - LastTouch > 6000) HideToSide(hwnd);
    Docking(hwnd, dt);

    Intro = (float)std::min((now - born) / 1400.0, 1.6);
    Modal.step(dt); PageT += dt;
    if (Modal.to == 0 && Modal.x < 0.02f) { Page = 0; Modal.x = Modal.v = 0; Dirty |= IsWindowVisible(hEditSheet) == FALSE; }
    if (ShowLog && Intro > 1.0f && Page == 0) {
        ShowLog = false; Page = 4; PageT = 0; Modal.to = 1;
        RippleX = 280; RippleY = 322; LastTouch = now;
    }
    bool edit = Intro > 0.9f && Page == 0;
    ShowWindow(hEditName, Page == 3 && Modal.to > 0 && PageT > 0.8f ? SW_SHOWNA : SW_HIDE);
    Energy = std::max(0.0f, Energy - dt * .45f);
    Phase += dt * 5 * Energy;
    Tide.to = Energy > 0 ? std::min(Combo, 50) * 1.3f : 0; Tide.step(dt);
    ShowWindow(hEditSheet, edit ? SW_SHOWNA : SW_HIDE);

    Progress.to = DisplayMusic.empty() ? 0 : (float)CurrentPos / DisplayMusic.size();
    Thumb.to = RealNotes ? 1.0f : 0.0f;
    Knob.to = AutoHide ? 1.0f : 0.0f;
    Slide.step(dt); Progress.step(dt); Thumb.step(dt); Knob.step(dt);
    for (Btn& b : Buttons) b.s.step(dt);
    Ripple = std::min(1.0f, Ripple + dt * 1.8f);
    Glow *= powf(0.02f, dt);
    for (Particle& p : Particles) { p.x += p.vx * dt; p.y += p.vy * dt; p.vy += 260 * dt; p.life -= dt * 1.8f; }
    Particles.erase(std::remove_if(Particles.begin(), Particles.end(), [](const Particle& p) { return p.life <= 0; }), Particles.end());
    Toast = std::max(0.0f, Toast - dt);

    bool active = Energy > 0 || Moving(Tide) || Intro < 1.6f || !Particles.empty() || Ripple < 1 || Glow > 0.01f || Toast > 0 || (Page && PageT < 1.6f)
        || Moving(Slide) || Moving(Progress) || Moving(Thumb) || Moving(Knob) || Moving(Modal);
    for (const Btn& b : Buttons) active |= Moving(b.s);
    active |= !isPlaying && !DisplayMusic.empty() && now - LastTouch < 8100;
    Animating = active || Dockstate == 1 || Dockstate == 3 || (Dockstate == 2 && (Moving(TabIn) || Moving(Pull)));
    static bool was = true;
    if (Dockstate != 2 && !IsIconic(hwnd) && (active || was || Dirty)) { InvalidateRect(hwnd, NULL, FALSE); Dirty = false; }
    was = active;
}

static bool Usable(int id) {
    int open = Modal.to > 0 ? Page : 0, song = SongPage * 5;
    if (id == CLOSE) return open != 0;
    if (id == AUTOHIDE || id == RESETKEYS || (id >= FEEL0 && id <= FEEL2)) return open == 1;
    if (id == ADDKEY) return open == 1 && HotKeys.size() < 6;
    if (id >= KEY0 && id < ROW0) return open == 1 && HotKeys.size() > 1 && id - KEY0 < (int)HotKeys.size();
    if (id == LINK) return open == 2;
    if (id == SAVESONG) return open == 3;
    if (id == PREV) return open == 3 && SongPage > 0;
    if (id == NEXT) return open == 3 && song + 5 < (int)Songs.size();
    if (id >= ROW0) return open == 3 && song + (id - ROW0) % 5 < (int)Songs.size();
    if (id == SAMPLE && !DisplayMusic.empty()) return false;
    return open == 0 && Page == 0;
}
static int Hit(PointF m) {
    for (int i = 0; i < COUNT; i++) if (Usable(i) && Buttons[i].r.Contains(m)) return i;
    return -1;
}

static const wchar_t* LibKey = L"Software\\KeyTide\\Library";
static void LoadSongs() {
    Songs.clear();
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, LibKey, 0, KEY_READ, &key)) return;
    for (DWORD i = 0;; i++) {
        wchar_t name[256]; DWORD len = 256, bytes = 0;
        if (RegEnumValueW(key, i, name, &len, NULL, NULL, NULL, &bytes)) break;
        std::wstring text(bytes / sizeof(wchar_t) + 1, L'\0');
        DWORD n = (DWORD)(text.size() * sizeof(wchar_t));
        if (!RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, &text[0], &n)) Songs.push_back({ name, text.c_str() });
    }
    RegCloseKey(key);
}
static void UseSheet(const std::wstring& text) {
    SetWindowTextW(hEditSheet, Clean(text).c_str());
    CurrentPos = 0; History.clear(); ReadSheet();
}
static void SaveSong() {
    ReadSheet();
    if (DisplayMusic.empty()) { ToastText = L"Paste a sheet first"; Toast = 3; return; }
    wchar_t name[80] = L"";
    GetWindowTextW(hEditName, name, 80);
    std::wstring title = *name ? name : L"Song " + std::to_wstring(Songs.size() + 1);
    bool ok = !RegSetKeyValueW(HKEY_CURRENT_USER, LibKey, title.c_str(), REG_SZ, DisplayMusic.c_str(), (DWORD)((DisplayMusic.size() + 1) * sizeof(wchar_t)));
    ToastText = ok ? L"Saved to your library" : L"Could not save"; Toast = 3;
    SetWindowTextW(hEditName, L"");
    LoadSongs();
}

static void Click(int id) {
    if (id == SAMPLE && DisplayMusic.empty()) {   // Ode à Alegria (domínio público)
        SetWindowTextW(hEditSheet, L"u u i o o i u y t t y u u y y\r\nu u i o o i u y t t y u y t t");
        CurrentPos = 0;
    }
    if (id == SETTINGS || id == HELP || id == LIBRARY) { Page = id == SETTINGS ? 1 : id == HELP ? 2 : 3; PageT = 0; Modal.to = 1; SongPage = 0; Confirm = -1; }
    if (id == CLOSE) {
        if (Page == 4)   // só marca como lido quando a pessoa fecha
            RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\KeyTide", L"SeenVersion", REG_SZ, Version, (DWORD)((wcslen(Version) + 1) * sizeof(wchar_t)));
        Modal.to = 0; Capturing = false;
    }
    if (id >= FEEL0 && id <= FEEL2) Feel = id - FEEL0;
    if (id == BACK) GoBack();
    if (id == RESTART) { CurrentPos = 0; History.clear(); Slide.x = -60; }
    if (id == SAVESONG) SaveSong();
    if (id == PREV || id == NEXT) { SongPage += id == NEXT ? 1 : -1; PageT = .4f; Confirm = -1; }
    if (id == ADDKEY) Capturing = !Capturing;
    if (id == RESETKEYS) { ResetKeys(); Capturing = false; }
    if (id >= KEY0 && id < ROW0) HotKeys.erase(HotKeys.begin() + (id - KEY0));
    if (id >= ROW0 && id < DEL0) { UseSheet(Songs[SongPage * 5 + id - ROW0].second); Modal.to = 0; }
    if (id >= DEL0) {
        int row = id - DEL0;
        if (Confirm != row) Confirm = row;   // pede um segundo clique
        else { RegDeleteKeyValueW(HKEY_CURRENT_USER, LibKey, Songs[SongPage * 5 + row].first.c_str()); LoadSongs(); Confirm = -1; SongPage = 0; }
    }
    if (id == LINK) ShellExecuteW(NULL, L"open", L"https://vp-sheets.arijan.dev", NULL, NULL, SW_SHOWNORMAL);
    if (id == AUTOHIDE) AutoHide = !AutoHide;
    if (id == NOTATION) RealNotes = !RealNotes;
    if (id == PLAY) {
        isPlaying = !isPlaying;
        ReadSheet();
        History.clear();
        if (!isPlaying) { ReleaseAllNotes(); CurrentPos = 0; isKeyDown = false; CurrentPressedPreview.clear(); }
    }
}

static const wchar_t* RegKey = L"Software\\KeyTide";
static void Save() {
    ReadSheet();
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Feel", REG_DWORD, &Feel, sizeof(Feel));
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Keys", REG_BINARY, HotKeys.data(), (DWORD)(HotKeys.size() * sizeof(WORD)));
    DWORD st[4] = { (DWORD)Best, AutoHide, RealNotes, (DWORD)Total };
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"State2", REG_BINARY, st, sizeof(st));
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", REG_SZ, DisplayMusic.c_str(), (DWORD)((DisplayMusic.size() + 1) * sizeof(wchar_t)));
}
static void Load() {
    WORD keys[6]; DWORD bytes = sizeof(keys);
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Keys", RRF_RT_REG_BINARY, NULL, keys, &bytes) && bytes >= sizeof(WORD))
        HotKeys.assign(keys, keys + bytes / sizeof(WORD));
    else ResetKeys();
    LoadSongs();
    wchar_t seen[16] = L""; DWORD seenSize = sizeof(seen);
    RegGetValueW(HKEY_CURRENT_USER, RegKey, L"SeenVersion", RRF_RT_REG_SZ, NULL, seen, &seenSize);
    ShowLog = wcscmp(seen, Version) != 0;
    DWORD feel = 1, size = sizeof(feel);
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Feel", RRF_RT_REG_DWORD, NULL, &feel, &size)) Feel = std::min<DWORD>(feel, 2);
    DWORD st[4] = { 0, 0, 1, 0 }, n = sizeof(st);
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"State2", RRF_RT_REG_BINARY, NULL, st, &n)) { Best = st[0]; AutoHide = st[1]; Total = st[3]; RealNotes = st[2]; }
    n = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", RRF_RT_REG_SZ, NULL, NULL, &n) || !n) return;
    std::wstring t(n / sizeof(wchar_t), L'\0');
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", RRF_RT_REG_SZ, NULL, &t[0], &n)) SetWindowTextW(hEditSheet, Clean(t).c_str());
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static HBRUSH paper = CreateSolidBrush(RGB(244, 237, 224));
    PointF m((short)LOWORD(lParam) / Scale, (short)HIWORD(lParam) / Scale);
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP || msg == WM_COMMAND) Dirty = true;
    switch (msg) {
    case WM_CREATE: {
        hEditSheet = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, (int)(38 * Scale), (int)(152 * Scale), (int)(488 * Scale), (int)(166 * Scale), hwnd, (HMENU)ID_EDIT_SHEET, NULL, NULL);
        SetWindowSubclass(hEditSheet, EditProc, 0, 0);
        HFONT font = CreateFontW(-(int)(19 * Scale), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        SendMessageW(hEditSheet, WM_SETFONT, (WPARAM)font, TRUE);
        SetTimer(hwnd, ID_TIMER_CHECK, 10, NULL);
        SendMessageW(hEditSheet, EM_SETLIMITTEXT, 200000, 0);
        hEditName = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, (int)(40 * Scale), (int)(108 * Scale), (int)(350 * Scale), (int)(24 * Scale), hwnd, NULL, NULL, NULL);
        SendMessageW(hEditName, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(hEditName, EM_SETLIMITTEXT, 60, 0);
        Load();
    } break;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wParam, RGB(244, 237, 224));
        SetTextColor((HDC)wParam, RGB(20, 33, 61));
        return (LRESULT)paper;
    case WM_ERASEBKGND: return 1;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (Capturing) {
            if (wParam == VK_ESCAPE) Capturing = false;
            else if (!Allowed(wParam)) { ToastText = L"That key can't be a shortcut"; Toast = 3; }
            else { if (std::find(HotKeys.begin(), HotKeys.end(), (WORD)wParam) == HotKeys.end()) HotKeys.push_back((WORD)wParam); Capturing = false; }
            Dirty = true; return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_NCMOUSEMOVE: LastTouch = NowMs(); return DefWindowProcW(hwnd, msg, wParam, lParam);
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        static HDC mem = NULL;
        int w = (int)(560 * Scale), h = (int)(644 * Scale);
        if (!mem) { // buffer criado uma única vez: é o que tira o engasgo
            mem = CreateCompatibleDC(dc);
            SelectObject(mem, CreateCompatibleBitmap(dc, w, h));
        }
        { Graphics g(mem); g.ScaleTransform(Scale, Scale); Draw(g); }
        BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
    } break;
    case WM_TIMER: Tick(); Frame(hwnd); break;
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE) { ReadSheet(); LastTouch = NowMs(); }
        break;
    case WM_MOUSEMOVE: {
        static LPARAM lastPos = -1;
        if (lParam != lastPos) { lastPos = lParam; LastTouch = NowMs(); }
        int over = Hit(m);
        if (Pressed < 0)
            for (int i = 0; i < COUNT; i++) Buttons[i].s.to = i == over ? 1.05f : 1.0f;
        if (over >= 0) SetCursor(LoadCursor(NULL, IDC_HAND));
    } break;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd); // tira o cursor da partitura
        LastTouch = NowMs();
        Pressed = Hit(m);
        if (Page == 0 && m.Y > 612 && !DisplayMusic.empty()) {   // clicar na barra muda o trecho
            CurrentPos = (size_t)(std::clamp((m.X - 24) / 512, 0.0f, 1.0f) * (DisplayMusic.size() - 1));
            size_t open = DisplayMusic.rfind(L'[', CurrentPos), close = DisplayMusic.rfind(L']', CurrentPos);
            if (open != std::wstring::npos && (close == std::wstring::npos || close < open)) CurrentPos = open;
            History.clear(); Dirty = true;
        }
        if (Pressed >= 0) {
            SetCapture(hwnd);
            Buttons[Pressed].s.to = 0.9f;
            Clicked = Pressed; Ripple = 0; RippleX = m.X; RippleY = m.Y;
        }
        break;
    case WM_LBUTTONUP: {
        if (Pressed < 0) break;
        int id = Pressed; Pressed = -1; ReleaseCapture();
        Buttons[id].s.to = 1; Buttons[id].s.v = 2.5f;
        if (Hit(m) == id) Click(id);
    } break;
    case WM_DESTROY:
        Save();
        KillTimer(hwnd, ID_TIMER_CHECK);
        ReleaseAllNotes();
        PostQuitMessage(0);
        break;
    default: return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE h, HINSTANCE, PWSTR, int n) {
    SetProcessDPIAware();
    SetupButtons();
    HDC screen = GetDC(NULL);
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    Scale = std::min(GetDeviceCaps(screen, LOGPIXELSX) / 96.0f, (work.bottom - work.top - 50) / 644.0f);
    ReleaseDC(NULL, screen);
    GdiplusStartupInput gsi; ULONG_PTR token;
    GdiplusStartup(&token, &gsi, NULL);
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = h;
    wc.lpszClassName = L"KeyTideClass";
    wc.hIcon = LoadIconW(h, MAKEINTRESOURCEW(1));   // assets/keytide.ico (app.rc)
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = { 0, 0, (LONG)(560 * Scale), (LONG)(644 * Scale) };
    AdjustWindowRect(&r, style, FALSE);
    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST, L"KeyTideClass", L"KeyTide - Piano Autoplayer", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, h, NULL);
    ShowWindow(hwnd, n);
    WNDCLASSW tc = {0};
    tc.lpfnWndProc = TabProc;
    tc.hInstance = h;
    tc.lpszClassName = L"KeyTideTab";
    tc.hCursor = LoadCursor(NULL, IDC_SIZEWE);
    RegisterClassW(&tc);
    hTab = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"KeyTideTab", L"", WS_POPUP, 0, 0, 30, 96, hwnd, NULL, h, NULL);
    timeBeginPeriod(1);
    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        else {
            MsgWaitForMultipleObjects(0, NULL, FALSE, (isPlaying || Animating) ? 1 : 8, QS_ALLINPUT);
        }
        Tick();
        Frame(hwnd);
    }
    timeEndPeriod(1);
    GdiplusShutdown(token);
    return 0;
}
