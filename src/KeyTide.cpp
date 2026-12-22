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

static std::map<wchar_t, WORD> customKeyMap = {
    {L'-', VK_OEM_MINUS}, {L'=', VK_OEM_PLUS},
    {L'[', VK_OEM_4}, {L']', VK_OEM_6}
};

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN && (GetKeyState(VK_CONTROL) & 0x8000) && wParam == 'A') {
        SendMessageW(hwnd, EM_SETSEL, 0, -1);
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

static void PressNextNote() {
    int len = GetWindowTextLengthW(hEditSheet);
    DisplayMusic.assign(len, L'\0');
    GetWindowTextW(hEditSheet, &DisplayMusic[0], len + 1);

    std::wstring keys = GetNextKeys(DisplayMusic);
    if (keys.empty()) return;

    // De vez em quando dois dedos do acorde chegam em ordem trocada.
    if (keys.size() > 1 && Human(0, 1, -3, 3) > 1.2) {
        std::uniform_int_distribution<size_t> pick(0, keys.size() - 2);
        size_t i = pick(Gen);
        std::swap(keys[i], keys[i + 1]);
    }

    Pace = std::clamp(0.85 * Pace + 0.15 + Human(0, 0.06, -0.15, 0.15), 0.75, 1.3);

    double t = std::max(NowMs() + Human(7, 4, 0, 18), BusyUntil);

    for (wchar_t ch : keys) {
        if (iswspace(ch)) continue;
        auto [vk, shift] = CharToVkShift(ch);
        if (vk == 0) continue;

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

        t += Human(13, 6, 3, 30) * Pace; // dedos do acorde não caem juntos
    }

    BusyUntil = t;
    CurrentPressedPreview = keys;
    UpdateUI();
}

static bool IsAnyHotKeyDown() {
    // Descobre a tecla certa no layout atual (no ABNT2, [ e ] mudam de código).
    for (wchar_t ch : { L'-', L'=', L'[', L']' }) {
        SHORT vk = VkKeyScanW(ch);
        if (vk != -1 && (GetAsyncKeyState(vk & 0xFF) & 0x8000)) return true;
    }
    return false;
}

static void Tick() {
    if (!isPlaying) return;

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
enum { PLAY, NOTATION, SAMPLE, SETTINGS, HELP, AUTOHIDE, CLOSE, LINK, COUNT };
static Btn Buttons[COUNT] = {
    { RectF(24, 560, 160, 46) }, { RectF(316, 560, 220, 46) }, { RectF(396, 110, 140, 28) },
    { RectF(396, 24, 140, 34) }, { RectF(396, 66, 140, 34) },
    { RectF(422, 143, 84, 40) }, { RectF(200, 570, 160, 44) }, { RectF(300, 204, 220, 30) } };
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
static void DrawOverlay(Graphics& g) {
    float m = std::clamp(Modal.x, 0.0f, 1.0f);
    if (m < 0.01f) return;
    SolidBrush veil(Color((BYTE)(255 * m), 20, 33, 61));
    g.FillRectangle(&veil, 0, 0, 560, 644);
    float drop = (1 - Modal.x) * 700;
    auto in = [&](int order) { return (1 - Elastic(PageT * 1.3f - order * 0.11f)) * 600; };
    Text(g, Page == 1 ? L"Settings" : L"How to Play?", RectF(22, 26 - in(0) * .3f + drop, 510, 46), 32, Cream);
    if (Page == 1) {
        Card(g, 110 + drop, 108, -in(1), L"Auto Hide", L"While you play without touching the window, it slides to the side. Pull the coral arrow to bring it back.");
        RectF t = Scaled(Buttons[AUTOHIDE], drop);
        t.X += in(2);
        Round(g, t, t.Height / 2, AutoHide ? Coral : Muted);
        Round(g, RectF(t.X + 4 + Knob.x * (t.Width - t.Height), t.Y + 4, t.Height - 8, t.Height - 8), (t.Height - 8) / 2, Cream);
    } else {
        Card(g, 86 + drop, 100, -in(1), L"Made for Roblox", L"This app was originally designed to play piano on Roblox. Roblox uses the same structure as virtual pianos, so it also works on websites and other games with the same QWERTY piano mechanic.");
        Card(g, 196 + drop, 76, in(2), L"Find sheets", L"Copy a song there and paste it into the Sheet box.");
        RectF link = Scaled(Buttons[LINK], drop);
        link.X += in(2);
        Round(g, link, link.Height / 2, Coral);
        Text(g, L"vp-sheets.arijan.dev \u2197", link, 15, Cream, StringAlignmentCenter);
        Card(g, 282 + drop, 146, -in(3), L"How it works", L"Click Play, then click on your game. Each press of  -  =  [  or  ]  makes the program type the next note or chord of your sheet. Hold to sustain, release to lift. Keys inside [brackets] are played together, with tiny human timing variations.");
        Card(g, 438 + drop, 112, in(4), L"You keep the rhythm", L"It does not play the song by itself. It types the right keys for you, but the song only sounds perfect if you press - = [ ] in time with the music.");
    }
    DrawButton(g, CLOSE, L"Done", Coral, Cream, in(5) + drop);
}

static void Draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Navy);
    LinearGradientBrush glow(PointF(0, 0), PointF(0, 260), Color(255, 30, 46, 82), Navy);
    g.FillRectangle(&glow, 0, 0, 560, 259);

    float y = Enter(0);
    Text(g, L"KeyTide", RectF(20, 24 - y, 160, 46), 32, Cream);
    Text(g, L"Piano Autoplayer", RectF(160, 31 - y, 220, 34), 18, Coral);
    Text(g, L"Hold  - = [  or  ]  to play. Release to lift.", RectF(22, 74 - y, 510, 22), 14, Muted);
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
    bool edit = Intro > 0.9f && Page == 0;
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

    bool active = Intro < 1.6f || !Particles.empty() || Ripple < 1 || Glow > 0.01f || Toast > 0 || (Page && PageT < 1.6f)
        || Moving(Slide) || Moving(Progress) || Moving(Thumb) || Moving(Knob) || Moving(Modal);
    for (const Btn& b : Buttons) active |= Moving(b.s);
    active |= !isPlaying && !DisplayMusic.empty() && now - LastTouch < 8100;
    Animating = active || Dockstate == 1 || Dockstate == 3 || (Dockstate == 2 && (Moving(TabIn) || Moving(Pull)));
    static bool was = true;
    if (Dockstate != 2 && !IsIconic(hwnd) && (active || was || Dirty)) { InvalidateRect(hwnd, NULL, FALSE); Dirty = false; }
    was = active;
}

static bool Usable(int id) {
    int open = Modal.to > 0 ? Page : 0;
    if (id == CLOSE) return open != 0;
    if (id == AUTOHIDE) return open == 1;
    if (id == LINK) return open == 2;
    if (id == SAMPLE && !DisplayMusic.empty()) return false;
    return open == 0 && Page == 0;
}
static int Hit(PointF m) {
    for (int i = 0; i < COUNT; i++) if (Usable(i) && Buttons[i].r.Contains(m)) return i;
    return -1;
}

static void Click(int id) {
    if (id == SAMPLE && DisplayMusic.empty()) {   // Ode à Alegria (domínio público)
        SetWindowTextW(hEditSheet, L"u u i o o i u y t t y u u y y\r\nu u i o o i u y t t y u y t t");
        CurrentPos = 0;
    }
    if (id == SETTINGS || id == HELP) { Page = id == SETTINGS ? 1 : 2; PageT = 0; Modal.to = 1; }
    if (id == CLOSE) Modal.to = 0;
    if (id == LINK) ShellExecuteW(NULL, L"open", L"https://vp-sheets.arijan.dev", NULL, NULL, SW_SHOWNORMAL);
    if (id == AUTOHIDE) AutoHide = !AutoHide;
    if (id == NOTATION) RealNotes = !RealNotes;
    if (id == PLAY) {
        isPlaying = !isPlaying;
        ReadSheet();
        if (!isPlaying) { ReleaseAllNotes(); CurrentPos = 0; isKeyDown = false; CurrentPressedPreview.clear(); }
    }
}

static const wchar_t* RegKey = L"Software\\KeyTide";
static void Save() {
    ReadSheet();
    DWORD st[4] = { (DWORD)Best, AutoHide, RealNotes, (DWORD)Total };
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"State2", REG_BINARY, st, sizeof(st));
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", REG_SZ, DisplayMusic.c_str(), (DWORD)((DisplayMusic.size() + 1) * sizeof(wchar_t)));
}
static void Load() {
    DWORD st[4] = { 0, 0, 1, 0 }, n = sizeof(st);
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"State2", RRF_RT_REG_BINARY, NULL, st, &n)) { Best = st[0]; AutoHide = st[1]; Total = st[3]; RealNotes = st[2]; }
    n = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", RRF_RT_REG_SZ, NULL, NULL, &n) || !n) return;
    std::wstring t(n / sizeof(wchar_t), L'\0');
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", RRF_RT_REG_SZ, NULL, &t[0], &n)) SetWindowTextW(hEditSheet, t.c_str());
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
        Load();
    } break;
    case WM_CTLCOLOREDIT:
        SetBkColor((HDC)wParam, RGB(244, 237, 224));
        SetTextColor((HDC)wParam, RGB(20, 33, 61));
        return (LRESULT)paper;
    case WM_ERASEBKGND: return 1;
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
