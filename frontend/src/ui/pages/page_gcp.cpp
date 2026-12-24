/**
 * @file page_gcp.cpp
 * @brief Source for Screen 7 (GCP Multi-Project Cloud Billing & Daily Forecast) of the AuraDeck dashboard.
 * Layout (unified 8px bottom margin — cards bottom at y=266 inside 400x274 viewport):
 * - Top: Project/Scope Name, Index Indicator [1/N], and dynamic BOOT switch hint
 * - Left Zone (180x238): Hero MTD Spend (32px/24px adaptive), Forecast, Top 4 Services (2-line with cost + pct + 1-bit swatch)
 * - Right Zone (188x238): 14-Day Horizontal Stacked Daily Spend Bar Chart (newest day at top) on lv_canvas
 *   with distinct 1-bit monochrome textures, Y-axis dates (01..14), and X-axis cost scale (0 / Mid / Max).
 */

#include "page_gcp.h"
#include "ui/thai_reshaper.h"
#include "ui/fonts/lv_font_prompt.h"
#include <Arduino.h>
#include <math.h>

// Horizontal bar chart geometry (inside Right Zone 188x238, pad_all=4 -> inner 180x228)
// Left 22px reserved for right-aligned Montserrat-10 date labels (14 rows, newest at top)
// Bottom 18px reserved for X-axis cost scale labels (0 / Mid / Max)
static constexpr int GCP_MAX_DAYS   = 14;
static constexpr int GCP_CHART_W    = 154;
static constexpr int GCP_CHART_H    = 190; // y=0..189; X-axis line at y=187, ticks at y=187..189
static constexpr int GCP_X_AXIS_Y   = 187;
static constexpr int GCP_BAR_START_X = 1;  // sits immediately right of Y-axis at x=0
static constexpr int GCP_MAX_BAR_W  = 147; // x=1..147 -> 100% tick at x=148
static constexpr int GCP_MID_TICK_X = 74;  // 50% scale line
static constexpr int GCP_MAX_TICK_X = 148; // 100% scale line
static constexpr int GCP_ROW_START_Y = 4;
static constexpr int GCP_ROW_PITCH  = 13;  // 14 rows * 13 = 182px (y=4..181)
static constexpr int GCP_BAR_H      = 9;
static constexpr int GCP_SWATCH_SZ  = 10;

static lv_obj_t* s_projectTitleLabel    = nullptr;
static lv_obj_t* s_switchHintLabel      = nullptr;
static lv_obj_t* s_mtdCostLabel         = nullptr;
static lv_obj_t* s_forecastLabel        = nullptr;
static lv_obj_t* s_serviceLabels[4]     = { nullptr };
static lv_obj_t* s_serviceMetaLabels[4] = { nullptr };
static lv_obj_t* s_swatchCanvas[4]      = { nullptr };
static lv_color_t* s_swatchBufs[4]      = { nullptr };

static lv_obj_t* s_chartContainer              = nullptr;
static lv_obj_t* s_chartMaxLabel               = nullptr;
static lv_obj_t* s_xAxisZeroLabel              = nullptr;
static lv_obj_t* s_xAxisMidLabel               = nullptr;
static lv_obj_t* s_xAxisMaxLabel               = nullptr;
static lv_obj_t* s_chartCanvas                 = nullptr;
static lv_color_t* s_chartBuf                  = nullptr;
static lv_obj_t* s_barDateLabels[GCP_MAX_DAYS] = { nullptr };

static int s_activeProjectIdx = 0;
static DynamicJsonDocument* s_cachedGcpDoc = nullptr;

static void render_current_project();

/**
 * 1-bit monochrome texture generator for up to 5 stacked service slots.
 * All halftone patterns avoid 1x1 pixel alternation so they stay DC-balanced
 * across ST7305 dot/line/column polarity inversion (zero inversion flicker):
 *   0 (Top 1): Solid Black (100% density)
 *   1 (Top 2): 2x2 Checkerboard (50% density, Medium-Dark Grey)
 *   2 (Top 3): 45-deg Diagonal Stripes (33% density, odd-period balanced)
 *   3 (Top 4): Staggered 2x2 Stipple Dots (25% density, Light Grey)
 *   4 (Other): Hollow White with crisp 1px black border (0% interior)
 */
static inline bool pattern_is_black(int patternIdx, int x, int y) {
    switch (patternIdx) {
        case 0: return true;
        case 1: return (((x >> 1) + (y >> 1)) & 1) == 0;
        case 2: return ((x + y) % 3) == 0;
        case 3: return ((y & 3) < 2) && (((x + ((y & 4) ? 2 : 0)) & 3) < 2);
        default: return false;
    }
}

static inline void canvas_set_px(lv_color_t* buf, int w, int h, int x, int y, bool isBlack) {
    if (!buf || x < 0 || x >= w || y < 0 || y >= h) return;
    buf[y * w + x] = isBlack ? lv_color_black() : lv_color_white();
}

static void draw_legend_swatch(int idx) {
    if (idx < 0 || idx >= 4 || !s_swatchBufs[idx] || !s_swatchCanvas[idx]) return;
    lv_color_t* buf = s_swatchBufs[idx];
    for (int y = 0; y < GCP_SWATCH_SZ; y++) {
        for (int x = 0; x < GCP_SWATCH_SZ; x++) {
            bool isBorder = (x == 0 || x == GCP_SWATCH_SZ - 1 || y == 0 || y == GCP_SWATCH_SZ - 1);
            bool px = isBorder ? true : pattern_is_black(idx, x, y);
            canvas_set_px(buf, GCP_SWATCH_SZ, GCP_SWATCH_SZ, x, y, px);
        }
    }
    lv_obj_invalidate(s_swatchCanvas[idx]);
}

static void draw_hbar_segment(int xLeft, int xRight, int y0, int barH, int patternIdx) {
    if (!s_chartBuf || xLeft > xRight) return;
    if (xLeft < GCP_BAR_START_X) xLeft = GCP_BAR_START_X;
    if (xRight >= GCP_CHART_W) xRight = GCP_CHART_W - 1;
    int y1 = y0 + barH - 1;

    for (int y = y0; y <= y1; y++) {
        for (int x = xLeft; x <= xRight; x++) {
            bool isEdge = (y == y0 || y == y1 || x == xLeft || x == xRight);
            bool px = isEdge ? true : pattern_is_black(patternIdx, x, y);
            canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, x, y, px);
        }
    }
}

static void format_axis_value(float val, char* buf, size_t bufSize) {
    if (val <= 0.001f) {
        snprintf(buf, bufSize, "0");
    } else if (val < 10.0f) {
        snprintf(buf, bufSize, "%.1f", val);
    } else if (val < 1000.0f) {
        snprintf(buf, bufSize, "%.0f", val);
    } else {
        snprintf(buf, bufSize, "%.1fK", val / 1000.0f);
    }
}

static void clear_chart_canvas() {
    if (!s_chartBuf) return;
    lv_color_t white = lv_color_white();
    int total = GCP_CHART_W * GCP_CHART_H;
    for (int i = 0; i < total; i++) {
        s_chartBuf[i] = white;
    }
    // L-shaped axes: vertical Y-axis (date axis at x=0) + horizontal X-axis (cost axis at y=187)
    for (int y = 0; y <= GCP_X_AXIS_Y; y++) {
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, 0, y, true);
    }
    for (int x = 0; x < GCP_CHART_W; x++) {
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, x, GCP_X_AXIS_Y, true);
    }
    // Downward tick marks along X-axis at 0%, 50%, 100%
    for (int y = GCP_X_AXIS_Y; y < GCP_CHART_H; y++) {
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, 0, y, true);
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, GCP_MID_TICK_X, y, true);
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, GCP_MAX_TICK_X, y, true);
    }
    // Subtle vertical dotted guide lines at 50% and 100% (bars paint cleanly over them)
    for (int y = 2; y < GCP_X_AXIS_Y - 1; y += 4) {
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, GCP_MID_TICK_X, y, true);
        canvas_set_px(s_chartBuf, GCP_CHART_W, GCP_CHART_H, GCP_MAX_TICK_X, y, true);
    }
}

void create_page_gcp(lv_obj_t* parent) {
    // Reset static pointers
    s_projectTitleLabel = nullptr;
    s_switchHintLabel   = nullptr;
    s_mtdCostLabel      = nullptr;
    s_forecastLabel     = nullptr;
    s_chartContainer    = nullptr;
    s_chartMaxLabel     = nullptr;
    s_xAxisZeroLabel    = nullptr;
    s_xAxisMidLabel     = nullptr;
    s_xAxisMaxLabel     = nullptr;
    s_chartCanvas       = nullptr;
    for (int i = 0; i < 4; i++) {
        s_serviceLabels[i]     = nullptr;
        s_serviceMetaLabels[i] = nullptr;
        s_swatchCanvas[i]      = nullptr;
    }
    for (int i = 0; i < GCP_MAX_DAYS; i++) {
        s_barDateLabels[i] = nullptr;
    }

    // ==========================================
    // Top Bar: Project Title & Switch Hint
    // ==========================================
    s_projectTitleLabel = lv_label_create(parent);
    lv_obj_set_style_text_font(s_projectTitleLabel, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_projectTitleLabel, lv_color_black(), 0);
    lv_obj_set_width(s_projectTitleLabel, 250);
    lv_label_set_long_mode(s_projectTitleLabel, LV_LABEL_LONG_DOT);
    lv_obj_align(s_projectTitleLabel, LV_ALIGN_TOP_LEFT, 14, 6);
    lv_label_set_text(s_projectTitleLabel, "GCP [1/1]: All Billing");

    s_switchHintLabel = lv_label_create(parent);
    lv_obj_set_style_text_font(s_switchHintLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(s_switchHintLabel, LV_ALIGN_TOP_RIGHT, -14, 8);
    lv_label_set_text(s_switchHintLabel, "BOOT: Switch");

    // ==========================================
    // Left Zone: Spend Summary & Top Services (180x238 -> bottom=266, 8px margin)
    // ==========================================
    lv_obj_t* leftBox = lv_obj_create(parent);
    lv_obj_set_size(leftBox, 180, 238);
    lv_obj_align(leftBox, LV_ALIGN_TOP_LEFT, 12, 28);
    lv_obj_set_style_radius(leftBox, 4, 0);
    lv_obj_set_style_border_color(leftBox, lv_color_black(), 0);
    lv_obj_set_style_border_width(leftBox, 1, 0);
    lv_obj_set_style_bg_color(leftBox, lv_color_white(), 0);
    lv_obj_set_style_pad_all(leftBox, 4, 0);
    lv_obj_clear_flag(leftBox, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* mtdHdr = lv_label_create(leftBox);
    lv_obj_set_style_text_font(mtdHdr, &lv_font_montserrat_12, 0);
    lv_obj_align(mtdHdr, LV_ALIGN_TOP_LEFT, 4, 1);
    lv_label_set_text(mtdHdr, "Month-to-Date Spend");

    s_mtdCostLabel = lv_label_create(leftBox);
    lv_obj_set_style_text_font(s_mtdCostLabel, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(s_mtdCostLabel, lv_color_black(), 0);
    lv_obj_align(s_mtdCostLabel, LV_ALIGN_TOP_LEFT, 4, 15);
    lv_label_set_text(s_mtdCostLabel, "-- THB");

    s_forecastLabel = lv_label_create(leftBox);
    lv_obj_set_style_text_font(s_forecastLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(s_forecastLabel, LV_ALIGN_TOP_LEFT, 4, 51);
    lv_label_set_text(s_forecastLabel, "Est. End: --");

    lv_obj_t* lSep = lv_line_create(leftBox);
    static lv_point_t l_sep_pts[] = { {4, 69}, {166, 69} };
    lv_line_set_points(lSep, l_sep_pts, 2);
    lv_obj_set_style_line_width(lSep, 1, 0);
    lv_obj_set_style_line_color(lSep, lv_color_black(), 0);

    lv_obj_t* svcHdr = lv_label_create(leftBox);
    lv_obj_set_style_text_font(svcHdr, &lv_font_montserrat_12, 0);
    lv_obj_align(svcHdr, LV_ALIGN_TOP_LEFT, 4, 74);
    lv_label_set_text(svcHdr, "Top Services Breakdown");

    // 4 spacious 2-line rows (33px pitch: y=92, 125, 158, 191 -> ends y=219 inside 228px inner box)
    for (int i = 0; i < 4; i++) {
        int rowY = 92 + (i * 33);

        // 10x10 1-bit textured legend swatch vertically centered beside the 2-line item
        if (s_swatchBufs[i]) {
            lv_mem_free(s_swatchBufs[i]);
            s_swatchBufs[i] = nullptr;
        }
        s_swatchBufs[i] = (lv_color_t*)lv_mem_alloc(LV_CANVAS_BUF_SIZE_TRUE_COLOR(GCP_SWATCH_SZ, GCP_SWATCH_SZ));
        if (s_swatchBufs[i]) {
            s_swatchCanvas[i] = lv_canvas_create(leftBox);
            lv_canvas_set_buffer(s_swatchCanvas[i], s_swatchBufs[i], GCP_SWATCH_SZ, GCP_SWATCH_SZ, LV_IMG_CF_TRUE_COLOR);
            lv_obj_align(s_swatchCanvas[i], LV_ALIGN_TOP_LEFT, 4, rowY + 8);
            draw_legend_swatch(i);
            lv_obj_add_flag(s_swatchCanvas[i], LV_OBJ_FLAG_HIDDEN);
        }

        // Line 1: Service Name (full 150px width, Montserrat 12)
        s_serviceLabels[i] = lv_label_create(leftBox);
        lv_obj_set_style_text_font(s_serviceLabels[i], &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(s_serviceLabels[i], lv_color_black(), 0);
        lv_obj_set_width(s_serviceLabels[i], 150);
        lv_label_set_long_mode(s_serviceLabels[i], LV_LABEL_LONG_DOT);
        lv_obj_align(s_serviceLabels[i], LV_ALIGN_TOP_LEFT, 18, rowY);
        lv_label_set_text(s_serviceLabels[i], "");

        // Line 2: Cost + Percentage (e.g. "2.94 THB (57%)", Montserrat 12)
        s_serviceMetaLabels[i] = lv_label_create(leftBox);
        lv_obj_set_style_text_font(s_serviceMetaLabels[i], &lv_font_montserrat_12, 0);
        lv_obj_set_style_text_color(s_serviceMetaLabels[i], lv_color_black(), 0);
        lv_obj_set_width(s_serviceMetaLabels[i], 150);
        lv_label_set_long_mode(s_serviceMetaLabels[i], LV_LABEL_LONG_DOT);
        lv_obj_align(s_serviceMetaLabels[i], LV_ALIGN_TOP_LEFT, 18, rowY + 14);
        lv_label_set_text(s_serviceMetaLabels[i], "");
    }

    // ==========================================
    // Right Zone: 14-Day Horizontal Stacked Daily Spend Bar Chart (188x238 -> bottom=266, 8px margin)
    // ==========================================
    s_chartContainer = lv_obj_create(parent);
    lv_obj_set_size(s_chartContainer, 188, 238);
    lv_obj_align(s_chartContainer, LV_ALIGN_TOP_RIGHT, -12, 28);
    lv_obj_set_style_radius(s_chartContainer, 4, 0);
    lv_obj_set_style_border_color(s_chartContainer, lv_color_black(), 0);
    lv_obj_set_style_border_width(s_chartContainer, 1, 0);
    lv_obj_set_style_bg_color(s_chartContainer, lv_color_white(), 0);
    lv_obj_set_style_pad_all(s_chartContainer, 4, 0);
    lv_obj_clear_flag(s_chartContainer, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* chartHdr = lv_label_create(s_chartContainer);
    lv_obj_set_style_text_font(chartHdr, &lv_font_montserrat_12, 0);
    lv_obj_align(chartHdr, LV_ALIGN_TOP_LEFT, 4, 2);
    lv_label_set_text(chartHdr, "Daily Cost (14D)");

    s_chartMaxLabel = lv_label_create(s_chartContainer);
    lv_obj_set_style_text_font(s_chartMaxLabel, &lv_font_montserrat_12, 0);
    lv_obj_align(s_chartMaxLabel, LV_ALIGN_TOP_RIGHT, -4, 2);
    lv_label_set_text(s_chartMaxLabel, "Max: --");

    // 14 Date Labels along Y-axis (Montserrat-10, right-aligned to x=19, newest day at top)
    for (int i = 0; i < GCP_MAX_DAYS; i++) {
        int labelY = 20 + GCP_ROW_START_Y + (i * GCP_ROW_PITCH) - 1;
        s_barDateLabels[i] = lv_label_create(s_chartContainer);
        lv_obj_set_style_text_font(s_barDateLabels[i], &lv_font_montserrat_10, 0);
        lv_obj_set_style_text_color(s_barDateLabels[i], lv_color_black(), 0);
        lv_obj_set_style_text_align(s_barDateLabels[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_width(s_barDateLabels[i], 19);
        lv_label_set_long_mode(s_barDateLabels[i], LV_LABEL_LONG_CLIP);
        lv_obj_align(s_barDateLabels[i], LV_ALIGN_TOP_LEFT, 0, labelY);
        lv_label_set_text(s_barDateLabels[i], "");
    }

    // Horizontal stacked bar canvas (allocated on page entry, freed on page exit — Rule 5)
    if (s_chartBuf) {
        lv_mem_free(s_chartBuf);
        s_chartBuf = nullptr;
    }
    s_chartBuf = (lv_color_t*)lv_mem_alloc(LV_CANVAS_BUF_SIZE_TRUE_COLOR(GCP_CHART_W, GCP_CHART_H));
    if (s_chartBuf) {
        s_chartCanvas = lv_canvas_create(s_chartContainer);
        lv_canvas_set_buffer(s_chartCanvas, s_chartBuf, GCP_CHART_W, GCP_CHART_H, LV_IMG_CF_TRUE_COLOR);
        lv_obj_align(s_chartCanvas, LV_ALIGN_TOP_LEFT, 22, 20);
        clear_chart_canvas();
        lv_obj_invalidate(s_chartCanvas);
    }

    // Bottom X-Axis Cost Scale Labels (Montserrat-10, aligned under 0%, 50%, 100% ticks)
    s_xAxisZeroLabel = lv_label_create(s_chartContainer);
    lv_obj_set_style_text_font(s_xAxisZeroLabel, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(s_xAxisZeroLabel, lv_color_black(), 0);
    lv_obj_set_style_text_align(s_xAxisZeroLabel, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_width(s_xAxisZeroLabel, 24);
    lv_label_set_long_mode(s_xAxisZeroLabel, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_xAxisZeroLabel, LV_ALIGN_TOP_LEFT, 20, 212);
    lv_label_set_text(s_xAxisZeroLabel, "0");

    s_xAxisMidLabel = lv_label_create(s_chartContainer);
    lv_obj_set_style_text_font(s_xAxisMidLabel, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(s_xAxisMidLabel, lv_color_black(), 0);
    lv_obj_set_style_text_align(s_xAxisMidLabel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(s_xAxisMidLabel, 36);
    lv_label_set_long_mode(s_xAxisMidLabel, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_xAxisMidLabel, LV_ALIGN_TOP_LEFT, 22 + GCP_MID_TICK_X - 18, 212);
    lv_label_set_text(s_xAxisMidLabel, "");

    s_xAxisMaxLabel = lv_label_create(s_chartContainer);
    lv_obj_set_style_text_font(s_xAxisMaxLabel, &lv_font_montserrat_10, 0);
    lv_obj_set_style_text_color(s_xAxisMaxLabel, lv_color_black(), 0);
    lv_obj_set_style_text_align(s_xAxisMaxLabel, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_width(s_xAxisMaxLabel, 36);
    lv_label_set_long_mode(s_xAxisMaxLabel, LV_LABEL_LONG_CLIP);
    lv_obj_align(s_xAxisMaxLabel, LV_ALIGN_TOP_LEFT, 22 + GCP_MAX_TICK_X - 32, 212);
    lv_label_set_text(s_xAxisMaxLabel, "");

    // Render initial cached project if exists
    if (s_cachedGcpDoc != nullptr) {
        render_current_project();
    }
}

static void render_current_project() {
    if (!s_cachedGcpDoc) return;
    JsonVariantConst data = s_cachedGcpDoc->as<JsonVariantConst>();

    JsonArrayConst projects = data["projects"].as<JsonArrayConst>();
    if (projects.isNull() || projects.size() == 0) {
        return;
    }

    if (s_activeProjectIdx >= (int)projects.size()) {
        s_activeProjectIdx = 0;
    }

    JsonObjectConst proj = projects[s_activeProjectIdx];
    const char* pName = proj["project_name"] | proj["project_id"] | "GCP Project";
    const char* curr = proj["currency"] | "THB";
    float mtdCost = proj["cost_mtd"] | 0.0f;
    float forecast = proj["forecast_end_of_month"] | 0.0f;

    // 1. Update Title Header & Switch Hint
    if (s_projectTitleLabel) {
        char tBuf[64];
        snprintf(tBuf, sizeof(tBuf), "GCP [%d/%d]: %s", s_activeProjectIdx + 1, (int)projects.size(), pName);
        lv_label_set_text(s_projectTitleLabel, tBuf);
    }
    if (s_switchHintLabel) {
        lv_label_set_text(s_switchHintLabel, (projects.size() > 1) ? "BOOT: Next" : "");
    }

    // 2. MTD Cost & Forecast (adaptive 32px hero font for <= 8 chars, 24px fallback for longer strings)
    if (s_mtdCostLabel) {
        char cBuf[32];
        if (strcmp(curr, "USD") == 0) {
            snprintf(cBuf, sizeof(cBuf), "$%.2f", mtdCost);
        } else if (mtdCost < 100.0f) {
            snprintf(cBuf, sizeof(cBuf), "%.2f %s", mtdCost, curr);
        } else {
            snprintf(cBuf, sizeof(cBuf), "%.0f %s", mtdCost, curr);
        }
        bool useHero32 = (strlen(cBuf) <= 8);
        lv_obj_set_style_text_font(s_mtdCostLabel, useHero32 ? &lv_font_montserrat_32 : &lv_font_montserrat_24, 0);
        lv_obj_align(s_mtdCostLabel, LV_ALIGN_TOP_LEFT, 4, useHero32 ? 15 : 19);
        lv_label_set_text(s_mtdCostLabel, cBuf);
    }

    if (s_forecastLabel) {
        char fBuf[32];
        if (strcmp(curr, "USD") == 0) {
            snprintf(fBuf, sizeof(fBuf), "Est. End: $%.2f", forecast);
        } else if (forecast < 100.0f) {
            snprintf(fBuf, sizeof(fBuf), "Est. End: %.2f %s", forecast, curr);
        } else {
            snprintf(fBuf, sizeof(fBuf), "Est. End: %.0f %s", forecast, curr);
        }
        lv_label_set_text(s_forecastLabel, fBuf);
    }

    // 3. Top Services Breakdown (2-line: Service Name + Amount & Pct) + matching pattern legend swatches
    JsonArrayConst svcs = proj["service_breakdown"].as<JsonArrayConst>();
    for (int i = 0; i < 4; i++) {
        if (!s_serviceLabels[i]) continue;
        if (!svcs.isNull() && i < (int)svcs.size()) {
            JsonObjectConst sItem = svcs[i];
            const char* sName = sItem["service"] | "Service";
            int pct = sItem["pct"] | 0;
            float sCost = sItem["cost"] | 0.0f;

            lv_label_set_text(s_serviceLabels[i], sName);

            if (s_serviceMetaLabels[i]) {
                char mBuf[40];
                if (strcmp(curr, "USD") == 0) {
                    snprintf(mBuf, sizeof(mBuf), "$%.2f (%d%%)", sCost, pct);
                } else if (sCost < 100.0f) {
                    snprintf(mBuf, sizeof(mBuf), "%.2f %s (%d%%)", sCost, curr, pct);
                } else {
                    snprintf(mBuf, sizeof(mBuf), "%.0f %s (%d%%)", sCost, curr, pct);
                }
                lv_label_set_text(s_serviceMetaLabels[i], mBuf);
            }

            if (s_swatchCanvas[i]) {
                lv_obj_clear_flag(s_swatchCanvas[i], LV_OBJ_FLAG_HIDDEN);
                draw_legend_swatch(i);
            }
        } else {
            lv_label_set_text(s_serviceLabels[i], "");
            if (s_serviceMetaLabels[i]) {
                lv_label_set_text(s_serviceMetaLabels[i], "");
            }
            if (s_swatchCanvas[i]) {
                lv_obj_add_flag(s_swatchCanvas[i], LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // 4. Horizontal Stacked Daily Cost Bar Chart (up to 14 Days, newest day at top)
    JsonArrayConst daily = proj["daily_costs"].as<JsonArrayConst>();
    if (!daily.isNull() && daily.size() > 0) {
        int totalDays = (int)daily.size();
        int count = min(totalDays, GCP_MAX_DAYS);
        // Take the most recent `count` entries from chronological daily[]
        int startIdx = totalDays - count;

        float maxCost = 0.0f;
        for (int k = startIdx; k < totalDays; k++) {
            float c = daily[k]["cost"] | 0.0f;
            if (c > maxCost) maxCost = c;
        }

        if (s_chartMaxLabel) {
            char mBuf[16];
            if (maxCost <= 0.001f) {
                snprintf(mBuf, sizeof(mBuf), "Max: 0");
            } else if (maxCost < 10.0f) {
                snprintf(mBuf, sizeof(mBuf), "Max: %.2f", maxCost);
            } else if (maxCost < 100.0f) {
                snprintf(mBuf, sizeof(mBuf), "Max: %.1f", maxCost);
            } else {
                snprintf(mBuf, sizeof(mBuf), "Max: %.0f", maxCost);
            }
            lv_label_set_text(s_chartMaxLabel, mBuf);
        }

        // Update bottom X-Axis 0 / Mid / Max labels
        if (s_xAxisZeroLabel && s_xAxisMidLabel && s_xAxisMaxLabel) {
            lv_label_set_text(s_xAxisZeroLabel, "0");
            if (maxCost <= 0.001f) {
                lv_label_set_text(s_xAxisMidLabel, "");
                lv_label_set_text(s_xAxisMaxLabel, "");
            } else {
                char xMidBuf[12], xMaxBuf[12];
                format_axis_value(maxCost * 0.5f, xMidBuf, sizeof(xMidBuf));
                format_axis_value(maxCost, xMaxBuf, sizeof(xMaxBuf));
                lv_label_set_text(s_xAxisMidLabel, xMidBuf);
                lv_label_set_text(s_xAxisMaxLabel, xMaxBuf);
            }
        }

        clear_chart_canvas();

        float scaleMax = (maxCost > 0.001f) ? maxCost : 1.0f;

        // Render newest day on row 0 (top) down to oldest day on row count-1 (bottom)
        for (int row = 0; row < GCP_MAX_DAYS; row++) {
            if (row >= count) {
                if (s_barDateLabels[row]) {
                    lv_label_set_text(s_barDateLabels[row], "");
                }
                continue;
            }

            // Reverse order: row 0 -> daily[totalDays - 1] (today), row count-1 -> daily[startIdx]
            JsonObjectConst d = daily[totalDays - 1 - row];
            float c = d["cost"] | 0.0f;
            const char* dateStr = d["date"] | "";
            int yPos = GCP_ROW_START_Y + (row * GCP_ROW_PITCH);

            if (c > 0.001f && s_chartBuf) {
                int totalBarW = max(4, (int)roundf((c / scaleMax) * GCP_MAX_BAR_W));
                if (totalBarW > GCP_MAX_BAR_W) totalBarW = GCP_MAX_BAR_W;
                int barRightX = GCP_BAR_START_X + totalBarW - 1;

                // Extract per-service breakdown array "s": [svc0, svc1, svc2, svc3, other]
                JsonArrayConst stackArr = d["s"].as<JsonArrayConst>();
                int segPatterns[5];
                float segVals[5];
                int segCount = 0;
                float segSum = 0.0f;

                if (!stackArr.isNull()) {
                    int idx = 0;
                    for (JsonVariantConst v : stackArr) {
                        if (idx >= 5) break;
                        float sv = v | 0.0f;
                        if (sv > 0.001f) {
                            segPatterns[segCount] = idx;
                            segVals[segCount] = sv;
                            segSum += sv;
                            segCount++;
                        }
                        idx++;
                    }
                }

                if (segCount == 0 || segSum <= 0.001f) {
                    draw_hbar_segment(GCP_BAR_START_X, barRightX, yPos, GCP_BAR_H, 0);
                } else {
                    // Draw stacked segments left-to-right (Top 1 on left -> Other on right)
                    int curLeft = GCP_BAR_START_X;
                    for (int s = 0; s < segCount; s++) {
                        int segRight;
                        if (s == segCount - 1) {
                            segRight = barRightX;
                        } else {
                            int segW = max(3, (int)roundf((segVals[s] / segSum) * totalBarW));
                            segRight = curLeft + segW - 1;
                            if (segRight > barRightX) segRight = barRightX;
                        }
                        draw_hbar_segment(curLeft, segRight, yPos, GCP_BAR_H, segPatterns[s]);
                        curLeft = segRight + 1;
                        if (curLeft > barRightX) break;
                    }
                }
            }

            if (s_barDateLabels[row]) {
                char dBuf[8] = { 0 };
                strncpy(dBuf, dateStr, 2);
                lv_label_set_text(s_barDateLabels[row], dBuf[0] ? dBuf : dateStr);
            }
        }

        if (s_chartCanvas) {
            lv_obj_invalidate(s_chartCanvas);
        }
    }
}

void update_page_gcp(JsonVariantConst data) {
    if (!s_cachedGcpDoc) {
        s_cachedGcpDoc = new DynamicJsonDocument(8192);
    }
    s_cachedGcpDoc->set(data);
    render_current_project();
}

void cycle_gcp_project() {
    if (!s_cachedGcpDoc) return;
    JsonArrayConst projects = (*s_cachedGcpDoc)["projects"].as<JsonArrayConst>();
    if (projects.isNull() || projects.size() <= 1) return;

    s_activeProjectIdx = (s_activeProjectIdx + 1) % projects.size();
    Serial.printf("🔄 Switched to GCP Project index %d\n", s_activeProjectIdx);
    render_current_project();
}

void destroy_page_gcp() {
    s_projectTitleLabel = nullptr;
    s_switchHintLabel   = nullptr;
    s_mtdCostLabel      = nullptr;
    s_forecastLabel     = nullptr;
    s_chartContainer    = nullptr;
    s_chartMaxLabel     = nullptr;
    s_xAxisZeroLabel    = nullptr;
    s_xAxisMidLabel     = nullptr;
    s_xAxisMaxLabel     = nullptr;
    s_chartCanvas       = nullptr;

    if (s_chartBuf) {
        lv_mem_free(s_chartBuf);
        s_chartBuf = nullptr;
    }
    for (int i = 0; i < 4; i++) {
        s_serviceLabels[i]     = nullptr;
        s_serviceMetaLabels[i] = nullptr;
        s_swatchCanvas[i]      = nullptr;
        if (s_swatchBufs[i]) {
            lv_mem_free(s_swatchBufs[i]);
            s_swatchBufs[i] = nullptr;
        }
    }
    for (int i = 0; i < GCP_MAX_DAYS; i++) {
        s_barDateLabels[i] = nullptr;
    }
}
