#include "modules/ampere/renderer.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>

/* Fixed appearance — the 'ampere' theme with the user's loaded overrides
 * (green zone #1DACC6). Baked in per spec: no config surface. */
#define GAUGE_GREEN   0.1137, 0.6745, 0.7765 /* #1DACC6 */
#define GAUGE_YELLOW  0.8980, 0.6471, 0.0392 /* #E5A50A */
#define GAUGE_RED     0.6471, 0.1137, 0.1765 /* #A51D2D */
#define NEEDLE_RGBA   1.0, 1.0, 1.0, 1.0
#define LABEL_RGBA    0.9098, 0.9098, 0.9098 /* #e8e8e8 */
#define HALO_RGBA     0.0470, 0.0470, 0.0627, 0.6
#define PIVOT_RGBA    0.8627, 0.8627, 0.8627 /* #dcdcdc */

static void stroke_zone(cairo_t *cr, double cx, double py, double radius,
                        double a0, double a1, double r, double g, double b) {
  cairo_set_source_rgb(cr, r, g, b);
  cairo_arc(cr, cx, py, radius, a0, a1);
  cairo_stroke(cr);
}

static void draw_halo_text(cairo_t *cr, double x, double y, const char *text,
                           double th, double r, double g, double b, double a) {
  cairo_set_source_rgba(cr, r, g, b, a);
  for (int i = 0; i < 8; i++) {
    const double ang = i * M_PI / 4.0;
    cairo_move_to(cr, x + cos(ang) * th, y + sin(ang) * th);
    cairo_show_text(cr, text);
  }
}

/* Symbolic icon paths. cairo_stroke() clears the current path, so each pass
 * re-issues its path via the builder. */
typedef void (*IconPathFn)(cairo_t *cr, double cx, double cy, double size);

/* Stroke the glyph with the same 8-offset dark halo the text labels used
 * (thin and crisp at small sizes), then the light glyph on top. */
static void icon_stroke_halo(cairo_t *cr, IconPathFn add, double cx, double cy,
                             double size) {
  const double th = 1.0;
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_width(cr, 1.0);
  cairo_set_source_rgba(cr, HALO_RGBA);
  for (int i = 0; i < 8; i++) {
    const double ang = i * M_PI / 4.0;
    add(cr, cx + cos(ang) * th, cy + sin(ang) * th, size);
    cairo_stroke(cr);
  }
  add(cr, cx, cy, size);
  cairo_set_source_rgb(cr, LABEL_RGBA);
  cairo_stroke(cr);
}

/* CPU chip: square body, 3 pins per side. */
static void cpu_icon_path(cairo_t *cr, double cx, double cy, double s) {
  const double p = s * 0.42;
  const double pin = s * 0.30;
  const double d = p * 0.6;
  cairo_new_path(cr);
  cairo_rectangle(cr, cx - p, cy - p, 2 * p, 2 * p);
  for (int i = -1; i <= 1; i++) {
    const double o = i * d;
    cairo_move_to(cr, cx - p - 0.5, cy + o);
    cairo_line_to(cr, cx - p - pin - 0.5, cy + o);
    cairo_move_to(cr, cx + p + 0.5, cy + o);
    cairo_line_to(cr, cx + p + pin + 0.5, cy + o);
    cairo_move_to(cr, cx + o, cy - p - 0.5);
    cairo_line_to(cr, cx + o, cy - p - pin - 0.5);
    cairo_move_to(cr, cx + o, cy + p + 0.5);
    cairo_line_to(cr, cx + o, cy + p + pin + 0.5);
  }
}

/* RAM stick: horizontal bar with 3 chip marks inside. */
static void mem_icon_path(cairo_t *cr, double cx, double cy, double wpx) {
  const double hgt = wpx * 0.62;
  cairo_new_path(cr);
  cairo_rectangle(cr, cx - wpx / 2.0, cy - hgt / 2.0, wpx, hgt);
  for (int i = 0; i < 3; i++) {
    const double x = cx - wpx / 2.0 + wpx * (0.30 + 0.20 * i);
    cairo_move_to(cr, x, cy - hgt * 0.22);
    cairo_line_to(cr, x, cy + hgt * 0.22);
  }
}

void ampere_draw_gauge(cairo_t *cr, int w, int h, double level, const char *label) {
  if (level < 0) level = 0;
  if (level > 1) level = 1;

  const double cx = w / 2.0;
  const double py = h - 2;
  const double arc_width = fmax(4.0, w * 0.12);
  const double radius = fmax(6.0, fmin(w / 2.0 - 2, py - arc_width / 2 - 2));
  const double needle_len = radius - arc_width / 2 - 1;

  /* Zones: green 0..0.70, yellow 0.70..0.87, red 0.87..1 */
  cairo_set_line_width(cr, arc_width);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
  stroke_zone(cr, cx, py, radius, M_PI + 0.0 * M_PI, M_PI + 0.70 * M_PI,
              GAUGE_GREEN);
  stroke_zone(cr, cx, py, radius, M_PI + 0.70 * M_PI, M_PI + 0.87 * M_PI,
              GAUGE_YELLOW);
  stroke_zone(cr, cx, py, radius, M_PI + 0.87 * M_PI, M_PI + 1.0 * M_PI,
              GAUGE_RED);

  /* Symbolic icon centered just above the pivot, drawn BEFORE the needle so
   * the needle stays crisp on top. "CPU" → chip glyph, anything else → RAM
   * stick. (Ticks and 0/50/100 numerals are off per the loaded settings.) */
  const double pivot_r = fmax(1.5, w * 0.04);
  {
    const double ic = fmax(4.0, w * 0.11);
    const double cy = py - pivot_r - 1.0 - ic * 0.5;
    if (label && label[0] == 'C' && label[1] == 'P' && label[2] == 'U')
      icon_stroke_halo(cr, cpu_icon_path, cx, cy, ic);
    else
      icon_stroke_halo(cr, mem_icon_path, cx, cy, ic * 1.5);
  }

  /* Needle with halo */
  const double nw = fmax(2.0, w * 0.055);
  const double a = M_PI + level * M_PI;
  const double nx = cx + needle_len * cos(a);
  const double ny = py + needle_len * sin(a);
  const double halo_w = fmax(1.0, nw * 0.5);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_source_rgba(cr, HALO_RGBA);
  cairo_set_line_width(cr, nw + halo_w * 2);
  cairo_move_to(cr, cx, py);
  cairo_line_to(cr, nx, ny);
  cairo_stroke(cr);
  cairo_set_source_rgba(cr, NEEDLE_RGBA);
  cairo_set_line_width(cr, nw);
  cairo_move_to(cr, cx, py);
  cairo_line_to(cr, nx, ny);
  cairo_stroke(cr);

  /* Pivot */
  cairo_set_source_rgb(cr, PIVOT_RGBA);
  cairo_arc(cr, cx, py, pivot_r, 0, 2 * M_PI);
  cairo_fill(cr);
}

void ampere_draw_thermo(cairo_t *cr, int w, int h, double level, double temp_c,
                        double temp_max_c) {
  if (level < 0) level = 0;
  if (level > 1) level = 1;

  const double cy = h / 2.0;
  const double r = fmax(6.0, fmin(w - 12, floor(h / 2.0) - 3));
  const double arc_width = fmax(3.0, lround(r * 0.45));
  const double cx = r + arc_width / 2.0 + 1;
  const double a0 = M_PI / 2.0;
  const double span = M_PI;
  const double green_end = a0 + span * 0.35;
  const double yellow_end = a0 + span * 0.70;

  /* Zones: cold->hot from bottom-left (cold) clockwise to top (hot) */
  cairo_set_line_width(cr, arc_width);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
  stroke_zone(cr, cx, cy, r, a0, green_end, GAUGE_GREEN);
  stroke_zone(cr, cx, cy, r, green_end, yellow_end, GAUGE_YELLOW);
  stroke_zone(cr, cx, cy, r, yellow_end, a0 + span, GAUGE_RED);

  /* No needle on the thermometer (by design): the colored arc + °C readout
   * carry the value. `level` is accepted for API stability but unused. */
  (void)level;

  /* °C readout in the open right half; hidden when sensor unreadable */
  if (temp_c >= 0) {
    double shown = temp_c;
    if (shown > temp_max_c) shown = temp_max_c;
    char text[16];
    snprintf(text, sizeof(text), "%lld°", (long long)llround(shown));
    const double right_space = (w - 1) - cx;
    int fs = (int)lround(h * 0.40);
    if (fs < 9) fs = 9;
    cairo_set_font_size(cr, fs);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    while (ext.width > right_space && fs > 8) {
      fs -= 1;
      cairo_set_font_size(cr, fs);
      cairo_text_extents(cr, text, &ext);
    }
    const double lx = cx + right_space / 2.0 - ext.width / 2.0;
    const double ly = cy + ext.height / 3.0;
    const double th = fmax(1.0, ceil(fs * 0.12));
    draw_halo_text(cr, lx, ly, text, th, HALO_RGBA);
    cairo_set_source_rgb(cr, LABEL_RGBA);
    cairo_move_to(cr, lx, ly);
    cairo_show_text(cr, text);
  }
}
