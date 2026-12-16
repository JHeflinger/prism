#include "snapshot.h"
#include "renderer/framecapture.h"
#include "renderer/loader.h"
#include "ui/shared.h"
#include <util/logger.h>
#include <data/colors.h>
#include <data/fonts.h>
#include <data/input.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>

#define SN_ROW 18.0f
#define SN_STRIP 54.0f
#define SN_RULER 18.0f
#define SN_MAX_ROWS 12
#define SN_LANE 16.0f

typedef struct {
    float x;
    float y;
    float top;
    float bottom;
    float width;
} Details;

static uint32_t g_frames = 30;
static BOOL g_separate = FALSE;
static size_t g_frame = 0;
static long g_pass = -1;
static double g_view0 = 0.0;
static double g_view1 = 1.0;
static BOOL g_fit = TRUE;
static float g_detail_scroll = 0.0f;
static float g_detail_height = 0.0f;
static BOOL g_panning = FALSE;
static float g_pan_x = 0.0f;
static BOOL g_was_capturing = FALSE;
static uint32_t g_rows[SNAPSHOT_MAX_PASSES];

static Color ShaderColor(const char* name) {
    uint32_t h = 2166136261u;
    for (const char* c = name; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    return ColorFromHSV((float)(h % 360u), 0.55f, 0.85f);
}

static const char* Bytes(uint64_t b, char* out, size_t size) {
    if (b >= 1000000000ull) snprintf(out, size, "%.2f GB", b / 1e9);
    else if (b >= 1000000ull) snprintf(out, size, "%.2f MB", b / 1e6);
    else if (b >= 1000ull) snprintf(out, size, "%.1f KB", b / 1e3);
    else snprintf(out, size, "%llu B", (unsigned long long)b);
    return out;
}

static double NiceStep(double span, double pixels) {
    double raw = span / fmax(pixels / 80.0, 1.0);
    double mag = pow(10.0, floor(log10(fmax(raw, 1e-9))));
    double n = raw / mag;
    return (n < 1.5 ? 1.0 : n < 3.5 ? 2.0 : n < 7.5 ? 5.0 : 10.0) * mag;
}

static double PassMs(SnapshotPass* p) {
    return p->timed ? p->end_ms - p->start_ms : 0.0;
}

static size_t BatchWidth(SnapshotFrame* f, uint32_t batch) {
    size_t n = 0;
    for (size_t i = 0; i < f->passes.size; i++) if (f->passes.data[i].batch == batch) n++;
    return n;
}

static void FrameRange(Snapshot* s, double* lo, double* hi, double* avg) {
    *lo = 1e30; *hi = 0.0; *avg = 0.0;
    for (size_t i = 0; i < s->frames.size; i++) {
        double g = s->frames.data[i].gpu_ms;
        if (g < *lo) *lo = g;
        if (g > *hi) *hi = g;
        *avg += g;
    }
    if (s->frames.size) *avg /= (double)s->frames.size;
    else *lo = 0.0;
}

static uint32_t PackRows(SnapshotFrame* f) {
    double ends[SN_MAX_ROWS];
    uint32_t rows = 0;
    for (size_t i = 0; i < f->passes.size && i < SNAPSHOT_MAX_PASSES; i++) {
        SnapshotPass* p = &(f->passes.data[i]);
        uint32_t r = 0;
        for (; r < rows; r++) if (ends[r] <= p->start_ms + 1e-9) break;
        if (r == rows) {
            if (rows < SN_MAX_ROWS) rows++;
            else r = SN_MAX_ROWS - 1;
        }
        ends[r] = p->end_ms;
        g_rows[i] = r;
    }
    return rows ? rows : 1;
}

static float DrawControls(float width, Snapshot* s) {
    BOOL supported = FrameCaptureSupported();
    BOOL active = FrameCaptureActive();
    AnimFlowBegin(8.0f, width);
    AnimFlowNext(UISmallTextWidth("Frames") + 18.0f);
    AnimLabel("Frames");
    AnimFlowNext(64.0f);
    if (active) DisableUI();
    UIDragUInt(&g_frames, 1, SNAPSHOT_MAX_FRAMES, 1, 64);
    if (active) EnableUI();
    const char* label = active ? "Cancel" : "Capture";
    AnimFlowNext(AnimButtonWidth(label));
    if (!supported) DisableUI();
    if (UIButton(label, 0)) {
        if (active) {
            FrameCaptureCancel();
        } else {
            FrameCaptureStart(g_frames, g_separate);
            g_frame = 0;
            g_pass = -1;
            g_fit = TRUE;
            g_detail_scroll = 0.0f;
        }
    }
    if (!supported) EnableUI();
    float cw = MeasureTextEx(FontAsset(), "Separate passes", LINE_HEIGHT, 0).x + 5.0f + LINE_HEIGHT;
    AnimFlowNext(cw);
    UICheckboxLabeled("Separate passes", &g_separate);
    AnimFlowNext(AnimButtonWidth("Import"));
    if (active) DisableUI();
    if (UIButton("Import", 0)) {
        const char* path = GetOpenFile("json");
        if (path) {
            if (FrameCaptureImport(path)) {
                g_frame = 0;
                g_pass = -1;
                g_fit = TRUE;
                g_detail_scroll = 0.0f;
            }
        }
    }
    if (active) EnableUI();
    BOOL exportable = !active && s && s->frames.size > 0;
    AnimFlowNext(AnimButtonWidth("Export"));
    if (!exportable) DisableUI();
    if (UIButton("Export", 0)) {
        const char* path = GetSaveFile("json");
        if (path) {
            char full[2048];
            size_t len = strlen(path);
            BOOL has_ext = len > 5 && strcmp(path + len - 5, ".json") == 0;
            snprintf(full, sizeof(full), "%s%s", path, has_ext ? "" : ".json");
            FrameCaptureExport(full);
        }
    }
    AnimFlowNext(AnimButtonWidth("Clear"));
    if (UIButton("Clear", 0)) {
        FrameCaptureClear();
        g_frame = 0;
        g_pass = -1;
    }
    if (!exportable) EnableUI();
    float y = AnimFlowEnd();

    // status line
    UISetCursor(10.0f, y);
    Color subtle = (Color){ 165, 165, 178, 255 };
    if (active) {
        float pct = FrameCaptureRequested() ? 100.0f * FrameCaptureCollected() / FrameCaptureRequested() : 0.0f;
        UIProgressBar((size_t)fmaxf(width - 20.0f, 50.0f), pct, TextFormat("captured %u / %u frames", FrameCaptureCollected(), FrameCaptureRequested()));
    } else if (!supported) {
        UIDrawFreeSmallText(10.0f, y + 2.0f, (Color){ 235, 120, 110, 255 }, "Capture unavailable on this GPU: %s", FrameCaptureUnsupportedReason());
    } else if (!s || s->frames.size == 0) {
        UIDrawFreeSmallText(10.0f, y + 2.0f, subtle, "Capture frames to time every render graph dispatch.%s%s",
            FrameCaptureInvocationsSupported() ? "" : " (invocation counts unavailable)",
            FrameCaptureShaderStatsSupported() ? "" : " (shader statistics unavailable)");
    } else {
        double lo, hi, avg, sync = 0.0, idle = 0.0;
        size_t nidle = 0;
        FrameRange(s, &lo, &hi, &avg);
        for (size_t i = 0; i < s->frames.size; i++) {
            SnapshotFrame* f = &(s->frames.data[i]);
            sync += f->acquire_ms + f->barrier_ms + f->readback_ms;
            if (f->idle_before_ms >= 0.0) { idle += f->idle_before_ms; nidle++; }
        }
        sync /= (double)s->frames.size;
        if (nidle) idle /= (double)nidle;
        const char* device = "";
        for (size_t i = 0; i < s->device.size; i++) if (strcmp(s->device.data[i].key, "Device") == 0) device = s->device.data[i].value;
        UIDrawFreeSmallText(10.0f, y + 2.0f, subtle, "%u frames from %s  |  GPU %.3f ms avg (%.3f - %.3f), sync %.3f ms, idle %.3f ms  |  %s%s",
            (unsigned)s->frames.size, s->source, avg, lo, hi, sync, idle, device, s->serialized ? "  |  passes separated" : "");
    }
    return y + LINE_HEIGHT + 6.0f;
}

static double FrameTotal(SnapshotFrame* f) {
    return f->total_ms > f->gpu_ms ? f->total_ms : f->gpu_ms;
}

static float DrawFrameStrip(float y, float width, Snapshot* s, BOOL hovered, Vector2 mouse) {
    float x0 = 10.0f, x1 = width - 10.0f;
    DrawRectangle(x0, y, x1 - x0, SN_STRIP, (Color){ 24, 24, 29, 255 });
    double hi = 0.0, avg = 0.0;
    for (size_t i = 0; i < s->frames.size; i++) {
        SnapshotFrame* f = &(s->frames.data[i]);
        double h = FrameTotal(f) + (f->idle_before_ms > 0.0 ? f->idle_before_ms : 0.0);
        if (h > hi) hi = h;
        avg += FrameTotal(f);
    }
    avg /= (double)s->frames.size;
    if (hi <= 0.0) hi = 1.0;
    float scale = (SN_STRIP - 6.0f) / (float)hi;
    size_t n = s->frames.size;
    float bw = (x1 - x0) / (float)n;
    for (size_t i = 0; i < n; i++) {
        SnapshotFrame* f = &(s->frames.data[i]);
        double sync = f->acquire_ms + f->barrier_ms + f->readback_ms;
        double busy = FrameTotal(f) - sync;
        if (busy < 0.0) busy = 0.0;
        double idle = f->idle_before_ms > 0.0 ? f->idle_before_ms : 0.0;
        float bx = x0 + i * bw, w = fmaxf(bw - (bw > 4.0f ? 1.0f : 0.0f), 1.0f);
        float base = y + SN_STRIP;
        float hb = fmaxf((float)busy * scale, 1.0f), hs = (float)sync * scale, hd = (float)idle * scale;
        Color c = f->bvh_rebuild ? (Color){ 220, 160, 80, 255 } : (Color){ 95, 150, 210, 255 };
        if (i == g_frame) c = (Color){ 130, 240, 200, 255 };
        BOOL over = hovered && mouse.x >= bx && mouse.x < bx + bw && mouse.y >= y && mouse.y <= y + SN_STRIP;
        Color cs = MappedColor(SN_SYNC), ci = MappedColor(SN_IDLE);
        if (over) {
            c = ColorBrightness(c, 0.25f);
            cs = ColorBrightness(cs, 0.2f);
            ci = ColorBrightness(ci, 0.3f);
            if (f->idle_before_ms >= 0.0)
                UIToolTip(mouse, "frame %llu: %.3f ms (passes %.3f, sync %.3f), idle %.3f ms before, %u dispatches%s",
                    (unsigned long long)f->frame, FrameTotal(f), busy, sync, f->idle_before_ms, (unsigned)f->passes.size, f->bvh_rebuild ? ", bvh rebuild" : "");
            else
                UIToolTip(mouse, "frame %llu: %.3f ms (passes %.3f, sync %.3f), %u dispatches%s",
                    (unsigned long long)f->frame, FrameTotal(f), busy, sync, (unsigned)f->passes.size, f->bvh_rebuild ? ", bvh rebuild" : "");
            if (InputButtonPressed(IK_MOUSELEFT) && i != g_frame) {
                g_frame = i;
                g_pass = -1;
                g_fit = TRUE;
                g_detail_scroll = 0.0f;
            }
        }
        DrawRectangleRec((Rectangle){ bx, base - hb, w, hb }, c);
        if (hs > 0.0f) DrawRectangleRec((Rectangle){ bx, base - hb - hs, w, hs }, cs);
        if (hd > 0.0f) DrawRectangleRec((Rectangle){ bx, base - hb - hs - hd, w, hd }, ci);
    }
    float ay = y + SN_STRIP - (float)avg * scale;
    DrawLine(x0, ay, x1, ay, (Color){ 255, 255, 255, 70 });
    return y + SN_STRIP + 6.0f;
}

static float DrawTimeline(float y, float width, float maxh, Snapshot* s, BOOL hovered, Vector2 mouse) {
    SnapshotFrame* f = &(s->frames.data[g_frame]);
    uint32_t rows = PackRows(f);
    float x0 = 10.0f, x1 = width - 10.0f;
    float lanes = rows * SN_ROW;
    if (lanes > maxh - SN_RULER - SN_LANE) lanes = fmaxf(maxh - SN_RULER - SN_LANE, SN_ROW);
    float top = y, rowtop = y + SN_RULER, bottom = rowtop + lanes;
    float lanetop = bottom, lanebottom = bottom + SN_LANE;
    if (g_fit) {
        g_view0 = 0.0;
        g_view1 = fmax(FrameTotal(f) * 1.02, 1e-3);
        g_fit = FALSE;
    }
    double span = fmax(g_view1 - g_view0, 1e-6);
    #define TX(t) ((float)(x0 + ((t) - g_view0) / span * (x1 - x0)))
    #define XT(x) (g_view0 + ((double)(x) - x0) / (x1 - x0) * span)

    // background and ruler
    DrawRectangle(x0, top, x1 - x0, bottom - top, (Color){ 22, 22, 27, 255 });
    for (uint32_t r = 0; r < rows && rowtop + r * SN_ROW < bottom; r++)
        if (r % 2) DrawRectangle(x0, rowtop + r * SN_ROW, x1 - x0, SN_ROW, (Color){ 27, 27, 33, 255 });
    double step = NiceStep(span, x1 - x0);
    float labels_end = x1 - AnimButtonWidth("Fit") - 4.0f; // keep ruler labels clear of the fit button
    for (double t = floor(g_view0 / step) * step; t <= g_view1; t += step) {
        float x = TX(t);
        if (x < x0 || x > x1) continue;
        DrawLine(x, rowtop, x, bottom, (Color){ 44, 44, 52, 255 });
        DrawLine(x, top + SN_RULER - 6, x, top + SN_RULER, (Color){ 150, 150, 160, 255 });
        char tick[32];
        snprintf(tick, sizeof(tick), step >= 1.0 ? "%.0f ms" : (step >= 0.01 ? "%.2f ms" : "%.4f ms"), t);
        if (x + 3.0f + UISmallTextWidth(tick) < labels_end) UIDrawFreeSmallText(x + 3.0f, top + 1.0f, (Color){ 165, 165, 178, 255 }, "%s", tick);
    }
    BOOL inlane = hovered && mouse.x >= x0 && mouse.x <= x1 && mouse.y >= lanetop && mouse.y <= lanebottom;
    DrawRectangle(x0, lanetop, x1 - x0, SN_LANE, (Color){ 18, 18, 22, 255 });
    #define LANE_RECT(t0, t1, color, label, ...) { \
        float lx0 = fmaxf(TX(t0), x0), lx1 = fminf(TX(t1), x1); \
        if (lx1 >= x0 && lx0 <= x1) { \
            if (lx1 - lx0 < 1.0f) lx1 = lx0 + 1.0f; \
            BOOL lover = inlane && mouse.x >= lx0 - 1.0f && mouse.x <= lx1 + 1.0f; \
            DrawRectangle(lx0, lanetop + 1.0f, lx1 - lx0, SN_LANE - 2.0f, lover ? ColorBrightness(color, 0.3f) : color); \
            if (lx1 - lx0 > UISmallTextWidth(label) + 6.0f) UIDrawFreeSmallText(lx0 + 3.0f, lanetop, (Color){ 225, 225, 232, 255 }, "%s", label); \
            if (lover) UIToolTip(mouse, __VA_ARGS__); \
        } }
    {
        double first = -1.0;
        for (size_t i = 0; i < f->passes.size && i < SNAPSHOT_MAX_PASSES; i++)
            if (f->passes.data[i].timed) { first = f->passes.data[i].start_ms; break; }
        if (first > 0.0) LANE_RECT(0.0, first, MappedColor(SN_SYNC), "acquire", "acquire: %.4f ms (transfer ownership barriers before the first batch)", first);
        size_t i = 0;
        while (i < f->passes.size && i < SNAPSHOT_MAX_PASSES) {
            SnapshotPass* p = &(f->passes.data[i]);
            if (!p->timed) { i++; continue; }
            uint32_t batch = p->batch;
            double b0 = p->start_ms, b1 = p->end_ms;
            size_t count = 0, firstpass = i;
            for (; i < f->passes.size && i < SNAPSHOT_MAX_PASSES && f->passes.data[i].batch == batch; i++) {
                SnapshotPass* q = &(f->passes.data[i]);
                if (!q->timed) continue;
                if (q->start_ms < b0) b0 = q->start_ms;
                if (q->end_ms > b1) b1 = q->end_ms;
                if (q->barrier_before_ms > 0.0) {
                    LANE_RECT(q->start_ms - q->barrier_before_ms, q->start_ms, MappedColor(SN_SYNC), "",
                        "barrier before %s: %.4f ms (earlier work draining, the barrier, then refilling)",
                        s->shaders.data[q->shader].name, q->barrier_before_ms);
                }
                count++;
            }
            Color band = (batch % 2) ? MappedColor(SN_BAND_B) : MappedColor(SN_BAND_A);
            float cx0 = fmaxf(TX(b0), x0), cx1 = fminf(TX(b1), x1);
            if (cx1 > cx0) DrawRectangle(cx0, rowtop, cx1 - cx0, bottom - rowtop, (Color){ band.r, band.g, band.b, 45 });
            char label[16];
            snprintf(label, sizeof(label), "B%u", batch);
            BOOL bandover = inlane && mouse.x >= cx0 && mouse.x <= cx1;
            LANE_RECT(b0, b1, band, label, "batch %u: %u pass%s, %.4f ms", batch, (unsigned)count, count == 1 ? "" : "es", b1 - b0);
            if (bandover && InputButtonPressed(IK_MOUSELEFT)) {
                g_pass = (long)firstpass;
                g_detail_scroll = 0.0f;
            }
        }
        if (f->readback_ms > 0.0)
            LANE_RECT(f->gpu_ms, FrameTotal(f), MappedColor(SN_SYNC), "readback", "readback: %.4f ms (final barrier and copies to the host)", f->readback_ms);
    }
    #undef LANE_RECT
    // batch boundaries
    for (size_t i = 0; i < f->passes.size && i < SNAPSHOT_MAX_PASSES; i++) {
        SnapshotPass* p = &(f->passes.data[i]);
        if (!p->timed || p->index != 0) continue;
        float x = TX(p->start_ms);
        if (x >= x0 && x <= x1) DrawLine(x, rowtop, x, bottom, (Color){ 90, 90, 110, 120 });
    }
    // passes
    BOOL inside = hovered && mouse.x >= x0 && mouse.x <= x1 && mouse.y >= top && mouse.y <= bottom;
    long hit = -1;
    for (size_t i = 0; i < f->passes.size && i < SNAPSHOT_MAX_PASSES; i++) {
        SnapshotPass* p = &(f->passes.data[i]);
        if (!p->timed) continue;
        float bx0 = fmaxf(TX(p->start_ms), x0), bx1 = fminf(TX(p->end_ms), x1);
        if (bx1 < x0 || bx0 > x1) continue;
        if (bx1 - bx0 < 1.0f) bx1 = bx0 + 1.0f;
        float by = rowtop + g_rows[i] * SN_ROW;
        if (by + SN_ROW > bottom + 0.5f) continue;
        const char* name = s->shaders.data[p->shader].name;
        Color c = ShaderColor(name);
        BOOL over = inside && mouse.x >= bx0 && mouse.x <= bx1 && mouse.y >= by && mouse.y < by + SN_ROW;
        if (over) hit = (long)i;
        if ((long)i == g_pass) c = ColorBrightness(c, 0.35f);
        else if (over) c = ColorBrightness(c, 0.18f);
        DrawRectangle(bx0, by + 1.0f, bx1 - bx0, SN_ROW - 2.0f, c);
        if ((long)i == g_pass) DrawRectangleLinesEx((Rectangle){ bx0, by + 1.0f, bx1 - bx0, SN_ROW - 2.0f }, 1.0f, WHITE);
        if (bx1 - bx0 > 28.0f) AnimDrawTextClipped(name, bx0 + 3.0f, by + 1.0f, MINI_LINE_HEIGHT, bx1 - bx0 - 6.0f, (Color){ 20, 20, 24, 255 });
    }
    if (rows * SN_ROW > lanes) UIDrawFreeSmallText(x1 - 150.0f, bottom - SN_ROW, (Color){ 235, 120, 110, 255 }, "+ rows hidden, enlarge panel");

    // interaction (the lane above handles its own hovering and clicks)
    if (inside || inlane) {
        if (hit >= 0) {
            SnapshotPass* p = &(f->passes.data[hit]);
            UIToolTip(mouse, "%s  %.4f ms  (batch %u, dispatch %u)", s->shaders.data[p->shader].name, PassMs(p), p->batch, p->order);
        }
        if (InputButtonPressed(IK_MOUSELEFT) && inside) {
            g_pass = hit;
            g_detail_scroll = 0.0f;
        }
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) {
            if (InputKeyDown(IK_SELECT)) {
                double shift = span * 0.1 * (wheel > 0 ? -1.0 : 1.0);
                g_view0 += shift;
                g_view1 += shift;
            } else {
                double pivot = XT(mouse.x);
                double scale = wheel > 0 ? 0.8 : 1.25;
                g_view0 = pivot - (pivot - g_view0) * scale;
                g_view1 = pivot + (g_view1 - pivot) * scale;
            }
        }
        if (InputButtonPressed(IK_MOUSEMIDDLE) || InputButtonPressed(IK_MOUSERIGHT)) {
            g_panning = TRUE;
            g_pan_x = mouse.x;
        }
    }
    if (g_panning) {
        if (InputButtonDown(IK_MOUSEMIDDLE) || InputButtonDown(IK_MOUSERIGHT)) {
            double shift = (double)(mouse.x - g_pan_x) / (x1 - x0) * span;
            g_view0 -= shift;
            g_view1 -= shift;
            g_pan_x = mouse.x;
        } else {
            g_panning = FALSE;
        }
    }
    if (g_view1 - g_view0 < 1e-5) g_view1 = g_view0 + 1e-5;
    #undef TX
    #undef XT

    // a fit button on the ruler
    UISetCursor(x1 - AnimButtonWidth("Fit"), top - 1.0f);
    if (UIButton("Fit", 0)) g_fit = TRUE;
    return lanebottom + 6.0f;
}

static BOOL DVisible(Details* d) {
    float sy = d->top + d->y - g_detail_scroll;
    return sy >= d->top - 1.0f && sy + SN_ROW <= d->bottom + 1.0f;
}

static float DScreenY(Details* d) {
    return d->top + d->y - g_detail_scroll;
}

static void DLine(Details* d, Color c, const char* fmt, ...) {
    if (DVisible(d)) {
        char buf[512];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        AnimDrawTextClipped(buf, d->x, DScreenY(d), MINI_LINE_HEIGHT, d->width, c);
    }
    d->y += SN_ROW;
}

static void DHeading(Details* d, const char* text) {
    d->y += 4.0f;
    if (DVisible(d)) {
        DrawTextEx(FontAsset(), text, (Vector2){ d->x, DScreenY(d) }, MINI_LINE_HEIGHT, 0, (Color){ 120, 230, 200, 255 });
        float w = UISmallTextWidth(text);
        DrawLine(d->x + w + 8.0f, DScreenY(d) + SN_ROW / 2.0f, d->x + d->width, DScreenY(d) + SN_ROW / 2.0f, (Color){ 60, 60, 72, 255 });
    }
    d->y += SN_ROW;
}

static void DField(Details* d, float keyw, const char* key, const char* fmt, ...) {
    if (DVisible(d)) {
        char buf[512];
        va_list args;
        va_start(args, fmt);
        vsnprintf(buf, sizeof(buf), fmt, args);
        va_end(args);
        AnimDrawTextClipped(key, d->x, DScreenY(d), MINI_LINE_HEIGHT, keyw - 8.0f, (Color){ 160, 160, 172, 255 });
        AnimDrawTextClipped(buf, d->x + keyw, DScreenY(d), MINI_LINE_HEIGHT, d->width - keyw, (Color){ 230, 230, 236, 255 });
    }
    d->y += SN_ROW;
}

static float KeyW(Details* d, float preferred) {
    return fminf(preferred, d->width * 0.45f);
}

static void DFields(Details* d, ARRLIST_SnapshotField* fields, float keyw) {
    for (size_t i = 0; i < fields->size; i++) DField(d, keyw, fields->data[i].key, "%s", fields->data[i].value);
}

static void ShaderStats(Snapshot* s, uint32_t shader, double* avg, double* lo, double* hi, size_t* calls) {
    *avg = 0.0; *lo = 1e30; *hi = 0.0; *calls = 0;
    for (size_t fi = 0; fi < s->frames.size; fi++) {
        SnapshotFrame* f = &(s->frames.data[fi]);
        for (size_t i = 0; i < f->passes.size; i++) {
            SnapshotPass* p = &(f->passes.data[i]);
            if (p->shader != shader || !p->timed) continue;
            double ms = PassMs(p);
            *avg += ms;
            if (ms < *lo) *lo = ms;
            if (ms > *hi) *hi = ms;
            (*calls)++;
        }
    }
    if (*calls) *avg /= (double)*calls;
    else *lo = 0.0;
}

static void DrawPassDetails(Details* d, Snapshot* s, SnapshotFrame* f, SnapshotPass* p) {
    SnapshotShader* sh = &(s->shaders.data[p->shader]);
    char b0[32], b1[32];
    if (DVisible(d)) {
        DrawRectangle(d->x, DScreenY(d) + 3.0f, 12.0f, 12.0f, ShaderColor(sh->name));
        DrawTextEx(FontAsset(), sh->name, (Vector2){ d->x + 18.0f, DScreenY(d) - 1.0f }, LINE_HEIGHT, 0, WHITE);
    }
    d->y += SN_ROW + 4.0f;
    float kw = KeyW(d, 150.0f);
    double ms = PassMs(p);
    DField(d, kw, "GPU time", "%.4f ms  (%.1f%% of the frame)", ms, FrameTotal(f) > 0 ? 100.0 * ms / FrameTotal(f) : 0.0);
    if (p->barrier_before_ms > 0.0)
        DField(d, kw, "Barrier before", "%.4f ms  (earlier work draining, the barrier, then refilling)", p->barrier_before_ms);
    DField(d, kw, "Start / end", "%.4f ms  ->  %.4f ms", p->start_ms, p->end_ms);
    size_t width = BatchWidth(f, p->batch);
    DField(d, kw, "Batch", "%u  (position %u of %u, dispatch %u of %u)", p->batch, p->index + 1, (unsigned)width, p->order + 1, (unsigned)f->passes.size);
    if (width > 1 && !s->serialized) {
        char others[256] = { 0 };
        size_t len = 0;
        for (size_t i = 0; i < f->passes.size; i++) {
            SnapshotPass* o = &(f->passes.data[i]);
            if (o->batch != p->batch || o == p) continue;
            len += snprintf(others + len, len < sizeof(others) ? sizeof(others) - len : 0, "%s%s", len ? ", " : "", s->shaders.data[o->shader].name);
        }
        DField(d, kw, "Overlaps with", "%s", others);
        DLine(d, (Color){ 230, 190, 110, 255 }, "Passes in one batch run together: the end time includes the batch's earlier passes. Capture with 'Separate passes' for exact times.");
    }
    if (!p->timed) DLine(d, (Color){ 235, 120, 110, 255 }, "Not timed: the frame had more than %d dispatches.", SNAPSHOT_MAX_PASSES);
    uint64_t launched = (uint64_t)p->groups * INVOCATION_GROUP_SIZE;
    DField(d, kw, "Threads", "%u of %llu launched (%.1f%% useful)", p->threads, (unsigned long long)launched,
        launched ? 100.0 * p->threads / (double)launched : 0.0);
    DField(d, kw, "Workgroups", "%u x %u threads", p->groups, INVOCATION_GROUP_SIZE);
    if (p->has_invocations) DField(d, kw, "Invocations", "%llu counted by the device", (unsigned long long)p->invocations);
    if (p->push) DField(d, kw, "Push constants", "[%u, %u, %u, %u]", p->constants[0], p->constants[1], p->constants[2], p->constants[3]);
    double avg, lo, hi;
    size_t calls;
    ShaderStats(s, p->shader, &avg, &lo, &hi, &calls);
    DField(d, kw, "Across the capture", "%.4f ms avg, %.4f min, %.4f max over %u dispatches", avg, lo, hi, (unsigned)calls);

    DHeading(d, "Resources");
    for (size_t r = 0; r < sh->resources.size; r++) {
        SnapshotResource* res = &(sh->resources.data[r]);
        static const char* access[] = { "rw", "r", "w" };
        static const char* types[] = { "uniform", "buffer", "image", "sampler" };
        DField(d, KeyW(d, 260.0f), res->name, "%s  %s  %s",
            access[res->access < 3 ? res->access : 0], types[res->type < 4 ? res->type : 1], Bytes(res->bytes, b0, sizeof(b0)));
    }
    DHeading(d, "Compiled pipeline");
    if (sh->stats.size == 0) DLine(d, (Color){ 160, 160, 172, 255 }, "Not reported by this device.");
    else DFields(d, &(sh->stats), KeyW(d, 260.0f));
    (void)b1;
}

static void DrawFrameDetails(Details* d, Snapshot* s, SnapshotFrame* f, BOOL hovered, Vector2 mouse) {
    char b0[32], b1[32];
    float kw = KeyW(d, 150.0f);
    DField(d, kw, "Frame", "%llu  (%u of %u captured)", (unsigned long long)f->frame, (unsigned)(g_frame + 1), (unsigned)s->frames.size);
    double sync = f->acquire_ms + f->barrier_ms + f->readback_ms;
    double busy = FrameTotal(f) - sync;
    DField(d, kw, "GPU time", "%.4f ms  (command buffer start to the end of its readback)", FrameTotal(f));
    DField(d, kw, "Passes running", "%.4f ms  (%.1f%%)", busy > 0.0 ? busy : 0.0, FrameTotal(f) > 0.0 ? 100.0 * busy / FrameTotal(f) : 0.0);
    DField(d, kw, "Synchronization", "%.4f ms  (%.1f%%): %u barriers %.4f ms, acquire %.4f ms, readback %.4f ms",
        sync, FrameTotal(f) > 0.0 ? 100.0 * sync / FrameTotal(f) : 0.0, f->barriers, f->barrier_ms, f->acquire_ms, f->readback_ms);
    if (f->idle_before_ms >= 0.0)
        DField(d, kw, "GPU idle before", "%.4f ms  (%.1f%% of the time since the previous frame finished started)",
            f->idle_before_ms, 100.0 * f->idle_before_ms / fmax(f->idle_before_ms + FrameTotal(f), 1e-9));
    else
        DField(d, kw, "GPU idle before", "unknown (first frame of the capture)");
    DField(d, kw, "CPU", "%.3f ms frame, %.4f ms recording", f->cpu_frame_ms, f->cpu_record_ms);
    DField(d, kw, "Render graph", "%u batches, %u dispatches%s%s", f->batches, (unsigned)f->passes.size,
        f->recompiled ? ", recompiled this frame" : "", f->bvh_rebuild ? ", bvh rebuild" : "");
    DField(d, kw, "Pipeline", "%s at %ux%u, accumulation %llu", f->pathtracing ? "path trace" : "preview", f->width, f->height, (unsigned long long)f->accumulation);
    DField(d, kw, "Scene", "%llu triangles, %llu vertices, %llu splats, %llu meshes, %llu lights, %llu emissives, %llu textures",
        (unsigned long long)f->triangles, (unsigned long long)f->vertices, (unsigned long long)f->splats, (unsigned long long)f->meshes,
        (unsigned long long)f->lights, (unsigned long long)f->emissives, (unsigned long long)f->textures);
    DField(d, kw, "Memory", "%s CPU, %s GPU", Bytes(f->cpu_memory, b0, sizeof(b0)), Bytes(f->gpu_memory, b1, sizeof(b1)));

    DHeading(d, "Shaders across the capture (per frame)");
    size_t n = s->shaders.size;
    double* avg = EZ_ALLOC(n ? n : 1, sizeof(double));
    double* lo = EZ_ALLOC(n ? n : 1, sizeof(double));
    double* hi = EZ_ALLOC(n ? n : 1, sizeof(double));
    double* calls = EZ_ALLOC(n ? n : 1, sizeof(double));
    size_t* order = EZ_ALLOC(n ? n : 1, sizeof(size_t));
    double total = 0.0;
    for (size_t fi = 0; fi < s->frames.size; fi++) total += s->frames.data[fi].gpu_ms;
    for (size_t k = 0; k < n; k++) {
        lo[k] = 1e30;
        order[k] = k;
        for (size_t fi = 0; fi < s->frames.size; fi++) {
            SnapshotFrame* fr = &(s->frames.data[fi]);
            double sum = 0.0;
            BOOL present = FALSE;
            for (size_t i = 0; i < fr->passes.size; i++) {
                if (fr->passes.data[i].shader != k) continue;
                sum += PassMs(&(fr->passes.data[i]));
                calls[k] += 1.0;
                present = TRUE;
            }
            if (!present) continue;
            avg[k] += sum;
            if (sum < lo[k]) lo[k] = sum;
            if (sum > hi[k]) hi[k] = sum;
        }
        if (lo[k] > 1e29) lo[k] = 0.0;
    }
    for (size_t a = 1; a < n; a++) {
        size_t v = order[a], b = a;
        while (b > 0 && avg[order[b - 1]] < avg[v]) { order[b] = order[b - 1]; b--; }
        order[b] = v;
    }
    // columns scale with the space available; the min - max column is dropped when it would not fit
    BOOL range = d->width >= 520.0f;
    float u = d->width / (range ? 100.0f : 78.0f);
    float cx[5] = { 0.0f, 32.0f * u, 42.0f * u, 56.0f * u, (range ? 78.0f : 56.0f) * u };
    float barw = fminf(80.0f, 12.0f * u);
    if (DVisible(d)) {
        const char* heads[5] = { "shader", "calls", "avg ms", "min - max", "share" };
        for (int c = 0; c < 5; c++)
            if (c != 3 || range) UIDrawFreeSmallText(d->x + cx[c], DScreenY(d), (Color){ 160, 160, 172, 255 }, "%s", heads[c]);
    }
    d->y += SN_ROW;
    double frames = s->frames.size ? (double)s->frames.size : 1.0;
    for (size_t r = 0; r < n; r++) {
        size_t k = order[r];
        if (calls[k] == 0.0) continue;
        if (DVisible(d)) {
            float sy = DScreenY(d);
            BOOL over = hovered && mouse.y >= sy && mouse.y < sy + SN_ROW && mouse.x >= d->x && mouse.x <= d->x + d->width;
            if (over) {
                DrawRectangle(d->x - 4.0f, sy, d->width + 8.0f, SN_ROW, (Color){ 40, 40, 50, 255 });
                if (InputButtonPressed(IK_MOUSELEFT)) {
                    for (size_t i = 0; i < f->passes.size; i++) if (f->passes.data[i].shader == k) { g_pass = (long)i; g_detail_scroll = 0.0f; break; }
                }
            }
            DrawRectangle(d->x, sy + 4.0f, 10.0f, 10.0f, ShaderColor(s->shaders.data[k].name));
            AnimDrawTextClipped(s->shaders.data[k].name, d->x + 16.0f, sy, MINI_LINE_HEIGHT, cx[1] - 20.0f, (Color){ 230, 230, 236, 255 });
            Color v = (Color){ 230, 230, 236, 255 };
            UIDrawFreeSmallText(d->x + cx[1], sy, v, "%.1f", calls[k] / frames);
            UIDrawFreeSmallText(d->x + cx[2], sy, v, "%.4f", avg[k] / frames);
            if (range) UIDrawFreeSmallText(d->x + cx[3], sy, v, "%.3f - %.3f", lo[k], hi[k]);
            double share = total > 0.0 ? avg[k] / total : 0.0;
            DrawRectangle(d->x + cx[4], sy + 4.0f, barw, 10.0f, (Color){ 40, 40, 48, 255 });
            DrawRectangle(d->x + cx[4], sy + 4.0f, barw * (float)fmin(share, 1.0), 10.0f, ShaderColor(s->shaders.data[k].name));
            UIDrawFreeSmallText(d->x + cx[4] + barw + 6.0f, sy, v, "%.1f%%", 100.0 * share);
        }
        d->y += SN_ROW;
    }
    EZ_FREE(avg);
    EZ_FREE(lo);
    EZ_FREE(hi);
    EZ_FREE(calls);
    EZ_FREE(order);
    if (!s->serialized) DLine(d, (Color){ 160, 160, 172, 255 }, "Shares add up past 100%% when passes of a batch overlap.");

    DHeading(d, "Device");
    DFields(d, &(s->device), KeyW(d, 170.0f));
    DHeading(d, "Renderer settings");
    DFields(d, &(s->settings), KeyW(d, 170.0f));
}

static void DrawDetails(float x, float y, float w, float bottom, Snapshot* s, BOOL hovered, Vector2 mouse) {
    Details d = { x + 4.0f, 0.0f, y, bottom - 6.0f, w - 18.0f };
    if (d.bottom - d.top < SN_ROW) return;
    DrawRectangle(x, y - 2.0f, w, d.bottom - y + 4.0f, (Color){ 20, 20, 25, 255 });
    d.top += 4.0f;
    SnapshotFrame* f = &(s->frames.data[g_frame]);
    if (g_pass >= 0 && (size_t)g_pass < f->passes.size) DrawPassDetails(&d, s, f, &(f->passes.data[g_pass]));
    else DrawFrameDetails(&d, s, f, hovered, mouse);
    g_detail_height = d.y;
    float visible = d.bottom - d.top;
    BOOL inside = hovered && mouse.y >= y && mouse.y <= d.bottom && mouse.x >= x && mouse.x <= x + w;
    if (inside) {
        float wheel = GetMouseWheelMove();
        if (wheel != 0.0f) g_detail_scroll -= wheel * SN_ROW * 3.0f;
    }
    float maxscroll = fmaxf(g_detail_height - visible, 0.0f);
    if (g_detail_scroll > maxscroll) g_detail_scroll = maxscroll;
    if (g_detail_scroll < 0.0f) g_detail_scroll = 0.0f;
    if (maxscroll > 0.0f) {
        float track = visible;
        float bar = fmaxf(track * visible / g_detail_height, 16.0f);
        float by = d.top + (track - bar) * (g_detail_scroll / maxscroll);
        DrawRectangle(x + w - 5.0f, by, 3.0f, bar, (Color){ 110, 110, 125, 255 });
    }
}

static void DrawSnapshotPanel(float width, float height) {
    Snapshot* s = FrameCaptureCurrent();
    BOOL capturing = FrameCaptureActive();
    if (g_was_capturing && !capturing) {
        g_frame = 0;
        g_pass = -1;
        g_fit = TRUE;
    }
    g_was_capturing = capturing;
    BOOL hovered = AnimPanelHovered("Profiling") && !InputsBlocked();
    Vector2 mouse = AnimPanelMouse();

    float y = DrawControls(width, s);
    if (!s || s->frames.size == 0) {
        return;
    }
    if (g_frame >= s->frames.size) g_frame = s->frames.size - 1;
    if (g_pass >= 0 && (size_t)g_pass >= s->frames.data[g_frame].passes.size) g_pass = -1;

    BOOL wide = width >= 820.0f && height - y < 460.0f;
    if (wide) {
        float left = floorf(width * 0.58f);
        float top = y;
        y = DrawFrameStrip(y, left, s, hovered, mouse);
        DrawTimeline(y, left, fmaxf(height - y - 6.0f, SN_RULER + 2.0f * SN_ROW), s, hovered, mouse);
        DrawDetails(left, top, width - left - 10.0f, height, s, hovered, mouse);
    } else {
        y = DrawFrameStrip(y, width, s, hovered, mouse);
        float tlmax = fmaxf((height - y) * 0.45f, SN_RULER + 3.0f * SN_ROW);
        y = DrawTimeline(y, width, tlmax, s, hovered, mouse);
        DrawDetails(10.0f, y, width - 20.0f, height, s, hovered, mouse);
    }
}

Panel GenerateSnapshotPanel() {
    Panel p = { 0 };
    SetupPanel(&p, "Profiling");
    p.draw = DrawSnapshotPanel;
    p.scrollable = FALSE;
    return p;
}
