/* (06/12) resolucao que o PS5 manda para a TV, para o "Output resolution: Auto".
 * sceVideoOutGetResolutionStatus diz sempre 3840x2160 (HARDWARE_FINDINGS 2026-10-10), mas o log do sistema (kern.msgbuf,
 * lido sem consumir) tem as linhas do ShellUI e do AvControl a cada troca de modo / abertura de jogo:
 *   "VideoOutStatus : res=(1920,1080) freq=59.94006"      (ShellUI)
 *   "port:HDMI 1080P_5994 ..." / "1440P_11988" / "3840_2160P_5994"   (AvControl)
 * Vale a ultima linha do buffer. O buffer e circular (128 KiB): a ultima resposta achada fica em /data/lpz/tv_res.txt
 * para quando a linha ja tiver saido dele. Retorna a altura (2160, 1440, 1080, 720) ou 0 = nao sei. */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#define TV_RES_CACHE "/data/lpz/tv_res.txt"
static int tv_res_parse_line(const char *l) {
  const char *p = strstr(l, "VideoOutStatus : res=(");
  if (p) { int w = 0, h = 0; if (sscanf(p + 22, "%d,%d", &w, &h) == 2 && h >= 480 && h <= 4320) return h; return 0; }
  p = strstr(l, "port:HDMI ");
  if (p) { p += 10;
    if (!strncmp(p, "3840_2160P", 10) || !strncmp(p, "4096_2160P", 10) || !strncmp(p, "2160P", 5)) return 2160;
    if (!strncmp(p, "1440P", 5) || !strncmp(p, "2560_1440P", 10)) return 1440;
    if (!strncmp(p, "1080P", 5) || !strncmp(p, "1080I", 5) || !strncmp(p, "1920_1080P", 10)) return 1080;
    if (!strncmp(p, "720P", 4) || !strncmp(p, "480P", 4) || !strncmp(p, "576P", 4)) return 720;
  }
  return 0;
}
/* src: 1 = log do sistema agora, 2 = guardado de antes, 0 = nada */
static int tv_res_detect(int *src) {
  int res = 0; if (src) *src = 0;
  size_t n = 0;
  if (!sysctlbyname("kern.msgbuf", 0, &n, 0, 0) && n && n < (8u << 20)) {
    size_t m = n + 4096; char *b = malloc(m + 1);
    if (b && !sysctlbyname("kern.msgbuf", b, &m, 0, 0)) {
      b[m < n + 4096 ? m : n + 4095] = 0;
      for (char *l = b; l && *l; ) { char *e = strchr(l, '\n'); if (e) *e = 0; int r = tv_res_parse_line(l); if (r) res = r; l = e ? e + 1 : 0; }
    }
    free(b);
  }
  if (res) { if (src) *src = 1; FILE *f = fopen(TV_RES_CACHE, "w"); if (f) { fprintf(f, "%d\n", res); fclose(f); } return res; }
  FILE *f = fopen(TV_RES_CACHE, "r");
  if (f) { if (fscanf(f, "%d", &res) != 1 || (res != 2160 && res != 1440 && res != 1080 && res != 720)) res = 0; fclose(f); }
  if (res && src) *src = 2;
  return res;
}
/* Auto: a saida do LPZ para a resolucao da TV (720p fica com a menor que o LPZ tem, 1080p) */
static int tv_res_to_saida(int res) { return res == 1440 ? 1440 : (res == 1080 || res == 720) ? 1080 : 0; }
