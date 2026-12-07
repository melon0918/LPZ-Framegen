/* LPZ Framegen - menu v1.2: desenha o painel inteiro (formas + texto Inter) numa imagem RGBA8 pre-multiplicada.
 * O shader do menu so mistura essa imagem por cima do quadro. O mesmo codigo roda no PC (bench/menu) para a previa.
 * Coordenadas em pixels de uma saida 4K. Puro C, sem dependencias. */
#pragma once
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "menu_font.h"
#include "menu_font_zh.h"

#define MD_MARGIN 60            /* borda transparente em volta do painel (sombra) */
#define MD_PW 1080              /* largura do painel */
#define MD_OW (MD_PW + 2 * MD_MARGIN)
#define MD_OH_MAX 1464          /* altura maxima da imagem */
#define MD_PAD 76               /* margem interna */

enum { MD_HEADER, MD_TOGGLE, MD_VALUE, MD_ACTION, MD_LINK, MD_SECTION, MD_PRESET, MD_DESC, MD_HELP, MD_FOOTER, MD_GAP };
struct md_row {
  uint8_t kind, sel, on;          /* sel: o cursor esta aqui; on: chave ligada */
  int8_t bar_n, bar_k;            /* barra de segmentos (resolucao, nitidez): n segmentos, k aceso; n = 0: sem barra */
  uint8_t dim_value, warn;        /* valor em cinza (atalhos); valor em laranja ("restart") */
  const char *label, *value;      /* HEADER: label = subtitulo, value = versao. PRESET: label = nome, bar_n/bar_k = pontos.
                                   * FOOTER: label = "Close"/"Back", value = texto a direita. GAP: bar_n = altura */
};
struct md_view { int n; struct md_row r[24]; };

/* ---------- pixels (pre-multiplicado, empacotado R | G<<8 | B<<16 | A<<24) ---------- */
static uint32_t *g_md_buf; static int g_md_w, g_md_h;
static int g_md_compact;   /* (0025) */
static inline void md_px(int x, int y, float r, float g, float b, float a) {   /* "over" com cor nao pre-multiplicada */
  if ((unsigned)x >= (unsigned)g_md_w || (unsigned)y >= (unsigned)g_md_h || a <= 0.0f) return;
  if (a > 1.0f) a = 1.0f;
  uint32_t *p = &g_md_buf[y * g_md_w + x], d = *p;
  float dr = (d & 255) / 255.0f, dg = ((d >> 8) & 255) / 255.0f, db = ((d >> 16) & 255) / 255.0f, da = (d >> 24) / 255.0f;
  float k = 1.0f - a;
  dr = r * a + dr * k; dg = g * a + dg * k; db = b * a + db * k; da = a + da * k;
  *p = (uint32_t)(dr * 255.0f + 0.5f) | (uint32_t)(dg * 255.0f + 0.5f) << 8 | (uint32_t)(db * 255.0f + 0.5f) << 16 | (uint32_t)(da * 255.0f + 0.5f) << 24;
}
static inline float md_clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
/* distancia ate um retangulo arredondado (negativa dentro) */
static float md_sd_rrect(float px, float py, float x0, float y0, float x1, float y1, float rad) {
  float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f, hx = (x1 - x0) * 0.5f - rad, hy = (y1 - y0) * 0.5f - rad;
  float qx = fabsf(px - cx) - hx, qy = fabsf(py - cy) - hy;
  float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
  float in = qx > qy ? qx : qy; if (in > 0) in = 0;
  return sqrtf(ox * ox + oy * oy) + in - rad;
}
static void md_rrect(float x0, float y0, float x1, float y1, float rad, float r, float g, float b, float a) {
  for (int y = (int)y0 - 1; y <= (int)y1 + 1; y++) for (int x = (int)x0 - 1; x <= (int)x1 + 1; x++) {
    float d = md_sd_rrect(x + 0.5f, y + 0.5f, x0, y0, x1, y1, rad);
    md_px(x, y, r, g, b, a * md_clamp01(0.5f - d));
  }
}
static void md_rrect_stroke(float x0, float y0, float x1, float y1, float rad, float w, float r, float g, float b, float a) {
  for (int y = (int)y0 - 2; y <= (int)y1 + 2; y++) for (int x = (int)x0 - 2; x <= (int)x1 + 2; x++) {
    float d = fabsf(md_sd_rrect(x + 0.5f, y + 0.5f, x0, y0, x1, y1, rad)) - w * 0.5f;
    md_px(x, y, r, g, b, a * md_clamp01(0.5f - d));
  }
}
static void md_shadow(float x0, float y0, float x1, float y1, float rad, float blur, float a) {
  for (int y = (int)(y0 - blur); y <= (int)(y1 + blur); y++) for (int x = (int)(x0 - blur); x <= (int)(x1 + blur); x++) {
    float d = md_sd_rrect(x + 0.5f, y + 0.5f, x0, y0, x1, y1, rad);
    if (d < 0) continue;
    float t = 1.0f - md_clamp01(d / blur); md_px(x, y, 0, 0, 0, a * t * t);
  }
}
static void md_line(float ax, float ay, float bx, float by, float w, float r, float g, float b, float a) {   /* segmento grosso */
  float x0 = (ax < bx ? ax : bx) - w, x1 = (ax > bx ? ax : bx) + w, y0 = (ay < by ? ay : by) - w, y1 = (ay > by ? ay : by) + w;
  float vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy;
  for (int y = (int)y0; y <= (int)y1; y++) for (int x = (int)x0; x <= (int)x1; x++) {
    float px = x + 0.5f - ax, py = y + 0.5f - ay, t = l2 > 0 ? md_clamp01((px * vx + py * vy) / l2) : 0;
    float dx = px - vx * t, dy = py - vy * t, d = sqrtf(dx * dx + dy * dy) - w * 0.5f;
    md_px(x, y, r, g, b, a * md_clamp01(0.5f - d));
  }
}
/* ---------- texto (ASCII Inter + UTF-8 CJK bitmap fallback) ---------- */
static uint32_t md_utf8_next(const char **p) {
  const uint8_t *s = (const uint8_t *)*p;
  uint8_t c = *s;
  if (!c) return 0;
  if (c < 0x80) { *p = (const char *)(s + 1); return c; }
  if ((c & 0xe0) == 0xc0 && s[1]) { *p = (const char *)(s + 2); return ((uint32_t)(c & 0x1f) << 6) | (s[1] & 0x3f); }
  if ((c & 0xf0) == 0xe0 && s[1] && s[2]) { *p = (const char *)(s + 3); return ((uint32_t)(c & 0x0f) << 12) | ((uint32_t)(s[1] & 0x3f) << 6) | (s[2] & 0x3f); }
  if ((c & 0xf8) == 0xf0 && s[1] && s[2] && s[3]) { *p = (const char *)(s + 4); return ((uint32_t)(c & 0x07) << 18) | ((uint32_t)(s[1] & 0x3f) << 12) | ((uint32_t)(s[2] & 0x3f) << 6) | (s[3] & 0x3f); }
  *p = (const char *)(s + 1);
  return '?';
}
static int md_text_w(const struct mf_font *f, const char *s) {
  int w = 0;
  while (*s) {
    uint32_t cp = md_utf8_next(&s);
    if (cp >= MF_FIRST && cp <= MF_LAST) w += f->g[cp - MF_FIRST].adv;
    else {
      const struct mf_glyph *zg = mf_zh_find(f->size, cp);
      if (zg) w += zg->adv;
    }
  }
  return w;
}
/* align: 0 esquerda, 1 direita (x = borda direita), 2 centro. y = linha de base */
static int md_text(const struct mf_font *f, int x, int y, const char *s, int align, float r, float g, float b, float a) {
  int w = md_text_w(f, s);
  if (align == 1) x -= w; else if (align == 2) x -= w / 2;
  while (*s) {
    uint32_t cp = md_utf8_next(&s);
    const struct mf_glyph *gl = NULL;
    const uint8_t *data = MF_DATA;
    if (cp >= MF_FIRST && cp <= MF_LAST) gl = &f->g[cp - MF_FIRST];
    else { gl = mf_zh_find(f->size, cp); data = MF_ZH_DATA; }
    if (!gl) continue;
    for (int j = 0; j < gl->h; j++) for (int i = 0; i < gl->w; i++) {
      uint8_t cov = data[gl->off + j * gl->w + i];
      if (cov) md_px(x + gl->bx + i, y + gl->by + j, r, g, b, a * cov / 255.0f);
    }
    x += gl->adv;
  }
  return w;
}
/* linha de base para um texto centrado verticalmente em yc */
static int md_base(const struct mf_font *f, int yc) { return yc + (f->ascent - f->descent) / 2 - f->descent / 6; }

/* ---------- cores ---------- */
#define C_WHITE 0.957f, 0.965f, 0.980f
#define C_TXT   0.870f, 0.886f, 0.918f
#define C_DIM   0.541f, 0.580f, 0.651f
#define C_FAINT 0.376f, 0.408f, 0.471f
#define C_ACC   0.282f, 0.627f, 1.000f
#define C_ACC_D 0.157f, 0.361f, 0.667f
#define C_GREEN 0.251f, 0.839f, 0.471f
#define C_OFF   0.259f, 0.282f, 0.337f
#define C_WARN  1.000f, 0.700f, 0.300f

static void md_toggle(int xr, int yc, int on) {
  int w = 112, h = 58;
  if (on) md_rrect(xr - w, yc - h / 2, xr, yc + h / 2, h / 2, C_GREEN, 1); else md_rrect(xr - w, yc - h / 2, xr, yc + h / 2, h / 2, C_OFF, 1);
  float kx = on ? xr - h / 2 : xr - w + h / 2;
  md_rrect(kx - 23, yc - 23, kx + 23, yc + 23, 23, 1, 1, 1, 1);
}
static void md_focus(float x0, float y0, float x1, float y1, float rad) { md_rrect_stroke(x0, y0, x1, y1, rad, 5, 1, 1, 1, 0.92f); }
static void md_chevron(float x, float yc, int dir, float r, float g, float b, float a) {   /* dir: +1 ">" , -1 "<" */
  md_line(x - 7 * dir, yc - 15, x + 7 * dir, yc, 6, r, g, b, a); md_line(x + 7 * dir, yc, x - 7 * dir, yc + 15, 6, r, g, b, a);
}
static void md_key(int x, int y, int cross) {   /* botao do controle: X ou circulo, dentro de um circulo */
  md_rrect_stroke(x, y, x + 52, y + 52, 26, 4, 0.82f, 0.84f, 0.87f, 1);
  if (cross) { md_line(x + 18, y + 18, x + 34, y + 34, 5, C_WHITE, 1); md_line(x + 34, y + 18, x + 18, y + 34, 5, C_WHITE, 1); }
  else md_rrect_stroke(x + 15, y + 15, x + 37, y + 37, 11, 4, C_WHITE, 1);
}
static void md_segs(int right, int yc, int n, int k, int w) {
  for (int i = 0; i < n; i++) {
    int sx = right - (n - i) * (w + 12);
    if (i <= k) md_rrect(sx, yc - 7, sx + w, yc + 7, 7, C_ACC, 1); else md_rrect(sx, yc - 7, sx + w, yc + 7, 7, C_OFF, 1);
  }
}
/* altura de cada tipo de linha */
static int md_row_h(const struct md_row *r) {
  switch (r->kind) {
    case MD_HEADER: return r->on ? 130 : 230;   /* (0026) on = cabecalho baixo (paginas internas) */ case MD_SECTION: return 64; case MD_PRESET: return 200; case MD_DESC: return 48;
    case MD_HELP: return 64; case MD_FOOTER: return 110; case MD_GAP: return r->bar_n; default: return g_md_compact > 1 ? 72 : g_md_compact ? 80 : 100;
  }
}
/* desenha a vista inteira; devolve a altura usada da imagem (painel + margens) */
static int md_render(uint32_t *buf, int w, int h, const struct md_view *v) {
  g_md_buf = buf; g_md_w = w; g_md_h = h;
  g_md_compact = 0;   /* (0025) pagina que nao cabe: linhas de opcao com 88 px */
  int ph = 0; for (int i = 0; i < v->n; i++) ph += md_row_h(&v->r[i]);
  if (ph + 70 > h - 2 * MD_MARGIN) { g_md_compact = 1; ph = 0; for (int i = 0; i < v->n; i++) ph += md_row_h(&v->r[i]); }
  if (ph + 70 > h - 2 * MD_MARGIN) { g_md_compact = 2; ph = 0; for (int i = 0; i < v->n; i++) ph += md_row_h(&v->r[i]); }   /* (1440p) uma linha a mais em More settings: 72 px */
  ph += 70;                                                   /* folga embaixo */
  if (ph > h - 2 * MD_MARGIN) ph = h - 2 * MD_MARGIN;
  float X0 = MD_MARGIN, Y0 = MD_MARGIN, X1 = X0 + MD_PW, Y1 = Y0 + ph;
  /* (0031) o fundo (sombra, painel, brilho, borda) so muda com a altura da pagina: desenha uma vez e copia */
  static uint32_t base[MD_OW * MD_OH_MAX]; static int base_ph = -1;
  int cache = w == MD_OW && h == MD_OH_MAX;
  if (cache && base_ph == ph) memcpy(buf, base, sizeof base);
  else {
  memset(buf, 0, (size_t)w * h * 4);
  md_shadow(X0 + 8, Y0 + 24, X1 + 8, Y1 + 24, 52, 50, 0.55f);
  md_rrect(X0, Y0, X1, Y1, 52, 0.047f, 0.059f, 0.094f, 0.95f);   /* painel */
  for (int y = (int)Y0; y < (int)Y0 + 300; y++)               /* brilho suave no topo */
    for (int x = (int)X0; x < (int)X1; x++) if (md_sd_rrect(x + 0.5f, y + 0.5f, X0, Y0, X1, Y1, 52) < 0) md_px(x, y, 0.24f, 0.39f, 0.71f, 0.10f * (1.0f - (y - Y0) / 300.0f));
  md_rrect_stroke(X0, Y0, X1, Y1, 52, 3, 1, 1, 1, 0.13f);
  if (cache) { memcpy(base, buf, sizeof base); base_ph = ph; }
  }
  int x = (int)X0 + MD_PAD, xr = (int)X1 - MD_PAD, y = (int)Y0 + 40;
  for (int i = 0; i < v->n; i++) {
    const struct md_row *r = &v->r[i]; int rh = md_row_h(r), yc = y + rh / 2;
    switch (r->kind) {
    case MD_HEADER: {
      int tx = x + md_text(&F_TITLE_B, x, y + 92, "LPZ", 0, C_ACC, 1) + 18;
      md_text(&F_TITLE_S, tx, y + 92, r->on && r->label ? r->label : "补帧菜单", 0, C_WHITE, 1);   /* (0026) pagina interna: "LPZ 更多设置" */
      if (r->value) {
        int vw = md_text_w(&F_VER, r->value) + 48;
        md_rrect(xr - vw, y + 36, xr, y + 92, 28, C_ACC, 0.28f); md_rrect_stroke(xr - vw, y + 36, xr, y + 92, 28, 2, C_ACC, 0.75f);
        md_text(&F_VER, xr - vw / 2, y + 75, r->value, 2, C_WHITE, 1);
      }
      if (r->label && !r->on) md_text(&F_DESC, x, y + 150, r->label, 0, C_DIM, 1);
    } break;
    case MD_SECTION: md_text(&F_SMALL, x, yc + 10, r->label, 0, C_FAINT, 1); break;
    case MD_TOGGLE: case MD_VALUE: case MD_ACTION: case MD_LINK: {
      if (r->sel) { int hh = g_md_compact > 1 ? 34 : g_md_compact ? 38 : 46; md_rrect(x - 30, yc - hh, xr + 30, yc + hh, 30, C_ACC, 0.22f); md_focus(x - 30, yc - hh, xr + 30, yc + hh, 30); }
      md_text(&F_LABEL, x, md_base(&F_LABEL, yc), r->label, 0, C_WHITE, 1);
      int vr = xr;
      if (r->kind == MD_TOGGLE) md_toggle(xr, yc, r->on);
      else if (r->kind == MD_LINK) md_chevron(xr - 10, yc, 1, C_DIM, 1);
      else if (r->kind == MD_VALUE && r->value) {
        if (r->sel) { md_chevron(xr - 8, yc, 1, C_WHITE, 1); vr = xr - 40; }
        int vw;
        if (r->warn) vw = md_text(&F_VALUE, vr, md_base(&F_VALUE, yc), r->value, 1, C_WARN, 1);
        else if (r->dim_value) vw = md_text(&F_VALUE, vr, md_base(&F_VALUE, yc), r->value, 1, C_DIM, 1);
        else vw = md_text(&F_VALUE, vr, md_base(&F_VALUE, yc), r->value, 1, C_TXT, 1);
        if (r->sel) md_chevron(vr - vw - 30, yc, -1, C_WHITE, 1);
        if (r->bar_n > 0) md_segs(vr - vw - (r->sel ? 70 : 34), yc, r->bar_n, r->bar_k, r->bar_n > 4 ? 34 : 70);
      }
    } break;
    case MD_PRESET: {
      int ch = 130, py = y + 10;
      md_rrect(x, py, xr, py + ch, 34, C_ACC_D, 1);
      if (r->sel) md_focus(x - 8, py - 8, xr + 8, py + ch + 8, 40);
      md_text(&F_BIG, (x + xr) / 2, md_base(&F_BIG, py + ch / 2), r->label, 2, C_WHITE, 1);
      md_chevron(x + 44, py + ch / 2, -1, C_WHITE, r->sel ? 1.0f : 0.55f);
      md_chevron(xr - 44, py + ch / 2, 1, C_WHITE, r->sel ? 1.0f : 0.55f);
      int n = r->bar_n, k = r->bar_k, cx0 = (x + xr) / 2 - (n - 1) * 18;
      for (int j = 0; j < n; j++) {
        float rr = j == k ? 9 : 7, cxj = cx0 + j * 36, cy = py + ch + 34;
        if (j == k) md_rrect(cxj - rr, cy - rr, cxj + rr, cy + rr, rr, C_ACC, 1); else md_rrect(cxj - rr, cy - rr, cxj + rr, cy + rr, rr, 0.35f, 0.38f, 0.44f, 1);
      }
    } break;
    case MD_DESC: md_text(&F_DESC, x, md_base(&F_DESC, yc), r->label, 0, C_DIM, 1); break;
    case MD_HELP:
      if (r->warn) md_text(&F_KEYS, x, md_base(&F_KEYS, yc), r->label, 0, C_WARN, 1);
      else md_text(&F_KEYS, x, md_base(&F_KEYS, yc), r->label, 0, C_DIM, 1);
      break;
    case MD_FOOTER: {
      int ky = (int)Y1 - 120, kx = x;
      md_key(kx, ky, 1); kx += 70; kx += md_text(&F_KEYS, kx, md_base(&F_KEYS, ky + 26), "确认", 0, C_DIM, 1) + 54;
      md_key(kx, ky, 0); kx += 70; md_text(&F_KEYS, kx, md_base(&F_KEYS, ky + 26), r->label ? r->label : "关闭", 0, C_DIM, 1);
      if (r->value) md_text(&F_KEYS, xr, md_base(&F_KEYS, ky + 26), r->value, 1, C_FAINT, 1);
    } break;
    default: break;
    }
    y += rh;
  }
  return ph + 2 * MD_MARGIN;
}
