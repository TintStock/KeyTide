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
#include <commdlg.h>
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
static unsigned TextVersion = 0;
static double LastHit = 0;
static float Toast = 0, Scale = 1;   // Scale = DPI da tela (texto nítido)
static float Intro = 0, Ripple = 1, RippleX = 0, RippleY = 0, Glow = 0;

static std::vector<WORD> HotKeys;                  // atalhos para tocar (configuráveis)
static std::vector<std::pair<std::wstring, std::wstring>> Songs;   // biblioteca: nome, partitura
static std::vector<size_t> History;                // para voltar trechos
static bool Capturing = false;
static int SongPage = 0, Confirm = -1;
static HWND hEditName = nullptr;
static HWND hEditSearch = nullptr;
static std::vector<int> View;                  // músicas visíveis (busca + favoritas)
static std::set<std::wstring> Favs;
static std::wstring CurrentSong;               // nome da música aberta da biblioteca
static bool FavOnly = false;
static Spring SearchOpen{ 0, 0, 0, 240, 20 };   // 0 = só a lupa, 1 = campo aberto
static float RowsT = 0;                        // relógio da entrada das linhas
static Spring RowShift[5];                     // linhas deslizam ao mudar de lugar
static Spring Tide{ 0, 0, 0, 60, 7 };
static float Energy = 0, Phase = 0;
static float Fly = 1;                          // nota voando da fila para o palco
static Spring Glide{ 24, 0, 24, 300, 22 };     // marcador que desliza no menu de baixo
static double FrameLast = 0, FramePeriod = 1000.0 / 60;

static const wchar_t* Invalid = L"\":.,^~-=";
static std::wstring Clean(const std::wstring& in, int* removed = nullptr) {
    std::wstring out;
    for (wchar_t c : in) {
        if (c == L'\r') continue;
        if (c == L'\n') out += L"\r\n";
        else if (wcschr(Invalid, c)) { if (removed) ++*removed; }
        else if (c == L']') {   // "[]" não é acorde: remove os dois (vale para "[ ]" e "[[]]")
            size_t p = out.find_last_not_of(L" \t\r\n/");
            if (p != std::wstring::npos && out[p] == L'[') { out.erase(p, 1); if (removed) *removed += 2; }
            else out += c;
        }
        else out += c;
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
    if (msg == WM_CHAR && wParam == L']') {   // digitando: "[" seguido de "]" some
        std::wstring now(GetWindowTextLengthW(hwnd) + 1, L'\0');
        now.resize(GetWindowTextW(hwnd, &now[0], (int)now.size()));
        DWORD from = 0, to = 0;
        SendMessageW(hwnd, EM_GETSEL, (WPARAM)&from, (LPARAM)&to);
        size_t p = from ? now.find_last_not_of(L" \t\r\n/", from - 1) : std::wstring::npos;
        if (p != std::wstring::npos && now[p] == L'[') {
            const std::wstring between = now.substr(p + 1, from - p - 1);
            SendMessageW(hwnd, EM_SETSEL, p, to);
            SendMessageW(hwnd, EM_REPLACESEL, TRUE, (LPARAM)between.c_str());
            ToastText = L"Empty brackets [] removed"; Toast = 3;
            return 0;
        }
    }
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

// Reação humana tem "cauda": quase sempre rápida, de vez em quando bem mais lenta.
static double Skewed(double mean, double dev, double tail, double lo, double hi) {
    std::exponential_distribution<> late(1.0 / tail);
    return std::clamp(Human(mean - tail, dev, lo, hi) + late(Gen), lo, hi);
}
static bool Chance(double p) { return std::bernoulli_distribution(p)(Gen); }

// Para tudo na hora (botão Stop ou fechar a janela).
static void ReleaseAllNotes() {
    Queue.clear();
    for (WORD vk : KeysDown) SendKey(vk, true);
    KeysDown.clear();
    CurrentNotes.clear();
    BusyUntil = 0;
}

// Você soltou o atalho: a mão levanta junta, com pequenas diferenças entre os dedos.
static void ReleaseCurrentNotes() {
    if (CurrentNotes.empty()) return;
    double now = NowMs(), held = now - CurrentNotes.front().downAt;
    // Toque curto sai seco; nota longa sai com mais calma.
    double style = held < 150 ? 0.7 : held > 800 ? 1.3 : 1.0;
    double lift = now + Skewed(34, 9, 9, 10, 85) * style * Pace;
    for (const Note& n : CurrentNotes) {
        double t = lift + Human(0, 6, -12, 14);
        if (CurrentNotes.size() > 1 && Chance(0.08)) t += Human(24, 8, 10, 45);   // um dedo "esquece"
        t = std::max({ t, now + 6, n.downAt + Human(65, 15, 40, 100) });          // toque rápido ainda soa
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
            const std::wstring group = text.substr(start, end - start);
            if (group.find_first_not_of(L" \t\r\n/^[") == std::wstring::npos) continue;   // vazio: não gasta um toque
            return group;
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
    Fly = 0;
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
        for (int i = 0; i < 40; i++) Burst(60 + 11.0f * i, 170);
    }
    if (DisplayMusic.find_first_not_of(L" \r\n\t/^", CurrentPos) == std::wstring::npos) {
        ToastText = L"Song complete. Nicely played!";
        Toast = 3;   // fim da música: confete
        std::uniform_real_distribution<float> px(20, 540), vx(-60, 60), vy(-420, -160);
        for (int i = 0; i < 90; i++) Particles.push_back({ px(Gen), 650, vx(Gen), vy(Gen), 1.6f, i % 2 });
    }
    for (size_t i = 0; i < CurrentPressedPreview.size(); i++) Burst(50 + 46.0f * i, 180);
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
    History.push_back(CurrentPos);
    std::wstring keys = GetNextKeys(DisplayMusic);
    if (keys.empty()) return;

    const std::wstring shown = keys;
    keys.erase(std::remove_if(keys.begin(), keys.end(), [](wchar_t c) { return iswspace(c) != 0; }), keys.end());
    std::stable_sort(keys.begin(), keys.end(), [](wchar_t a, wchar_t b) { return Pitch(a) < Pitch(b); });

    static double lastPress = 0, lastCenter = 36, played = 0, tired = 0;
    static bool leftLeads = true;                 // qual mão costuma chegar antes
    double now = NowMs(), since = now - lastPress;
    if (since > 8000) played = 0;                 // parou um tempo: precisa aquecer de novo
    tired = std::max(0.0, tired - since / 400.0); // descansar recupera
    tired = std::min(tired + 1, 300.0);
    const double warm = 1.0 + 0.3 * std::max(0.0, 1.0 - played++ / 10.0);
    const double effort = warm * (1.0 + tired / 2000.0);   // no máximo +15% de cansaço

    Pace = std::clamp(0.85 * Pace + 0.15 + Human(0, 0.06, -0.15, 0.15), 0.75, 1.3);

    // Acorde aberto é tocado com duas mãos: divide no maior vão entre as notas.
    size_t split = 0;
    if (keys.size() > 1 && Pitch(keys.back()) - Pitch(keys.front()) >= 14) {
        int widest = 0;
        for (size_t i = 1; i < keys.size(); i++) {
            int gap = Pitch(keys[i]) - Pitch(keys[i - 1]);
            if (gap > widest) { widest = gap; split = i; }
        }
    }
    const bool rolled = keys.size() > 2 && Chance(0.12);   // às vezes "rola" o acorde de propósito

    // A nota mais aguda (melodia) costuma soar um pouco antes das outras.
    if (!rolled && keys.size() > 1 && Chance(0.4))
        std::rotate(keys.begin() + split, keys.end() - 1, keys.end());
    else if (!rolled && keys.size() > 2 && Chance(0.1)) {   // um dedo chega fora de ordem
        std::uniform_int_distribution<size_t> pick(0, keys.size() - 2);
        size_t i = pick(Gen);
        std::swap(keys[i], keys[i + 1]);
    }
    if (Chance(0.08)) leftLeads = !leftLeads;
    size_t second = split;                        // onde começa a segunda mão
    if (split && !leftLeads) {
        second = keys.size() - split;
        std::rotate(keys.begin(), keys.begin() + split, keys.end());
    }

    // "Perceber": saltos grandes no teclado pedem mais tempo; trechos rápidos, menos.
    double center = 0;
    for (wchar_t c : keys) center += Pitch(c);
    center /= std::max<size_t>(1, keys.size());
    const double feel = Feel == 0 ? 0.35 : Feel == 1 ? 1.0 : 1.7;
    const double fast = std::clamp(since / 400.0, 0.4, 1.0);
    double react = (Skewed(12, 4, 5, 2, 40) + std::min(std::abs(center - lastCenter), 30.0) * 0.35) * fast * effort;
    react += std::min<size_t>(keys.size(), 6) * 1.2;   // acorde grande: preparar a mão
    if (since > 250 && Chance(0.035)) react += Human(28, 10, 10, 50);   // leve hesitação
    if (since > 2000) react += Human(20, 8, 5, 40);                     // "respira" antes de voltar
    lastPress = now; lastCenter = center;

    double t = std::max(now + react * feel, BusyUntil);
    bool first = true, shiftDown = false;
    auto liftShift = [&] {
        if (!shiftDown) return;
        t += Human(8, 3, 4, 14);
        Queue.insert({ t, { VK_SHIFT, true } });
        t += Human(4, 1, 2, 7);
        shiftDown = false;
    };

    for (size_t i = 0; i < keys.size(); i++) {
        const wchar_t ch = keys[i];
        auto [vk, shift] = CharToVkShift(ch);
        if (vk == 0) continue;

        if (!shift) liftShift();
        if (!first) {   // intervalo antes deste dedo
            double gap = second && i == second ? Human(9, 5, 0, 24)   // entre as mãos
                : rolled ? Human(24, 6, 12, 40)
                : Human(6, 3, 1, 16);                                 // dedos da mesma mão
            t += gap * feel * Pace * effort;
        }
        first = false;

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

        if (shift && !shiftDown) {   // segura o Shift para várias teclas pretas seguidas
            Queue.insert({ t, { VK_SHIFT, false } });
            t += Human(6, 2, 3, 10);
            shiftDown = true;
        }
        Queue.insert({ t, { vk, false } });
        CurrentNotes.push_back({ vk, t, ch });
    }
    liftShift();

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

// Regra 60-30-10: principal (fundo), secundária (cartões e texto) e acento.
struct Theme { const wchar_t* name; DWORD main, second, accent; };
static const int ThemeCount = 24;
static const Theme Themes[ThemeCount] = {
    { L"Tide", 0x14213D, 0xF4EDE0, 0xFF5C4D },
    { L"Forest", 0x1E3A2F, 0xF1EBDA, 0xD9822B },
    { L"Plum", 0x2D1E3E, 0xF3EAF5, 0xD94A8C },
    { L"Paper", 0xF3EFE6, 0x24344D, 0xC4472F },
    { L"Ocean", 0x0B3A53, 0xE6F4F1, 0xE8734A },
    { L"Midnight", 0x101024, 0xE8E8F5, 0x7C6CF0 },
    { L"Graphite", 0x25272B, 0xECECEC, 0xD9A300 },
    { L"Wine", 0x3D1424, 0xF6E6E1, 0xD1843F },
    { L"Coffee", 0x33241C, 0xF2E5D3, 0xC8743C },
    { L"Ember", 0x2A1810, 0xFBE9D7, 0xE4572E },
    { L"Aurora", 0x0F2A33, 0xE4F7EF, 0x2FA886 },
    { L"Synthwave", 0x1B1038, 0xF5E9FF, 0xE5399B },
    { L"Neon", 0x0D1117, 0xE6EDF3, 0x2EA043 },
    { L"Ruby", 0x4A0F1E, 0xFBEAEA, 0xD89B2B },
    { L"Royal", 0x172A6B, 0xEEF0FA, 0xC99A1E },
    { L"Slate", 0x2F3E4E, 0xEEF2F5, 0xE0685C },
    { L"Sakura", 0xFBEAEF, 0x4A2838, 0xC93F6E },
    { L"Mint", 0xE6F5EC, 0x1F3D33, 0xD1603D },
    { L"Sky", 0xE8F3FC, 0x1D3557, 0xD6455A },
    { L"Latte", 0xEFE2D0, 0x4B3426, 0xA8552F },
    { L"Lavender", 0xEEE9F8, 0x362B59, 0x8A52C7 },
    { L"Lemon", 0xFBF5D5, 0x3B3A2A, 0xB86B00 },
    { L"Peach", 0xFDEBDD, 0x45291F, 0xD4543A },
    { L"Snow", 0xF7F8FA, 0x1F2430, 0x2D6CDF } };
static int ThemeId = 0;
static float Blend = 1;                        // transição entre temas
static Color Navy, Cream, Coral, Soft, Muted, OldMain, OldSecond, OldAccent;
static Color Rgb(DWORD c) { return Color(255, (BYTE)(c >> 16), (BYTE)(c >> 8), (BYTE)c); }
static Color Mix(Color a, Color b, float t) {
    auto m = [t](int x, int y) { return (BYTE)(x + (y - x) * t); };
    return Color(255, m(a.GetR(), b.GetR()), m(a.GetG(), b.GetG()), m(a.GetB(), b.GetB()));
}
static Color Fade(Color c, int a) { return Color((BYTE)a, c.GetR(), c.GetG(), c.GetB()); }
static int ThemeVar = 0;
static const wchar_t* VarNames[4] = { L"Original", L"Inverted", L"Deep", L"Tinted" };
static Theme Look(int id) {   // cada tema em 4 variações, sempre 60-30-10
    Theme t = Themes[id];
    auto hex = [](Color c) { return (DWORD)(c.GetValue() & 0xFFFFFF); };
    if (ThemeVar == 1) std::swap(t.main, t.second);
    if (ThemeVar == 2) {
        Color m = Rgb(t.main);
        bool dark = m.GetR() * 3 + m.GetG() * 6 + m.GetB() < 1280;
        t.main = hex(Mix(m, dark ? Color(0, 0, 0) : Color(255, 255, 255), dark ? .45f : .6f));
    }
    if (ThemeVar == 3) t.main = hex(Mix(Rgb(t.main), Rgb(t.accent), .18f));
    return t;
}
static void Paint() {
    const Theme t = Look(ThemeId);
    Navy = Mix(OldMain, Rgb(t.main), Blend);
    Cream = Mix(OldSecond, Rgb(t.second), Blend);
    Coral = Mix(OldAccent, Rgb(t.accent), Blend);
    Soft = Mix(Navy, Cream, .09f);
    Muted = Mix(Cream, Navy, .35f);
}
static void SetTheme(int id, bool smooth) {
    OldMain = Navy; OldSecond = Cream; OldAccent = Coral;
    ThemeId = id; Blend = smooth ? 0.0f : 1.0f;
    if (!smooth) { const Theme t = Look(id); OldMain = Rgb(t.main); OldSecond = Rgb(t.second); OldAccent = Rgb(t.accent); }
    Paint();
}

struct Btn { RectF r; Spring s{ 1, 0, 1, 420, 14 }; };
enum { PLAY, NOTATION, SAMPLE, SETTINGS, HELP, AUTOHIDE, CLOSE, LINK, BACK, RESTART, LIBRARY,
    SAVESONG, PREV, NEXT, ADDKEY, RESETKEYS, FEEL0, FEEL1, FEEL2, KEY0, ROW0 = KEY0 + 6, DEL0 = ROW0 + 5,
    FAV0 = DEL0 + 5, THEME0 = FAV0 + 5, FAVONLY = THEME0 + ThemeCount, IMPORT, EXPORT, THEMES, SEARCH, VAR0, COUNT = VAR0 + 4 };
static Btn Buttons[COUNT];
static void SetupButtons() {
    const RectF fixed[] = { { 222, 494, 116, 56 }, { 350, 503, 186, 38 }, { 396, 278, 140, 26 }, { 198, 574, 164, 40 },
        { 372, 574, 164, 40 }, { 422, 108, 84, 40 }, { 200, 570, 160, 44 }, { 300, 204, 220, 30 },
        { 122, 503, 90, 38 }, { 24, 503, 90, 38 }, { 24, 574, 164, 40 }, { 416, 98, 120, 42 },
        { 24, 514, 90, 34 }, { 446, 514, 90, 34 }, { 44, 288, 170, 34 }, { 230, 288, 130, 34 },
        { 44, 374, 148, 36 }, { 206, 374, 148, 36 }, { 368, 374, 148, 36 } };
    for (int i = 0; i < KEY0; i++) Buttons[i].r = fixed[i];
    for (int i = 0; i < 6; i++) Buttons[KEY0 + i].r = RectF(44 + i * 80.0f, 240, 70, 40);
    for (int i = 0; i < 5; i++) {
        Buttons[ROW0 + i].r = RectF(24, 190 + i * 62.0f, 386, 54);
        Buttons[FAV0 + i].r = RectF(416, 196 + i * 62.0f, 56, 42);
        Buttons[DEL0 + i].r = RectF(480, 196 + i * 62.0f, 56, 42);
    }
    for (int i = 0; i < ThemeCount; i++) Buttons[THEME0 + i].r = RectF(24 + (i % 4) * 130.0f, 122 + (i / 4) * 68.0f, 122, 60);
    for (int i = 0; i < 4; i++) Buttons[VAR0 + i].r = RectF(24 + i * 130.0f, 80, 122, 32);
    Buttons[SEARCH].r = RectF(24, 146, 110, 34);
    Buttons[THEMES].r = RectF(350, 472, 170, 40);
    Buttons[FAVONLY].r = RectF(264, 146, 104, 34);
    Buttons[IMPORT].r = RectF(376, 146, 76, 34);
    Buttons[EXPORT].r = RectF(460, 146, 76, 34);
}
static int Pressed = -1, Clicked = 0;

static void ReadSheet() {
    int len = GetWindowTextLengthW(hEditSheet);
    DisplayMusic.assign(len, L'\0');
    GetWindowTextW(hEditSheet, &DisplayMusic[0], len + 1);
    TextVersion++;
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
    static StringFormat* formats[3] = {};
    StringFormat*& sf = formats[align];
    if (!sf) {
        sf = new StringFormat();
        sf->SetAlignment(align);
        sf->SetLineAlignment(StringAlignmentCenter);
        sf->SetFormatFlags(StringFormatFlagsNoWrap);
        sf->SetTrimming(StringTrimmingEllipsisCharacter);
    }
    g.DrawString(t.c_str(), -1, Georgia(size), r, sf, &b);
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
    return RectF(b.r.X + (b.r.Width - w) / 2, b.r.Y + dy + (b.r.Height - h) / 2 - std::max(0.0f, b.s.x - 1) * 60, w, h);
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
static const wchar_t* Version = L"1.6.1";
static bool ShowLog = false;   // novidades: aparece uma vez por versão

// Entrada suave: cresce a partir do centro, passa um pouco do ponto e assenta.
template <class F> static void Pop(Graphics& g, RectF r, float time, float delay, float dx, F draw) {
    float p = std::clamp((time - delay) * 3.2f, 0.0f, 1.0f);
    if (p <= 0) return;
    float q = p - 1, e = 1 + q * q * (2.4f * q + 1.4f), k = 0.6f + 0.4f * e;
    GraphicsState st = g.Save();
    float cx = r.X + r.Width / 2, cy = r.Y + r.Height / 2;
    g.TranslateTransform(cx + dx * (1 - e), cy);
    g.ScaleTransform(k, k);
    g.TranslateTransform(-cx, -cy);
    draw();
    g.Restore(st);
}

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
    Text(g, Page == 1 ? L"Settings" : Page == 2 ? L"How to Play?" : Page == 3 ? L"Library" : Page == 5 ? L"Themes" : Page == 6 ? L"A farewell" : L"What's new", RectF(22 - in(0) * .3f, 26, 510, 46), 32, Cream);
    if (Page == 1) {
        Card(g, 82, 92, -in(1), L"Auto Hide", L"While you play, the window slides to the side. Pull the arrow to bring it back.");
        RectF t = Scaled(Buttons[AUTOHIDE], 0); t.X += in(2);
        Round(g, t, t.Height / 2, AutoHide ? Coral : Muted);
        Round(g, RectF(t.X + 4 + Knob.x * (t.Width - t.Height), t.Y + 4, t.Height - 8, t.Height - 8), (t.Height - 8) / 2, Cream);
        float dx = in(2);
        Round(g, RectF(24 + dx, 182, 512, 150), 14, Cream);
        Text(g, L"Play shortcuts", RectF(40 + dx, 188, 200, 24), 18, Coral);
        Text(g, L"Click a key to remove it.", RectF(40 + dx, 213, 480, 22), 14, Navy);
        for (size_t i = 0; i < HotKeys.size(); i++) {
            RectF r = Scaled(Buttons[KEY0 + i], in(3 + (int)i * .5f));
            Round(g, r, 10, Navy);
            Text(g, KeyName(HotKeys[i]) + (HotKeys.size() > 1 ? L"  \u00d7" : L""), r, 16, Cream, StringAlignmentCenter);
        }
        DrawButton(g, ADDKEY, Capturing ? L"Press a key..." : L"+ Add key", Capturing ? Navy : Coral, Cream, in(4));
        DrawButton(g, RESETKEYS, L"Reset", Muted, Navy, in(4));
        Round(g, RectF(24 - in(4), 340, 512, 80), 14, Cream);
        Text(g, L"Human feel", RectF(40 - in(4), 345, 400, 24), 18, Coral);
        const wchar_t* names[3] = { L"Tight", L"Natural", L"Loose" };
        for (int i = 0; i < 3; i++) DrawButton(g, FEEL0 + i, names[i], Feel == i ? Coral : Navy, Cream, in(4));
        Round(g, RectF(24 + in(5), 428, 512, 130), 14, Cream);
        Text(g, L"Color theme", RectF(40 + in(5), 436, 300, 24), 18, Coral);
        Text(g, Themes[ThemeId].name, RectF(40 + in(5), 470, 280, 30), 24, Navy);
        Text(g, std::to_wstring(ThemeCount * 4) + L" looks: " + Themes[ThemeId].name + L" \u00b7 " + VarNames[ThemeVar], RectF(40 + in(5), 512, 300, 24), 14, Navy);
        DrawButton(g, THEMES, L"Choose theme", Coral, Cream, in(5));
    } else if (Page == 2) {
        Card(g, 86, 100, -in(1), L"Made for Roblox", L"This app was originally designed to play piano on Roblox. Roblox uses the same structure as virtual pianos, so it also works on websites and other games with the same QWERTY piano mechanic.");
        Card(g, 196, 76, in(2), L"Find sheets", L"Copy a song there and paste it into the Sheet box.");
        RectF link = Scaled(Buttons[LINK], 0); link.X += in(2);
        Round(g, link, link.Height / 2, Coral);
        Text(g, L"vp-sheets.arijan.dev \u2197", link, 15, Cream, StringAlignmentCenter);
        Card(g, 282, 146, -in(3), L"How it works", L"Click Play, then click on your game. Each press of a play shortcut (default - = [ ]) makes the program type the next note or chord of your sheet. Hold to sustain, release to lift. Page Up goes back a little. Keys inside [brackets] play together.");
        Card(g, 438, 112, in(4), L"You keep the rhythm", L"It does not play the song by itself. It types the right keys for you, but the song only sounds perfect if you press your shortcuts in time with the music.");
    } else if (Page == 6) {   // despedida: aparece toda vez que o app abre
        Round(g, RectF(24 - in(1), 90, 512, 456), 14, Cream);
        static StringFormat wrap;
        const wchar_t* lines[4] = {
            L"KeyTide by ColorStock's / TintStock's is not officially dead, but its Owner has practically stopped active development and moved on to other things.",
            L"What began as a small autoplayer for Roblox pianos grew into an app with its own look, a song library, smooth animations and many themes. This is where that journey slows down.",
            L"From now on, the Owner will only fix bugs if there really is one.",
            L"Thank you for playing. You kept the rhythm, and KeyTide found the keys." };
        const float top[4] = { 108, 214, 350, 436 }, height[4] = { 96, 124, 62, 70 };
        for (int i = 0; i < 4; i++) {   // um parágrafo de cada vez
            RectF box(44, top[i], 472, height[i]);
            Pop(g, box, PageT, .15f + i * .18f, 0, [&] {
                SolidBrush ink(i == 3 ? Coral : Navy);
                g.DrawString(lines[i], -1, Georgia(17), box, &wrap, &ink);
            });
        }
    } else if (Page == 5) {
        for (int i = 0; i < 4; i++)
            Pop(g, Buttons[VAR0 + i].r, PageT, i * .05f, 0, [&] { DrawButton(g, VAR0 + i, VarNames[i], ThemeVar == i ? Coral : Soft, Cream, 0); });
        for (int i = 0; i < ThemeCount; i++) {   // entram em onda diagonal
            const Theme th = Look(i);
            Pop(g, Buttons[THEME0 + i].r, PageT, .05f + (i % 4 + i / 4) * .06f, 0, [&] {
                RectF r = Scaled(Buttons[THEME0 + i], 0);
                if (ThemeId == i) Round(g, RectF(r.X - 3, r.Y - 3, r.Width + 6, r.Height + 6), 13, Coral);
                Round(g, r, 10, Rgb(th.main));
                Text(g, th.name, RectF(r.X, r.Y + 6, r.Width, 24), 15, Rgb(th.second), StringAlignmentCenter);
                SolidBrush six(Mix(Rgb(th.main), Rgb(th.second), .12f)), three(Rgb(th.second)), one(Rgb(th.accent));
                float x = r.X + 12, w = r.Width - 24, y = r.Y + r.Height - 20;
                g.FillRectangle(&six, x, y, w * .6f, 12.0f);   // amostra 60-30-10
                g.FillRectangle(&three, x + w * .6f, y, w * .3f, 12.0f);
                g.FillRectangle(&one, x + w * .9f, y, w * .1f, 12.0f);
            });
        }
    } else if (Page == 4) {
        Text(g, L"Version 1.6.1", RectF(24 - in(1), 78, 500, 24), 15, Muted);
        Card(g, 112, 108, -in(1), L"More human", L"Two hands, melody first, rolled chords, natural release, warm-up and Shift held like a real player.");
        Card(g, 230, 108, in(2), L"Fixes", L"Empty brackets [] are removed from sheets.");
    } else {
        Round(g, RectF(24 - in(1), 98, 380, 42), 12, Cream);
        DrawButton(g, SAVESONG, L"Save", Coral, Cream, -in(1));
        const float open = std::clamp(SearchOpen.x, 0.0f, 1.0f);
        RectF search(24, 146, 110 + 122 * SearchOpen.x, 34);
        Pop(g, search, PageT, .10f, -60, [&] {
            if (open > .02f) Round(g, RectF(search.X - 2 * open, search.Y - 2 * open, search.Width + 4 * open, search.Height + 4 * open), 17 + 2 * open, Fade(Coral, (int)(255 * open)));
            Round(g, search, 17, Cream);
            // lupa: gira e muda de cor enquanto o campo se abre
            GraphicsState st = g.Save();
            g.TranslateTransform(search.X + 19, search.Y + 16);
            g.RotateTransform(-90 * SearchOpen.x);
            float k = Buttons[SEARCH].s.x + (Buttons[SEARCH].s.x - 1) * 1.5f;
            g.ScaleTransform(k, k);
            Pen lens(Mix(Navy, Coral, open), 2.5f);
            lens.SetStartCap(LineCapRound); lens.SetEndCap(LineCapRound);
            g.DrawEllipse(&lens, -7.0f, -7.0f, 11.0f, 11.0f);
            g.DrawLine(&lens, 3.0f, 3.0f, 8.0f, 8.0f);
            g.Restore(st);
            if (open < .9f) Text(g, L"Search", RectF(search.X + 36 + 20 * open, search.Y, 80, search.Height), 15, Fade(Navy, (int)(255 * (1 - open / .9f))));
        });
        Pop(g, Buttons[FAVONLY].r, PageT, .16f, 40, [&] { DrawButton(g, FAVONLY, L"\u2605 Favorites", FavOnly ? Coral : Soft, Cream, 0); });
        Pop(g, Buttons[IMPORT].r, PageT, .22f, 40, [&] { DrawButton(g, IMPORT, L"Import", Soft, Cream, 0); });
        Pop(g, Buttons[EXPORT].r, PageT, .28f, 40, [&] { DrawButton(g, EXPORT, L"Export", Soft, Cream, 0); });
        if (View.empty()) Pop(g, RectF(24, 210, 512, 40), RowsT, .2f, 0, [&] {
            Text(g, Songs.empty() ? L"Type a name above and save the current sheet." : L"No songs match.", RectF(24, 210, 512, 40), 15, Muted, StringAlignmentCenter); });
        for (int i = 0; i < 5 && SongPage * 5 + i < (int)View.size(); i++) {
            const std::wstring& name = Songs[View[SongPage * 5 + i]].first;
            const bool fav = Favs.count(name) != 0;
            const float dy = RowShift[i].x, delay = .18f + i * .06f;
            RectF row(24, 190 + i * 62.0f + dy, 512, 54);
            // nome, estrela e x entram juntos com a linha; os botões dão um "pop" logo depois
            Pop(g, row, RowsT, delay, i % 2 ? 90.0f : -90.0f, [&] {
                RectF r = Scaled(Buttons[ROW0 + i], dy);
                Round(g, r, 12, Soft);
                Text(g, name, RectF(r.X + 16, r.Y, r.Width - 24, r.Height), 18, name == CurrentSong ? Coral : Cream);
                RectF f = Buttons[FAV0 + i].r; f.Y += dy;
                Pop(g, f, RowsT, delay + .10f, 0, [&] { DrawButton(g, FAV0 + i, fav ? L"\u2605" : L"\u2606", Soft, fav ? Coral : Cream, dy); });
                RectF d = Buttons[DEL0 + i].r; d.Y += dy;
                Pop(g, d, RowsT, delay + .14f, 0, [&] { DrawButton(g, DEL0 + i, Confirm == i ? L"Sure?" : L"\u00d7", Confirm == i ? Coral : Soft, Cream, dy); });
            });
        }
        if (SongPage > 0) Pop(g, Buttons[PREV].r, RowsT, .3f, -40, [&] { DrawButton(g, PREV, L"Previous", Soft, Cream, 0); });
        if ((SongPage + 1) * 5 < (int)View.size()) Pop(g, Buttons[NEXT].r, RowsT, .3f, 40, [&] { DrawButton(g, NEXT, L"Next", Soft, Cream, 0); });
    }
    DrawButton(g, CLOSE, Page == 5 ? L"Back" : Page == 6 ? L"OK" : L"Done", Coral, Cream, in(5));
    g.Restore(state);
}

static std::wstring Hint() {
    std::wstring s = L"Hold ";
    for (WORD vk : HotKeys) s += L" " + KeyName(vk);
    return s + L"  to play. Release to lift.";
}

struct Chip { std::wstring text; float w; };
// Só recalcula quando a posição, a partitura ou a notação mudam.
static const std::vector<Chip>& UpNext(Graphics& g) {
    static std::vector<Chip> chips;
    static size_t pos = SIZE_MAX; static unsigned ver = 0; static bool notes = false;
    if (pos != CurrentPos || ver != TextVersion || notes != RealNotes) {
        pos = CurrentPos; ver = TextVersion; notes = RealNotes;
        chips.clear();
        while (chips.size() < 8 && CurrentPos < DisplayMusic.size()) {
            std::wstring k = GetNextKeys(DisplayMusic);
            if (k.empty()) break;
            k = Show(k);
            RectF box; g.MeasureString(k.c_str(), -1, Georgia(18), PointF(0, 0), &box);
            chips.push_back({ k, std::max(46.0f, box.Width + 20) });
        }
        CurrentPos = pos;
    }
    return chips;
}

static void Draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Navy);
    if (!(Page && Modal.x > 0.995f)) {   // tela principal coberta: pula
    // fundo em degradê: desenhado uma vez, depois só copiado
    static Bitmap* sky = nullptr;
    static DWORD skyColor = 0;
    if (!sky || skyColor != Navy.GetValue()) {
        skyColor = Navy.GetValue();
        delete sky;
        sky = new Bitmap((int)(560 * Scale), (int)(260 * Scale), PixelFormat32bppPARGB);
        Graphics bg(sky); bg.ScaleTransform(Scale, Scale);
        LinearGradientBrush glow(PointF(0, 0), PointF(0, 260), Mix(Navy, Cream, .08f), Navy);
        bg.FillRectangle(&glow, 0, 0, 560, 259);
    }
    GraphicsState raw = g.Save(); g.ResetTransform(); g.DrawImage(sky, 0, 0, sky->GetWidth(), sky->GetHeight()); g.Restore(raw);

    for (int layer = 0; layer < 2; layer++) {   // maré coral que sobe com a sequência
        PointF p[31]; float level = 644 - 12 - Tide.x;
        for (int i = 0; i < 30; i++) p[i] = PointF(i * 560.0f / 29, level + layer * 9 + sinf(i * .45f + Phase * (layer ? -1.3f : 1)) * (4 + 9 * Energy));
        GraphicsPath wave; wave.AddCurve(p, 30); wave.AddLine(560.0f, 644.0f, 0.0f, 644.0f); wave.CloseFigure();
        SolidBrush b(Fade(Coral, layer ? 40 : 28)); g.FillPath(&b, &wave);
    }

    // topo: nome à esquerda, placar à direita
    float y = Enter(0);
    float tx = 20;
    for (int i = 0; i < 7; i++) {   // letras caem uma a uma e fazem onda ao tocar
        wchar_t c[2] = { L"KeyTide"[i], 0 };
        float drop = (1 - Elastic(Intro * 1.4f - i * .1f)) * -70;
        Text(g, c, RectF(tx, 16 + drop + sinf(Phase * 2 - i * .8f) * 4 * Energy, 44, 46), 32, Cream);
        static float width[7] = {};
        if (width[i] == 0) { RectF box; g.MeasureString(c, -1, Georgia(32), PointF(0, 0), StringFormat::GenericTypographic(), &box); width[i] = box.Width + 1; }
        tx += width[i];
    }
    Text(g, std::wstring(Version) + L" (Final)", RectF(tx + 8, 34 - y, 104, 22), 13, Coral);
    Text(g, L"Level " + std::to_wstring(1 + Total / 100) + L"     Streak " + std::to_wstring(Combo) + L"     Best " + std::to_wstring(Best), RectF(236, 26 - y, 300, 26), Combo > 9 ? 16.0f : 14.0f, Combo > 9 ? Coral : Muted, StringAlignmentFar);
    Text(g, Hint(), RectF(22, 60 - y, 514, 22), 14, Muted);

    // palco: o que está tocando agora
    y = Enter(1);
    RectF stage(24, 90 + y, 512, 102);
    Shadow(g, stage, 18);
    Round(g, stage, 18, Soft);
    Text(g, L"Now playing", RectF(40, 98 + y, 200, 22), 14, Muted);
    std::wstring now = Show(CurrentPressedPreview);
    float e = 1 - powf(1 - Fly, 3);
    Text(g, now.empty() ? L"\u2014" : now, RectF(24 + 16 * e, 226 - 100 * e + y, 60 + 420 * e, 56), 18 + 22 * e,
        CurrentNotes.empty() ? Cream : Coral, StringAlignmentCenter);

    y = Enter(2);
    Text(g, L"Up next", RectF(22, 198 + y, 200, 24), 16, Cream);
    if (!DisplayMusic.empty())
        Text(g, std::to_wstring((int)(std::clamp(Progress.x, 0.0f, 1.0f) * 100 + .5f)) + L"% played", RectF(336, 198 + y, 200, 24), 14, Muted, StringAlignmentFar);
    float x = 24 + Slide.x;
    int count = 0;
    for (const Chip& c : UpNext(g)) {
        if (x + c.w > 540 && count > 0) break;
        float w = std::min(c.w, 512.0f), grow = count == 0 ? Glow * 4 : 0;
        Round(g, RectF(x - grow, 226 + y - grow, w + grow * 2, 42 + grow * 2), 12, count == 0 ? Coral : Soft);
        Text(g, c.text, RectF(x, 226 + y, w, 42), 18, Cream, StringAlignmentCenter);
        x += w + 8; count++;
    }
    if (!count)
        Text(g, DisplayMusic.empty() ? L"Paste a sheet below, then press Play." : L"End of song. The next hit starts over.", RectF(22, 226 + y, 514, 42), 15, Muted);

    y = Enter(3);
    Text(g, L"Sheet", RectF(22, 278 + y, 200, 26), 18, Cream);
    Shadow(g, RectF(24, 308 + y, 512, 156), 14);
    Round(g, RectF(24, 308 + y, 512, 156), 14, Cream);
    if (DisplayMusic.empty()) DrawButton(g, SAMPLE, L"Try a sample", Coral, Cream, y);

    // barra de progresso com bolinha
    y = Enter(4);
    Round(g, RectF(24, 477 + y, 512, 6), 3, Soft);
    float pw = std::clamp(Progress.x, 0.0f, 1.0f) * 512;
    if (pw > 6) Round(g, RectF(24, 477 + y, pw, 6), 3, Coral);
    if (!DisplayMusic.empty()) Round(g, RectF(18 + pw - Glow * 3, 474 + y - Glow * 3, 12 + Glow * 6, 12 + Glow * 6), 6 + Glow * 3, Cream);

    // controles: Restart, Back, Play no centro e notação
    DrawButton(g, RESTART, L"Restart", Soft, Cream, y);
    DrawButton(g, BACK, L"Back", Soft, Cream, y);
    Shadow(g, Scaled(Buttons[PLAY], y), 28);
    bool invite = !isPlaying && !DisplayMusic.empty() && NowMs() - LastTouch < 4000;
    if (invite || (isPlaying && Energy > 0)) {
        float t = (float)fmod(NowMs() / 1400.0, 1.0);
        RectF r = Buttons[PLAY].r; r.Inflate(12 * t, 12 * t); r.Y += y;
        Round(g, r, r.Height / 2, Fade(Coral, (int)(90 * (1 - t) * (invite ? 1 : Energy))));
    }
    DrawButton(g, PLAY, isPlaying ? L"Stop" : L"Play", isPlaying ? Cream : Coral, isPlaying ? Navy : Cream, y);
    RectF seg = Scaled(Buttons[NOTATION], y);
    Round(g, seg, seg.Height / 2, Soft);
    float half = seg.Width / 2;
    Round(g, RectF(seg.X + 4 + Thumb.x * (half - 4), seg.Y + 4, half - 4, seg.Height - 8), (seg.Height - 8) / 2, Cream);
    Text(g, L"Keys", RectF(seg.X, seg.Y, half, seg.Height), 15, RealNotes ? Cream : Navy, StringAlignmentCenter);
    Text(g, L"Piano", RectF(seg.X + half, seg.Y, half, seg.Height), 15, RealNotes ? Navy : Cream, StringAlignmentCenter);

    // menu de baixo
    y = Enter(5);
    DrawButton(g, LIBRARY, L"Library", Soft, Cream, y);
    DrawButton(g, SETTINGS, L"Settings", Soft, Cream, y);
    DrawButton(g, HELP, L"How to Play?", Soft, Cream, y);
    float stretch = std::min(60.0f, fabsf(Glide.v) * .05f);   // estica enquanto desliza
    Round(g, RectF(Glide.x + 62 - stretch / 2, 624 + y, 40 + stretch, 5), 2.5f, Coral);

    }
    DrawOverlay(g);
    if (Toast > 0) {
        RectF t(130, -40 + 48 * std::min(Elastic((3 - Toast) * 1.6f), Toast * 4), 300, 34);
        Round(g, t, 17, Cream);
        Text(g, ToastText, t, 15, Navy, StringAlignmentCenter);
    }
    for (const Particle& p : Particles) {
        BYTE a = (BYTE)(255 * std::clamp(p.life, 0.0f, 1.0f));
        SolidBrush b(Fade(p.tone ? Cream : Coral, a));
        if (p.tone == 2) { Text(g, L"\u266a", RectF(p.x - 20 + sinf(p.life * 9) * 8, p.y - 20, 40, 40), 28, Fade(Coral, a), StringAlignmentCenter); continue; }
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
        static float shownX = -1, shownW = -1;
        if (IsWindowVisible(hTab) && fabsf(shownX - TabIn.x) < 0.002f && fabsf(shownW - Pull.x) < 0.5f) return;
        shownX = TabIn.x; shownW = Pull.x;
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
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) Animating = true;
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
    static double born = NowMs();
    if (FrameLast == 0) FrameLast = born;
    double now = NowMs();
    static bool measured = false;
    if (!measured) {
        measured = true;
        HDC dc = GetDC(NULL);
        FramePeriod = 1000.0 / std::clamp(GetDeviceCaps(dc, VREFRESH), 60, 144);
        ReleaseDC(NULL, dc);
    }
    if (now - FrameLast < FramePeriod - 0.7) return;
    float dt = (float)std::min((now - FrameLast) / 1000.0, 0.033);
    FrameLast = now;

    // Auto Hide: tocando há um tempo e sem mexer na janela.
    if (AutoHide && isPlaying && Dockstate == 0 && Page == 0 && !IsIconic(hwnd) && Combo >= 5
        && now - LastHit < 2500 && now - LastTouch > 6000) HideToSide(hwnd);
    Docking(hwnd, dt);

    Intro = (float)std::min((now - born) / 1400.0, 1.6);
    Modal.step(dt); PageT += dt; RowsT += dt;
    for (Spring& r : RowShift) r.step(dt);
    if (Modal.to == 0 && Modal.x < 0.02f) { Page = 0; Modal.x = Modal.v = 0; Dirty |= IsWindowVisible(hEditSheet) == FALSE; }
    static bool farewell = true;
    if (farewell && Intro > 1.0f && Page == 0) {
        farewell = false; Page = 6; PageT = 0; Modal.to = 1;
        RippleX = 280; RippleY = 322; LastTouch = now;
    }
    if (ShowLog && Intro > 1.0f && Page == 0) {
        ShowLog = false; Page = 4; PageT = 0; Modal.to = 1;
        RippleX = 280; RippleY = 322; LastTouch = now;
    }
    bool edit = Intro > 0.9f && Page == 0;
    bool nameBox = Page == 3 && Modal.to > 0 && PageT > 0.8f;
    if (nameBox != (IsWindowVisible(hEditName) != 0)) {
        ShowWindow(hEditName, nameBox ? SW_SHOWNA : SW_HIDE);
    }
    const bool searchBox = nameBox && SearchOpen.to > .5f && SearchOpen.x > .92f;
    if (searchBox != (IsWindowVisible(hEditSearch) != 0)) {
        ShowWindow(hEditSearch, searchBox ? SW_SHOWNA : SW_HIDE);
        if (searchBox) SetFocus(hEditSearch);
    }
    SearchOpen.step(dt);
    if (Blend < 1) {
        Blend = std::min(1.0f, Blend + dt * 3); Paint();
        for (HWND box : { hEditSheet, hEditName, hEditSearch }) InvalidateRect(box, NULL, TRUE);
    }
    Energy = std::max(0.0f, Energy - dt * .45f);
    Phase += dt * 5 * Energy;
    Tide.to = Energy > 0 ? std::min(Combo, 50) * 1.3f : 0; Tide.step(dt);
    if (edit != (IsWindowVisible(hEditSheet) != 0)) ShowWindow(hEditSheet, edit ? SW_SHOWNA : SW_HIDE);

    Progress.to = DisplayMusic.empty() ? 0 : (float)CurrentPos / DisplayMusic.size();
    Thumb.to = RealNotes ? 1.0f : 0.0f;
    Knob.to = AutoHide ? 1.0f : 0.0f;
    Slide.step(dt); Progress.step(dt); Thumb.step(dt); Knob.step(dt);
    for (Btn& b : Buttons) b.s.step(dt);
    Ripple = std::min(1.0f, Ripple + dt * 1.8f);
    Glow *= powf(0.02f, dt);
    if (Glow < 0.01f) Glow = 0;
    Fly = std::min(1.0f, Fly + dt * 3.5f);
    Glide.step(dt);
    for (Particle& p : Particles) { p.x += p.vx * dt; p.y += p.vy * dt; p.vy += 260 * dt; p.life -= dt * 1.8f; }
    if (Particles.size() > 220) Particles.erase(Particles.begin(), Particles.end() - 220);
    Particles.erase(std::remove_if(Particles.begin(), Particles.end(), [](const Particle& p) { return p.life <= 0; }), Particles.end());
    Toast = std::max(0.0f, Toast - dt);

    bool active = Energy > 0 || Moving(Tide) || Intro < 1.6f || !Particles.empty() || Ripple < 1 || Glow > 0.01f || Toast > 0 || (Page && PageT < 1.6f)
        || Moving(Slide) || Moving(Progress) || Moving(Thumb) || Moving(Knob) || Moving(Modal) || Moving(Glide) || Fly < 1 || Moving(SearchOpen) || Blend < 1 || (Page == 3 && RowsT < 1.0f);
    for (const Spring& r : RowShift) active |= Moving(r);
    for (const Btn& b : Buttons) active |= Moving(b.s);
    active |= !isPlaying && !DisplayMusic.empty() && now - LastTouch < 4100;
    Animating = active || Dockstate == 1 || Dockstate == 3 || (Dockstate == 2 && (Moving(TabIn) || Moving(Pull)));
    static bool was = true;
    if (Dockstate != 2 && !IsIconic(hwnd) && (active || was || Dirty)) { InvalidateRect(hwnd, NULL, FALSE); Dirty = false; }
    was = active;
}

static bool Usable(int id) {
    int open = Modal.to > 0 ? Page : 0, song = SongPage * 5;
    if (id == CLOSE) return open != 0;
    if (id >= VAR0) return open == 5;
    if (id == THEMES) return open == 1;
    if (id >= THEME0 && id < FAVONLY) return open == 5;
    if (id >= FAVONLY) return open == 3;
    if (id >= FAV0 && id < THEME0) return open == 3 && song + id - FAV0 < (int)View.size();
    if (id == AUTOHIDE || id == RESETKEYS || (id >= FEEL0 && id <= FEEL2)) return open == 1;
    if (id == ADDKEY) return open == 1 && HotKeys.size() < 6;
    if (id >= KEY0 && id < ROW0) return open == 1 && HotKeys.size() > 1 && id - KEY0 < (int)HotKeys.size();
    if (id == LINK) return open == 2;
    if (id == SAVESONG) return open == 3;
    if (id == PREV) return open == 3 && SongPage > 0;
    if (id == NEXT) return open == 3 && song + 5 < (int)View.size();
    if (id >= ROW0) return open == 3 && song + (id - ROW0) % 5 < (int)View.size();
    if (id == SAMPLE && !DisplayMusic.empty()) return false;
    return open == 0 && Page == 0;
}
static int Hit(PointF m) {
    for (int i = 0; i < COUNT; i++) if (Usable(i) && Buttons[i].r.Contains(m)) return i;
    return -1;
}

static const wchar_t* LibKey = L"Software\\KeyTide\\Library";
static const wchar_t* FavKey = L"Software\\KeyTide\\Favorites";
static const wchar_t* PosKey = L"Software\\KeyTide\\Positions";
static std::wstring Lower(std::wstring t) { for (auto& c : t) c = towlower(c); return t; }
static void Filter() {
    View.clear();
    wchar_t q[80] = L"";
    if (hEditSearch) GetWindowTextW(hEditSearch, q, 80);
    const std::wstring query = Lower(q);
    for (int i = 0; i < (int)Songs.size(); i++)
        if ((!FavOnly || Favs.count(Songs[i].first)) && Lower(Songs[i].first).find(query) != std::wstring::npos) View.push_back(i);
    std::stable_partition(View.begin(), View.end(), [](int i) { return Favs.count(Songs[i].first) != 0; });
    SongPage = 0; Confirm = -1;
}
static void LoadSongs() {
    Songs.clear(); Favs.clear();
    HKEY key;
    if (!RegOpenKeyExW(HKEY_CURRENT_USER, LibKey, 0, KEY_READ, &key)) {
        for (DWORD i = 0;; i++) {
            wchar_t name[256]; DWORD len = 256, bytes = 0;
            if (RegEnumValueW(key, i, name, &len, NULL, NULL, NULL, &bytes)) break;
            std::wstring text(bytes / sizeof(wchar_t) + 1, L'\0');
            DWORD n = (DWORD)(text.size() * sizeof(wchar_t));
            if (!RegGetValueW(key, NULL, name, RRF_RT_REG_SZ, NULL, &text[0], &n)) Songs.push_back({ name, text.c_str() });
            if (!RegGetValueW(HKEY_CURRENT_USER, FavKey, name, RRF_RT_REG_DWORD, NULL, NULL, NULL)) Favs.insert(name);
        }
        RegCloseKey(key);
    }
    Filter();
}
static void StorePos() {
    if (CurrentSong.empty()) return;
    DWORD pos = DisplayMusic.find_first_not_of(L" \r\n\t/^", CurrentPos) == std::wstring::npos ? 0 : (DWORD)CurrentPos;
    RegSetKeyValueW(HKEY_CURRENT_USER, PosKey, CurrentSong.c_str(), REG_DWORD, &pos, sizeof(pos));
}
static void UseSong(const std::wstring& name, const std::wstring& text) {
    StorePos();
    SetWindowTextW(hEditSheet, Clean(text).c_str());
    History.clear(); ReadSheet();
    CurrentSong = name;
    DWORD pos = 0, n = sizeof(pos);
    RegGetValueW(HKEY_CURRENT_USER, PosKey, name.c_str(), RRF_RT_REG_DWORD, NULL, &pos, &n);
    CurrentPos = pos < DisplayMusic.size() ? pos : 0;
}
static bool Store(const std::wstring& title, const std::wstring& text) {
    return !RegSetKeyValueW(HKEY_CURRENT_USER, LibKey, title.c_str(), REG_SZ, text.c_str(), (DWORD)((text.size() + 1) * sizeof(wchar_t)));
}
static void SaveSong() {
    ReadSheet();
    if (DisplayMusic.empty()) { ToastText = L"Paste a sheet first"; Toast = 3; return; }
    wchar_t name[80] = L"";
    GetWindowTextW(hEditName, name, 80);
    std::wstring title = *name ? name : !CurrentSong.empty() ? CurrentSong : L"Song " + std::to_wstring(Songs.size() + 1);
    bool ok = Store(title, DisplayMusic);
    if (ok) { CurrentSong = title; StorePos(); }
    ToastText = ok ? L"Saved to your library" : L"Could not save"; Toast = 3;
    SetWindowTextW(hEditName, L"");
    LoadSongs();
}
static void TextFile(bool save) {
    wchar_t path[MAX_PATH] = L"";
    OPENFILENAMEW o = { sizeof(o) };
    o.hwndOwner = GetParent(hEditSheet);
    o.lpstrFilter = L"Text files (*.txt)\0*.txt\0";
    o.lpstrFile = path; o.nMaxFile = MAX_PATH; o.lpstrDefExt = L"txt";
    o.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    if (!(save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o))) return;
    HANDLE f = CreateFileW(path, save ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ, NULL, save ? CREATE_ALWAYS : OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { ToastText = L"Could not open the file"; Toast = 3; return; }
    DWORD done = 0;
    if (save) {   // grava em UTF-8
        ReadSheet();
        std::string out(DisplayMusic.size() * 3 + 1, 0);
        int n = WideCharToMultiByte(CP_UTF8, 0, DisplayMusic.c_str(), (int)DisplayMusic.size(), &out[0], (int)out.size(), NULL, NULL);
        bool ok = WriteFile(f, out.data(), n, &done, NULL) && done == (DWORD)n;
        ToastText = ok ? L"Sheet exported" : L"Could not export"; Toast = 3;
    } else {
        std::string in(400000, 0);
        ReadFile(f, &in[0], (DWORD)in.size(), &done, NULL);
        in.resize(done);
        if (in.compare(0, 3, "\xEF\xBB\xBF") == 0) in.erase(0, 3);
        std::wstring text(in.size(), 0);
        text.resize(MultiByteToWideChar(CP_UTF8, 0, in.data(), (int)in.size(), &text[0], (int)text.size()));
        text = Clean(text);
        std::wstring title = path + o.nFileOffset;
        title = title.substr(0, std::min<size_t>(title.rfind(L'.'), 60));
        std::wstring base = title;
        for (int i = 2; std::any_of(Songs.begin(), Songs.end(), [&](auto& s) { return Lower(s.first) == Lower(title); }); i++)
            title = base + L" (" + std::to_wstring(i) + L")";
        if (!text.empty() && Store(title, text)) { LoadSongs(); RowsT = 0; UseSong(title, text); ToastText = L"Sheet imported"; }
        else ToastText = L"Nothing to import";
        Toast = 3;
    }
    CloseHandle(f);
}

static void Click(int id) {
    if (id == SAMPLE && DisplayMusic.empty()) {   // Ode à Alegria (domínio público)
        SetWindowTextW(hEditSheet, L"u u i o o i u y t t y u u y y\r\nu u i o o i u y t t y u y t t");
        CurrentPos = 0;
        CurrentSong.clear();
        ReadSheet();
    }
    if (id == SETTINGS || id == HELP || id == LIBRARY) { Page = id == SETTINGS ? 1 : id == HELP ? 2 : 3; PageT = 0; Modal.to = 1; SongPage = 0; Confirm = -1; if (id == LIBRARY) { SearchOpen = { 0, 0, 0, 240, 20 }; Buttons[SEARCH].r.Width = 110; SetWindowTextW(hEditSearch, L""); Filter(); RowsT = 0; for (Spring& r : RowShift) r = { 0, 0, 0, 260, 22 }; } }
    if (id == SEARCH) {
        const bool opening = SearchOpen.to < .5f;
        SearchOpen.to = opening ? 1.0f : 0.0f;
        Buttons[SEARCH].r.Width = opening ? 34.0f : 110.0f;   // aberto: só a lupa fecha
        if (!opening && GetWindowTextLengthW(hEditSearch)) { SetWindowTextW(hEditSearch, L""); RowsT = 0; }
    }
    if (id >= VAR0 && id < COUNT && id - VAR0 != ThemeVar) { ThemeVar = id - VAR0; SetTheme(ThemeId, true); }
    if (id == THEMES) { Page = 5; PageT = 0; Capturing = false; }
    if (id == CLOSE && Page == 5) { Page = 1; PageT = 0; }
    else if (id == CLOSE) {
        if (Page == 4)   // só marca como lido quando a pessoa fecha
            RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\KeyTide", L"SeenVersion", REG_SZ, Version, (DWORD)((wcslen(Version) + 1) * sizeof(wchar_t)));
        Modal.to = 0; Capturing = false;
    }
    if (id >= FEEL0 && id <= FEEL2) Feel = id - FEEL0;
    if (id == BACK) GoBack();
    if (id == RESTART) { CurrentPos = 0; History.clear(); Slide.x = -60; }
    if (id == SAVESONG) SaveSong();
    if (id == PREV || id == NEXT) { SongPage += id == NEXT ? 1 : -1; RowsT = 0; Confirm = -1; }
    if (id == ADDKEY) Capturing = !Capturing;
    if (id == RESETKEYS) { ResetKeys(); Capturing = false; }
    if (id >= KEY0 && id < ROW0) HotKeys.erase(HotKeys.begin() + (id - KEY0));
    if (id >= ROW0 && id < DEL0) { const auto& song = Songs[View[SongPage * 5 + id - ROW0]]; UseSong(song.first, song.second); Modal.to = 0; }
    if (id >= DEL0 && id < FAV0) {
        int row = id - DEL0;
        if (Confirm != row) Confirm = row;   // pede um segundo clique
        else {
            const std::wstring name = Songs[View[SongPage * 5 + row]].first;
            for (const wchar_t* k : { LibKey, FavKey, PosKey }) RegDeleteKeyValueW(HKEY_CURRENT_USER, k, name.c_str());
            if (name == CurrentSong) CurrentSong.clear();
            LoadSongs(); RowsT = 0;
        }
    }
    if (id >= FAV0 && id < THEME0) {
        const std::wstring name = Songs[View[SongPage * 5 + id - FAV0]].first;
        DWORD one = 1;
        const int page = SongPage;
        std::map<std::wstring, int> before;
        for (int i = 0; i < 5 && page * 5 + i < (int)View.size(); i++) before[Songs[View[page * 5 + i]].first] = i;
        if (Favs.erase(name)) RegDeleteKeyValueW(HKEY_CURRENT_USER, FavKey, name.c_str());
        else { Favs.insert(name); RegSetKeyValueW(HKEY_CURRENT_USER, FavKey, name.c_str(), REG_DWORD, &one, sizeof(one)); }
        Filter();
        SongPage = std::min(page, std::max(0, ((int)View.size() - 1) / 5));   // fica na mesma página
        for (int i = 0; i < 5 && SongPage * 5 + i < (int)View.size(); i++) {
            const std::wstring& now = Songs[View[SongPage * 5 + i]].first;
            auto old = before.find(now);
            RowShift[i] = { old == before.end() ? 62.0f : (old->second - i) * 62.0f, 0, 0, 260, 22 };
            if (now == name) Buttons[FAV0 + i].s.v = 5;
        }
    }
    if (id >= THEME0 && id < FAVONLY && id - THEME0 != ThemeId) SetTheme(id - THEME0, true);
    if (id == FAVONLY) { FavOnly = !FavOnly; Filter(); RowsT = 0; }
    if (id == IMPORT || id == EXPORT) { if (isPlaying) ReleaseAllNotes(); TextFile(id == EXPORT); }
    if (id == LINK) ShellExecuteW(NULL, L"open", L"https://vp-sheets.arijan.dev", NULL, NULL, SW_SHOWNORMAL);
    if (id == AUTOHIDE) AutoHide = !AutoHide;
    if (id == NOTATION) RealNotes = !RealNotes;
    if (id == PLAY) {
        isPlaying = !isPlaying;
        ReadSheet();
        History.clear();
        if (!isPlaying) { ReleaseAllNotes(); StorePos(); if (CurrentSong.empty()) CurrentPos = 0; isKeyDown = false; CurrentPressedPreview.clear(); }
    }
}

static const wchar_t* RegKey = L"Software\\KeyTide";
static void Save() {
    ReadSheet();
    StorePos();
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Variant", REG_DWORD, &ThemeVar, sizeof(ThemeVar));
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Theme", REG_DWORD, &ThemeId, sizeof(ThemeId));
    RegSetKeyValueW(HKEY_CURRENT_USER, RegKey, L"Current", REG_SZ, CurrentSong.c_str(), (DWORD)((CurrentSong.size() + 1) * sizeof(wchar_t)));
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
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Sheet", RRF_RT_REG_SZ, NULL, &t[0], &n)) { SetWindowTextW(hEditSheet, Clean(t).c_str()); ReadSheet(); }
    wchar_t cur[256] = L""; DWORD cs = sizeof(cur);
    if (!RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Current", RRF_RT_REG_SZ, NULL, cur, &cs)) CurrentSong = cur;
    DWORD pos = 0, ps = sizeof(pos);
    if (!CurrentSong.empty() && !RegGetValueW(HKEY_CURRENT_USER, PosKey, cur, RRF_RT_REG_DWORD, NULL, &pos, &ps) && pos < DisplayMusic.size()) CurrentPos = pos;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    static HBRUSH paper = NULL;
    static COLORREF paperColor = 0;
    PointF m((short)LOWORD(lParam) / Scale, (short)HIWORD(lParam) / Scale);
    if (msg == WM_LBUTTONUP || msg == WM_COMMAND) Dirty = true;
    if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_KEYDOWN || msg == WM_COMMAND || msg == WM_SIZE) { Animating = true; if (msg != WM_MOUSEMOVE) Dirty = true; }
    switch (msg) {
    case WM_CREATE: {
        hEditSheet = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, (int)(38 * Scale), (int)(318 * Scale), (int)(488 * Scale), (int)(136 * Scale), hwnd, (HMENU)ID_EDIT_SHEET, NULL, NULL);
        SetWindowSubclass(hEditSheet, EditProc, 0, 0);
        HFONT font = CreateFontW(-(int)(19 * Scale), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Georgia");
        SendMessageW(hEditSheet, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(hEditSheet, EM_SETLIMITTEXT, 200000, 0);
        hEditName = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, (int)(40 * Scale), (int)(108 * Scale), (int)(350 * Scale), (int)(24 * Scale), hwnd, NULL, NULL, NULL);
        SendMessageW(hEditName, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(hEditName, EM_SETLIMITTEXT, 60, 0);
        hEditSearch = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, (int)(62 * Scale), (int)(151 * Scale), (int)(180 * Scale), (int)(24 * Scale), hwnd, NULL, NULL, NULL);
        SendMessageW(hEditSearch, WM_SETFONT, (WPARAM)font, TRUE);
        SendMessageW(hEditSearch, EM_SETLIMITTEXT, 60, 0);
        SendMessageW(hEditSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search");
        DWORD theme = 0, size = sizeof(theme);
        RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Theme", RRF_RT_REG_DWORD, NULL, &theme, &size);
        DWORD var = 0, vs = sizeof(var);
        RegGetValueW(HKEY_CURRENT_USER, RegKey, L"Variant", RRF_RT_REG_DWORD, NULL, &var, &vs);
        ThemeVar = var < 4 ? var : 0;
        SetTheme(theme < ThemeCount ? theme : 0, false);
        Load();
    } break;
    case WM_CTLCOLOREDIT:
        if (!paper || paperColor != Cream.ToCOLORREF()) {
            if (paper) DeleteObject(paper);
            paperColor = Cream.ToCOLORREF();
            paper = CreateSolidBrush(paperColor);
        }
        SetBkColor((HDC)wParam, paperColor);
        SetTextColor((HDC)wParam, Navy.ToCOLORREF());
        return (LRESULT)paper;
    case WM_ERASEBKGND: return 1;
    case WM_ENTERSIZEMOVE: SetTimer(hwnd, ID_TIMER_CHECK, 10, NULL); break;   // só ao arrastar
    case WM_EXITSIZEMOVE: KillTimer(hwnd, ID_TIMER_CHECK); break;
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
        static Bitmap* canvas = nullptr;
        int w = (int)(560 * Scale), h = (int)(644 * Scale);
        if (!mem) {
            BITMAPINFO bi = {};
            bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB };
            void* bits = nullptr;
            mem = CreateCompatibleDC(dc);
            SelectObject(mem, CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0));
            canvas = new Bitmap(w, h, w * 4, PixelFormat32bppPARGB, (BYTE*)bits);
        }
        { Graphics g(canvas); g.ScaleTransform(Scale, Scale); Draw(g); }
        BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
    } break;
    case WM_TIMER: Tick(); Frame(hwnd); break;
    case WM_COMMAND:
        if (HIWORD(wParam) == EN_CHANGE) {
            if ((HWND)lParam == hEditSheet) { StorePos(); CurrentSong.clear(); ReadSheet(); }
            else if ((HWND)lParam == hEditSearch) Filter();
            LastTouch = NowMs();
        }
        break;
    case WM_MOUSEMOVE: {
        static LPARAM lastPos = -1;
        if (lParam != lastPos) { lastPos = lParam; LastTouch = NowMs(); }
        int over = Hit(m);
        if (over == LIBRARY || over == SETTINGS || over == HELP) Glide.to = Buttons[over].r.X;
        if (Pressed < 0)
            for (int i = 0; i < COUNT; i++) Buttons[i].s.to = i == over ? 1.05f : 1.0f;
        if (over >= 0) SetCursor(LoadCursor(NULL, IDC_HAND));
    } break;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd); // tira o cursor da partitura
        LastTouch = NowMs();
        Pressed = Hit(m);
        if (Page == 0 && m.Y >= 468 && m.Y <= 492 && !DisplayMusic.empty()) {   // clicar na barra muda o trecho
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
    bool precise = false;
    MSG msg = {};
    while (msg.message != WM_QUIT) {
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        else {
            bool busy = isPlaying || Animating || !Queue.empty();
            if (busy != precise) { busy ? timeBeginPeriod(1) : timeEndPeriod(1); precise = busy; }
            // dorme até o próximo quadro em vez de acordar a cada 2 ms
            DWORD frame = (DWORD)std::clamp(FrameLast + FramePeriod - NowMs(), 1.0, 16.0);
            DWORD wait = !Queue.empty() ? 1 : isPlaying ? (Animating ? std::min<DWORD>(frame, 4) : 4) : Animating ? frame : INFINITE;
            MsgWaitForMultipleObjects(0, NULL, FALSE, wait, QS_ALLINPUT);
        }
        Tick();
        Frame(hwnd);
    }
    if (precise) timeEndPeriod(1);
    GdiplusShutdown(token);
    return 0;
}
