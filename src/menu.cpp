#include "menu.hpp"
#include "esp.hpp"
#include "log.hpp"

#include <imgui.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// v14 menu: CleverLite layout/style adapted from
// SRC-BASE\menus-imgui\projects\cleverlitemenu (menu.cpp + widgets.hpp):
// 720x500 dark window, green accent, header tabs, sidebar, card rows.
// All layout numbers are the original 720x500 canvas; g_org shifts the whole
// thing to the screen centre.

namespace we {
namespace menu {
namespace {

namespace palette {
inline constexpr ImU32 WindowBorder = IM_COL32(28, 28, 30, 255);
inline constexpr ImU32 FooterLine = IM_COL32(24, 24, 26, 255);
inline constexpr ImU32 CardBg = IM_COL32(22, 22, 24, 255);
inline constexpr ImU32 CardBorder = IM_COL32(27, 27, 29, 255);
inline constexpr ImU32 ControlBg = IM_COL32(36, 35, 40, 255);
inline constexpr ImU32 ControlHover = IM_COL32(45, 44, 50, 255);
inline constexpr ImU32 CheckboxOff = IM_COL32(37, 37, 39, 255);
inline constexpr ImU32 CheckboxOffHover = IM_COL32(48, 48, 51, 255);
inline constexpr ImU32 AccentFill = IM_COL32(29, 202, 90, 255);
inline constexpr ImU32 AccentFillHover = IM_COL32(38, 218, 102, 255);
inline constexpr ImU32 AccentThumb = IM_COL32(54, 226, 121, 255);
inline constexpr ImU32 AccentLine = IM_COL32(36, 222, 114, 255);
inline constexpr ImU32 AccentText = IM_COL32(74, 224, 134, 255);
inline constexpr ImU32 TrackBg = IM_COL32(36, 36, 38, 255);
inline constexpr ImU32 TextPrimary = IM_COL32(222, 222, 226, 255);
inline constexpr ImU32 TextMuted = IM_COL32(132, 132, 136, 255);
inline constexpr ImU32 TextHover = IM_COL32(190, 190, 196, 255);
} // namespace palette

struct Metrics {
    static constexpr float WinW = 720.0f;
    static constexpr float WinH = 500.0f;
    static constexpr float HeaderH = 35.0f;
    static constexpr float CardY = 43.0f;
    static constexpr float CardH = 394.0f;
    static constexpr float Card1X = 112.0f;
    static constexpr float Card2X = 415.0f;
    static constexpr float CardW = 294.0f;
    static constexpr float CardDividerY = 26.0f;
    static constexpr float CardPadX = 9.0f;
    static constexpr float FooterLineY = 475.0f;
    static constexpr float TabStartX = 111.0f;
    static constexpr float TabGap = 36.0f;
};

ImVec2 g_org{0.0f, 0.0f};
int g_activeTab = 0;

inline ImVec2 P(float x, float y) { return ImVec2(x + g_org.x, y + g_org.y); }

void DrawHeaderGlowLine(ImDrawList* dl, float x0, float x1, float y) {
    const float mid = (x0 + x1) * 0.5f;
    const ImU32 edge = IM_COL32(28, 28, 30, 255);
    const ImU32 midCol = IM_COL32(132, 201, 155, 255);
    const ImU32 haloNone = IM_COL32(0, 36, 12, 0);
    const ImU32 haloPeak = IM_COL32(12, 48, 22, 160);

    dl->AddRectFilledMultiColor(P(x0, y - 1.0f), P(mid, y), haloNone, haloPeak, haloPeak, haloNone);
    dl->AddRectFilledMultiColor(P(mid, y - 1.0f), P(x1, y), haloPeak, haloNone, haloNone, haloPeak);
    dl->AddRectFilledMultiColor(P(x0, y + 1.0f), P(mid, y + 2.0f), haloNone, haloPeak, haloPeak, haloNone);
    dl->AddRectFilledMultiColor(P(mid, y + 1.0f), P(x1, y + 2.0f), haloPeak, haloNone, haloNone, haloPeak);

    dl->AddRectFilledMultiColor(P(x0, y), P(mid, y + 1.0f), edge, midCol, midCol, edge);
    dl->AddRectFilledMultiColor(P(mid, y), P(x1, y + 1.0f), midCol, edge, edge, midCol);
}

struct CardContext {
    float innerLeft = 0.0f;
    float innerRight = 0.0f;
    float curY = 0.0f;
    ImDrawList* dl = nullptr;
};

CardContext BeginCard(ImDrawList* dl, float x, float y, float w, float h, const char* title) {
    dl->AddRectFilled(P(x, y), P(x + w, y + h), palette::CardBg, 4.0f);
    dl->AddRect(P(x, y), P(x + w, y + h), palette::CardBorder, 4.0f, 0, 1.0f);
    const float titleY = y + (Metrics::CardDividerY - ImGui::GetFontSize()) * 0.5f;
    dl->AddText(P(x + Metrics::CardPadX, titleY), palette::TextPrimary, title);
    dl->AddLine(P(x + 1.0f, y + Metrics::CardDividerY), P(x + w - 1.0f, y + Metrics::CardDividerY),
                palette::CardBorder, 1.0f);

    CardContext ctx;
    ctx.innerLeft = x + Metrics::CardPadX + g_org.x;
    ctx.innerRight = x + w - Metrics::CardPadX + g_org.x;
    ctx.curY = y + 38.0f + g_org.y;
    ctx.dl = dl;
    return ctx;
}

bool CheckboxRow(CardContext& card, const char* id, const char* label, bool* value, float advance = 27.0f) {
    const float y = card.curY;
    const float boxSize = 11.0f;
    const ImVec2 boxMin(card.innerLeft, y);
    const ImVec2 boxMax(card.innerLeft + boxSize, y + boxSize);

    ImGui::SetCursorScreenPos(ImVec2(card.innerLeft, y - 4.0f));
    ImGui::InvisibleButton(id, ImVec2(card.innerRight - card.innerLeft, 19.0f));
    const bool hovered = ImGui::IsItemHovered();
    bool changed = false;
    if (ImGui::IsItemClicked()) {
        *value = !*value;
        changed = true;
    }

    const ImU32 boxCol = *value ? (hovered ? palette::AccentFillHover : palette::AccentFill)
                                : (hovered ? palette::CheckboxOffHover : palette::CheckboxOff);
    card.dl->AddRectFilled(boxMin, boxMax, boxCol, 2.5f);
    if (*value) {
        card.dl->AddLine(ImVec2(card.innerLeft + 2.5f, y + 5.7f),
                         ImVec2(card.innerLeft + 4.8f, y + 8.2f), IM_COL32(12, 30, 17, 255), 1.6f);
        card.dl->AddLine(ImVec2(card.innerLeft + 4.8f, y + 8.2f),
                         ImVec2(card.innerLeft + 8.7f, y + 2.7f), IM_COL32(12, 30, 17, 255), 1.6f);
    }

    const float textY = y + (boxSize - ImGui::GetFontSize()) * 0.5f;
    card.dl->AddText(ImVec2(card.innerLeft + 17.0f, textY), palette::TextPrimary, label);
    card.curY += advance;
    return changed;
}

bool SliderRow(CardContext& card, const char* id, const char* label, float* value,
               float minVal, float maxVal, const char* fmt, float step = 0.0f, float advance = 34.0f) {
    const float y = card.curY;
    char valBuf[48];
    std::snprintf(valBuf, sizeof valBuf, fmt, *value);
    const ImVec2 valSz = ImGui::CalcTextSize(valBuf);

    card.dl->AddText(ImVec2(card.innerLeft, y - 5.0f), palette::TextPrimary, label);
    card.dl->AddText(ImVec2(card.innerRight - valSz.x, y - 5.0f), palette::AccentText, valBuf);

    const float trackY = y + 15.0f;
    const float trackH = 3.0f;
    const float trackX0 = card.innerLeft;
    const float trackX1 = card.innerRight;
    const float trackW = trackX1 - trackX0;

    ImGui::SetCursorScreenPos(ImVec2(trackX0 - 3.0f, trackY - 7.0f));
    ImGui::InvisibleButton(id, ImVec2(trackW + 6.0f, 17.0f));

    bool changed = false;
    if (ImGui::IsItemActive()) {
        float t = std::clamp((ImGui::GetIO().MousePos.x - trackX0) / trackW, 0.0f, 1.0f);
        float next = minVal + t * (maxVal - minVal);
        if (step > 0.0f) next = minVal + std::roundf((next - minVal) / step) * step;
        next = std::clamp(next, minVal, maxVal);
        if (next != *value) {
            *value = next;
            changed = true;
        }
    }

    const float ratio = std::clamp((*value - minVal) / (maxVal - minVal), 0.0f, 1.0f);
    const float thumbX = trackX0 + ratio * trackW;

    card.dl->AddRectFilled(ImVec2(trackX0, trackY), ImVec2(trackX1, trackY + trackH), palette::TrackBg, 1.5f);
    if (thumbX > trackX0) {
        card.dl->AddRectFilled(ImVec2(trackX0, trackY), ImVec2(thumbX, trackY + trackH),
                               palette::AccentLine, 1.5f);
    }

    const float thumbW = 6.0f;
    const float thumbH = 10.0f;
    const float thumbCy = trackY + trackH * 0.5f;
    const float tx0 = std::clamp(thumbX - thumbW * 0.5f, trackX0 - 1.0f, trackX1 - thumbW + 1.0f);
    card.dl->AddRectFilled(ImVec2(tx0, thumbCy - thumbH * 0.5f),
                           ImVec2(tx0 + thumbW, thumbCy + thumbH * 0.5f), palette::AccentThumb, 3.0f);

    card.curY += advance;
    return changed;
}

void TextRow(CardContext& card, const char* label, const char* value,
             ImU32 valueCol = palette::AccentText, float advance = 25.0f) {
    const float y = card.curY;
    card.dl->AddText(ImVec2(card.innerLeft, y - 4.0f), palette::TextMuted, label);
    const ImVec2 vs = ImGui::CalcTextSize(value);
    card.dl->AddText(ImVec2(card.innerRight - vs.x, y - 4.0f), valueCol, value);
    card.curY += advance;
}

void KeyRow(CardContext& card, const char* label, const char* key, float advance = 30.0f) {
    const float y = card.curY;
    card.dl->AddText(ImVec2(card.innerLeft, y - 2.0f), palette::TextPrimary, label);

    const ImVec2 ks = ImGui::CalcTextSize(key);
    const float btnW = std::max(46.0f, ks.x + 18.0f);
    const float btnH = 21.0f;
    const ImVec2 b0(card.innerRight - btnW, y - 5.0f);
    const ImVec2 b1(card.innerRight, y - 5.0f + btnH);
    card.dl->AddRectFilled(b0, b1, palette::ControlBg, 3.5f);
    card.dl->AddText(ImVec2(b0.x + (btnW - ks.x) * 0.5f, b0.y + (btnH - ks.y) * 0.5f),
                     palette::AccentText, key);
    card.curY += advance;
}

void Divider(CardContext& card, float gapBefore = 6.0f, float gapAfter = 8.0f) {
    card.curY += gapBefore;
    card.dl->AddLine(ImVec2(card.innerLeft, card.curY), ImVec2(card.innerRight, card.curY),
                     palette::CardBorder, 1.0f);
    card.curY += gapAfter;
}

void NoteLine(CardContext& card, const char* text, ImU32 col = palette::TextMuted, float advance = 22.0f) {
    card.dl->AddText(ImVec2(card.innerLeft, card.curY), col, text);
    card.curY += advance;
}

void DrawTopHeader(ImDrawList* dl) {
    const float textY = (Metrics::HeaderH - ImGui::GetFontSize()) * 0.5f;
    dl->AddText(P(14.0f, textY), palette::AccentText, "WarEast");

    static const char* kTabs[4] = {"Аимбот", "Визуал", "Инфо", "Клавиши"};
    float x = Metrics::TabStartX;
    for (int i = 0; i < 4; ++i) {
        const char* label = kTabs[i];
        const ImVec2 sz = ImGui::CalcTextSize(label);
        const float padX = 10.0f;

        ImGui::SetCursorScreenPos(P(x - padX, 3.0f));
        char id[32];
        std::snprintf(id, sizeof id, "##tab_%d", i);
        ImGui::InvisibleButton(id, ImVec2(sz.x + padX * 2.0f, Metrics::HeaderH - 4.0f));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked()) g_activeTab = i;

        const bool active = (g_activeTab == i);
        const ImU32 textCol = active ? palette::AccentText
                                     : (hovered ? palette::TextHover : palette::TextMuted);
        dl->AddText(P(x, textY), textCol, label);
        if (active) {
            dl->AddRectFilled(P(x - padX, Metrics::HeaderH - 2.0f),
                              P(x + sz.x + padX, Metrics::HeaderH), palette::AccentLine);
        }
        x += sz.x + Metrics::TabGap;
    }
    DrawHeaderGlowLine(dl, 0.0f, Metrics::WinW, Metrics::HeaderH);
}

void DrawSidebar(ImDrawList* dl) {
    static const char* kItems[4] = {"Silent aim", "ESP", "Статус", "Клавиши"};
    const float itemY = Metrics::CardY + 7.0f;

    ImGui::SetCursorScreenPos(P(8.0f, itemY - 2.0f));
    ImGui::InvisibleButton("##sub_active", ImVec2(96.0f, 22.0f));

    dl->AddRectFilled(P(14.0f, itemY + 1.0f), P(16.0f, itemY + 19.0f), palette::AccentLine);
    const float subTextY = itemY + (20.0f - ImGui::GetFontSize()) * 0.5f;
    dl->AddText(P(24.0f, subTextY), palette::AccentText, kItems[g_activeTab]);
}

void DrawAimbotPage(ImDrawList* dl) {
    CardContext left = BeginCard(dl, Metrics::Card1X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                 "Silent aim");
    CheckboxRow(left, "##sa", "Silent aim  [F3]", &g_esp.silentAim);
    CheckboxRow(left, "##ah", "В голову (выкл = грудь)", &g_esp.aimHead);
    SliderRow(left, "##afov", "Silent aim FOV, °", &g_esp.aimFov, 1.0f, 45.0f, "%.0f", 1.0f, 36.0f);
    Divider(left);
    char buf[64];
    TextRow(left, "Статус", g_esp.silentAim ? "включён" : "выключен",
            g_esp.silentAim ? palette::AccentText : palette::TextMuted);
    TextRow(left, "Точка", g_esp.aimHead ? "голова" : "грудь");
    std::snprintf(buf, sizeof buf, "%.0f°", g_esp.aimFov);
    TextRow(left, "FOV", buf);
    Divider(left);
    NoteLine(left, "F3 - быстрое вкл/выкл.");
    NoteLine(left, "Подмена AimPoint в PredictOwnShot");
    NoteLine(left, "и ClientSendInput.");

    CardContext right = BeginCard(dl, Metrics::Card2X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                  "Статистика");
    std::snprintf(buf, sizeof buf, "%ld", (long)g_aimShots);
    TextRow(right, "Выстрелов", buf);
    std::snprintf(buf, sizeof buf, "%ld", (long)g_aimRedirects);
    TextRow(right, "Редиректов", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.aimCands);
    TextRow(right, "Целей в кэше", buf);
    std::snprintf(buf, sizeof buf, "%.1f°", g_stats.aimBestDeg);
    TextRow(right, "Лучший угол", buf);
    Divider(right);
    std::snprintf(buf, sizeof buf, "%d", g_stats.enemies);
    TextRow(right, "Врагов", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.drawn);
    TextRow(right, "На экране", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.localTeam);
    TextRow(right, "Тим", buf);
    Divider(right);
    NoteLine(right, g_stats.inGame ? "Матч идёт." : "Матч не найден.",
             g_stats.inGame ? palette::AccentText : palette::TextMuted);
}

void DrawVisualsPage(ImDrawList* dl) {
    CardContext left = BeginCard(dl, Metrics::Card1X, Metrics::CardY, Metrics::CardW, Metrics::CardH, "ESP");
    CheckboxRow(left, "##esp", "ESP вкл  [F1]", &g_esp.esp);
    CheckboxRow(left, "##tc", "Тимчек: скрыть своих  [F2]", &g_esp.teamCheck);
    CheckboxRow(left, "##box", "Бокс", &g_esp.box);
    CheckboxRow(left, "##hp", "HP полоса", &g_esp.hp);
    Divider(left);
    NoteLine(left, "В ADS цели в линзе рисуются");
    NoteLine(left, "проекцией scope-камеры на квад,");
    NoteLine(left, "остальные - main-камерой.");

    CardContext right = BeginCard(dl, Metrics::Card2X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                  "Подписи и размер");
    CheckboxRow(right, "##nm", "Имя / BOT", &g_esp.name);
    CheckboxRow(right, "##ds", "Дистанция", &g_esp.dist);
    SliderRow(right, "##md", "Макс. дистанция, м", &g_esp.maxDist, 50.0f, 3000.0f, "%.0f", 25.0f, 36.0f);
    SliderRow(right, "##th", "Толщина линии, px", &g_esp.thickness, 1.0f, 4.0f, "%.1f", 0.1f, 36.0f);
    SliderRow(right, "##mb", "Мин. размер бокса, px", &g_esp.minBoxH, 0.0f, 30.0f, "%.0f", 1.0f, 36.0f);
}

void DrawInfoPage(ImDrawList* dl) {
    CardContext left = BeginCard(dl, Metrics::Card1X, Metrics::CardY, Metrics::CardW, Metrics::CardH, "Матч");
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s", g_stats.inGame ? "да" : "нет");
    TextRow(left, "В игре", buf, g_stats.inGame ? palette::AccentText : palette::TextMuted);
    std::snprintf(buf, sizeof buf, "%d", g_stats.mode);
    TextRow(left, "Режим", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.localTeam);
    TextRow(left, "Команда", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.brains);
    TextRow(left, "WEBrain", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.enemies);
    TextRow(left, "Врагов", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.drawn);
    TextRow(left, "На экране", buf);
    std::snprintf(buf, sizeof buf, "%.2f", g_stats.selfDist);
    TextRow(left, "selfDelta", buf);

    CardContext right = BeginCard(dl, Metrics::Card2X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                  "Камера");
    std::snprintf(buf, sizeof buf, "%llX", (unsigned long long)g_stats.battle);
    TextRow(right, "Battle", buf, palette::TextPrimary);
    std::snprintf(buf, sizeof buf, "%llX", (unsigned long long)g_stats.camera);
    TextRow(right, "Camera", buf, palette::TextPrimary);
    std::snprintf(buf, sizeof buf, "%.2f°", g_stats.camFov);
    TextRow(right, "FOV", buf);
    std::snprintf(buf, sizeof buf, "%.3f", g_stats.ads);
    TextRow(right, "ADS", buf);
    std::snprintf(buf, sizeof buf, "%d", g_stats.scopeLive);
    TextRow(right, "Scope live", buf);
    std::snprintf(buf, sizeof buf, "%.1f°", g_stats.scopeFov);
    TextRow(right, "Scope FOV", buf);
}

void DrawKeysPage(ImDrawList* dl) {
    CardContext left = BeginCard(dl, Metrics::Card1X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                 "Горячие клавиши");
    KeyRow(left, "Меню", "Insert");
    KeyRow(left, "ESP вкл/выкл", "F1");
    KeyRow(left, "Тимчек", "F2");
    KeyRow(left, "Silent aim", "F3");
    Divider(left);
    NoteLine(left, "Insert - открыть / закрыть меню.");
    NoteLine(left, "F1/F2/F3 работают и с закрытым меню.");

    CardContext right = BeginCard(dl, Metrics::Card2X, Metrics::CardY, Metrics::CardW, Metrics::CardH,
                                  "О сборке");
    TextRow(right, "Сборка", BuildTag());
    TextRow(right, "Игра", "WarEast Warfare", palette::TextPrimary);
    TextRow(right, "Тип", "internal IL2CPP", palette::TextPrimary);
    Divider(right);
    NoteLine(right, "ESP: боксы, HP, имя, дистанция,");
    NoteLine(right, "в ADS - проекция по линзе прицела.");
    NoteLine(right, "Silent aim: подмена AimPoint в");
    NoteLine(right, "PredictOwnShot и ClientSendInput.");
    NoteLine(right, "Оверлей: ImGui / DX11 Present.");
}

} // namespace

void ApplyStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowPadding = ImVec2(0.0f, 0.0f);
    s.WindowBorderSize = 0.0f;
    s.WindowRounding = 0.0f;
    s.FrameRounding = 3.5f;
    s.AntiAliasedLines = true;
    s.AntiAliasedFill = true;
}

void Render(int screenW, int screenH, bool visible) {
    if (!visible) return;

    g_org.x = std::max(0.0f, (static_cast<float>(screenW) - Metrics::WinW) * 0.5f);
    g_org.y = std::max(0.0f, (static_cast<float>(screenH) - Metrics::WinH) * 0.5f);

    ImGui::SetNextWindowPos(g_org, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(Metrics::WinW, Metrics::WinH), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(16 / 255.0f, 16 / 255.0f, 18 / 255.0f, 0.96f));

    ImGui::Begin("##wareast_root", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings);

    ImDrawList* dl = ImGui::GetWindowDrawList();

    DrawTopHeader(dl);
    DrawSidebar(dl);
    switch (g_activeTab) {
    case 0: DrawAimbotPage(dl); break;
    case 1: DrawVisualsPage(dl); break;
    case 2: DrawInfoPage(dl); break;
    default: DrawKeysPage(dl); break;
    }

    dl->AddLine(P(0.0f, Metrics::FooterLineY), P(Metrics::WinW, Metrics::FooterLineY),
                palette::FooterLine, 1.0f);
    dl->AddRect(P(0.0f, 0.0f), P(Metrics::WinW, Metrics::WinH), palette::WindowBorder, 0.0f, 0, 1.0f);

    const float fy = Metrics::FooterLineY + 7.0f;
    dl->AddText(P(14.0f, fy), palette::TextMuted, "WarEast");
    const char* tag = BuildTag();
    const ImVec2 ts = ImGui::CalcTextSize(tag);
    dl->AddText(P(Metrics::WinW - 14.0f - ts.x, fy), palette::AccentText, tag);

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
}

} // namespace menu
} // namespace we
