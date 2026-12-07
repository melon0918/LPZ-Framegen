/* Menoli mihawk - injetor do MihawkGen no jogo.
 * MODE=1 (foto): roda a rede uma vez e salva em /data/lpz/mh/ as entradas (960x540), o quadro
 *                gerado (1920x1080) e o fluxo/mascara do ultimo bloco, para comparar com o PC.
 * MODE=2 (ao vivo): frame gen na tela por DUR segundos.
 * Log: /data/lpz/LPZ_LOG.txt (0036: o mesmo do launcher e do boot3) */
#include <signal.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#include "../shared/lpz_notify.h"
#include "../shared/shell_flags.h"
#include "../shared/texture_cache.h"
#include "../shared/pad_chain.h"
static struct lpz_shell_flags shell;
static uint32_t game_app_id;
static int is_reattach;
static int detach_pending, scan_interrupted;
static struct lpz_shell_state detach_state;
static void close_shell_flags(void) { lpz_shell_close(&shell); }
static int can_attach(void) {
  struct lpz_shell_state state = lpz_shell_read(&shell);
  return lpz_shell_working(state) && lpz_shell_focused(state, game_app_id);
}
static void notify_framegen(const char *msg);
#include "state.h"
#include "../shared/vi_guard.h"   /* (0038) convivencia com o VI-Patch (do Kuri - LPZ) */
#include "../shared/ehcave.h"    /* (0038) o blob vive no fim do .eh_frame do jogo */
static uint64_t g_blob_addr;
#define MH_BLOB_ADDR g_blob_addr
#include "pipe.h"
#include "blob_bin.h"
#include "blob_off.h"
#include "font_bin.h"
#include "overlay_k.h"   /* (0019) contador de FPS novo */
#include "overlay_k_1440.h"   /* (1440p) o mesmo contador em 2/3 (overlay.comp -DOVS) */
#include "overlay_k_1080.h"   /* (1080p) o mesmo contador em 1/2 */
#include "guard_k.h"     /* (0021) Guard com o HUD que muda a 60 FPS */
#include "guard_k_1440.h" /* (1440p) o mesmo Guard compilado para a saida 2560x1440 */
#include "guard_k_1080.h" /* (1080p) o mesmo Guard compilado para a saida 1920x1080 */
#ifndef MODE
#define MODE 1
#endif
#define DUR 30
#ifndef NPASS_FOTO
#define NPASS_FOTO 99
#endif
_Static_assert(MP_OFF_STREAM == MH_OFF_STREAM, "stream");
extern const unsigned char WEIGHTS[];
extern const unsigned int WEIGHTS_LEN;

typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2.1"
#endif
static void notify(const char *msg) {
  char mv[300]; if (!strncmp(msg, "LPZ Framegen", 12)) { snprintf(mv, sizeof mv, "LPZ Framegen " LPZ_VERSION "%s", msg + 12); msg = mv; }   /* versao em toda notificacao */
  lpz_notify(msg);
}
/* (correcao 0007) kernel panic ao fechar o jogo: toda copia de/para a memoria do jogo (laco, menu e pagina web) confere
 * antes se o processo esta saindo. Pelo sysctl (o layout do inicio do kinfo_proc e o mesmo em todo firmware), sem offsets
 * de kernel. No primeiro sinal o pid fica marcado e nada mais toca nele. */
#include <errno.h>
#ifndef P_WEXIT
#define P_WEXIT 0x02000   /* sys/proc.h: saindo */
#endif
#ifndef SZOMB
#define SZOMB 5           /* sys/proc.h: zumbi */
#endif
#ifndef SSTOP
#define SSTOP 4           /* sys/proc.h: parado ou suspenso */
#endif
#ifndef P_STOPPED
#define P_STOPPED (0x20000 | 0x40000 | 0x80000)   /* sys/proc.h: P_STOPPED_SIG | _TRACE | _SINGLE */
#endif
static pid_t g_gone_pid;
static int g_game_paused, g_last_stat, g_self_stop; static long g_last_flag;   /* g_self_stop: o proprio injetor congelou o jogo */
/* 0 = rodando, 1 = parado/suspenso (0008: modo de repouso; espera sem tocar), 2 = saindo ou fechou (0007) */
static int game_state(pid_t pid) {
  if (pid <= 0) return 0;
  static union { struct kinfo_proc ki; char raw[4096]; } u; size_t sz = sizeof u;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  if (sysctl(mib, 4, &u, &sz, NULL, 0)) return errno == ESRCH ? 2 : 0;   /* sumiu: saindo; outro erro: nao bloqueia */
  if (sz < __builtin_offsetof(struct kinfo_proc, ki_stat) + 1) return 0;
  g_last_stat = u.ki.ki_stat; g_last_flag = u.ki.ki_flag;
  if ((u.ki.ki_flag & P_WEXIT) || u.ki.ki_stat == SZOMB) return 2;
  if (u.ki.ki_stat == SSTOP || (u.ki.ki_flag & P_STOPPED)) return 1;
  return 0;
}
static int game_blocked(pid_t pid) {   /* -1 = nao tocar agora */
  if (pid == g_gone_pid) return 1;
  int st = game_state(pid);
  if (st == 2) { g_gone_pid = pid; return 1; }
  if (st == 1 && !g_self_stop) { g_game_paused = 1; return 1; }
  return 0;
}
static int lpz_copyin(pid_t pid, const void *b, intptr_t a, size_t n) {
  if (game_blocked(pid)) return -1;
  return kernel_proc_copyin(pid, b, a, n);
}
static int lpz_copyout(pid_t pid, intptr_t a, void *b, size_t n) {
  if (game_blocked(pid)) return -1;
  return kernel_proc_copyout(pid, a, b, n);
}
#define kernel_proc_copyin lpz_copyin
#define kernel_proc_copyout lpz_copyout
#include "menu_logic.h"
#define WEB_IN_GAME 1
#include "web_menu.h"   /* (v1.2.1) o menu no navegador: http://<IP do PS5>:7979, muda na hora */
static pid_t g_web_pid;
static void web_before(void) {}
static void web_after(void) { settings_save(); apply_live(g_web_pid); ui_push(g_web_pid); }
/* ---- v1.2: "Report a problem": manda o log unico (/data/lpz/LPZ_LOG.txt) para o desenvolvedor pelo ntfy.sh (HTTP simples,
 * anexo; so quando a pessoa aperta no menu). Devolve o codigo do report (0 = falhou). */
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
/* Topico do report: so na build oficial (report_topic.h e privado, fora do repositorio; modelo em report_topic.h.example).
 * No binario ele fica embaralhado (XOR), para nao aparecer num "strings". Sem o arquivo, o Report fica desligado. */
#if __has_include("report_topic.h")
#include "report_topic.h"
#endif
#ifdef LPZ_REPORT_TOPIC
#define LPZ_HAS_REPORT 1
static const char *report_topic(void) {
  static char t[64]; static const volatile char key[] = "LPZ-ntfy-2026"; const char *src = LPZ_REPORT_TOPIC_X;   /* volatile: o compilador nao desembaralha em tempo de compilacao */ size_t n = sizeof LPZ_REPORT_TOPIC_X - 1;
  for (size_t i = 0; i < n && i < sizeof t - 1; i++) t[i] = (char)(src[i] ^ key[i % (sizeof key - 1)]);
  t[n < sizeof t ? n : sizeof t - 1] = 0; return t;
}
#else
#define LPZ_HAS_REPORT 0
static const char *report_topic(void) { return ""; }
#endif
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2.1"
#endif
/* ID do jogador: 6 letras/numeros sorteados uma vez e guardados em /data/lpz/id.txt (sem relacao com conta ou console).
 * A pessoa ve no menu e passa para o desenvolvedor; o report leva o mesmo ID no titulo. */
static void player_id_load(void) {
  FILE *i = fopen("/data/lpz/id.txt", "r"); char b[16] = {0};
  if (i) { if (fgets(b, sizeof b, i)) { int n = 0; while (n < 6 && ((b[n] >= 'A' && b[n] <= 'Z') || (b[n] >= '2' && b[n] <= '9'))) n++; if (n == 6) { memcpy(g_player_id, b, 6); g_player_id[6] = 0; fclose(i); return; } } fclose(i); }
  static const char AL[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";   /* sem I, O, 0, 1 (confundem) */
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); uint64_t x = (uint64_t)ts.tv_sec * 1000000007ULL ^ (uint64_t)ts.tv_nsec * 2654435761ULL ^ (uint64_t)getpid() << 32;
  for (int n = 0; n < 6; n++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; g_player_id[n] = AL[x & 31]; }
  g_player_id[6] = 0;
  i = fopen("/data/lpz/id.txt", "w"); if (i) { fprintf(i, "%s\n", g_player_id); fclose(i); }
}
/* (0011) o que o report resume no topo (preenchido ao longo da sessao) */
static int g_hdr;
static struct { int hz, pauses, pad_rc, rate_rc, enforced, prev_end; } g_diag = {0, 0, -1, -1, 0, -1};
static unsigned send_report(FILE *f, const struct mh_state *st) {
  if (!g_network) { fprintf(f, "report: desligado (network=0 no config)\n"); return 0; }   /* (0012) */
  if (!LPZ_HAS_REPORT) { fprintf(f, "report: esta build nao envia (sem report_topic.h)\n"); return 0; }
  FILE *lf = fopen("/data/lpz/LPZ_LOG.txt", "rb");   /* (0036) o log unico desta carga (launcher + boot3 + frame gen) */
  if (!lf) { fprintf(f, "report: sem log\n"); return 0; }
  { fseek(lf, 0, SEEK_END); long ls = ftell(lf); fseek(lf, ls > 130000 ? ls - 130000 : 0, SEEK_SET); }   /* so o fim, se grande */
  static char body[200000]; uint32_t fw0 = kernel_get_fw_version();
  size_t n = (size_t)snprintf(body, 2048, "resumo: " LPZ_VERSION " fw %x.%02x ID %s | tela %d Hz | hdr %d | jogo pediu 30 Hz %u (segurados %u) | voltou a 30 Hz %d"
      " | pausas (repouso) %d | gancho controle %d taxa %d | outro mod mexeu %d | gerados %lu chamadas %lu | piso segurou %u ms | sessao anterior %s\n\n",
      (fw0 >> 24) & 0xff, (fw0 >> 16) & 0xff, g_player_id, g_diag.hz, g_hdr, st->game_rate_calls, st->game_rate_held, st->rate_fix,
      g_diag.pauses, g_diag.pad_rc, g_diag.rate_rc, g_diag.enforced, st->gen_frames, st->calls, st->fast_n / 2,
      g_diag.prev_end < 0 ? "-" : g_diag.prev_end ? "normal" : "no meio");
  if (n >= 2048) n = 2047;
  n += fread(body + n, 1, sizeof body - n, lf); fclose(lf);
  { FILE *pf = fopen("/data/lpz/LPZ_LOG_prev.txt", "rb");   /* (0010) a sessao anterior junto: o crash fica nela */
    if (pf) { static const char sep[] = "\n\n===== carga anterior (LPZ_LOG_prev.txt), ultimos 60 KB =====\n";
      fseek(pf, 0, SEEK_END); long ps = ftell(pf); fseek(pf, ps > 60000 ? ps - 60000 : 0, SEEK_SET);
      if (n + sizeof sep < sizeof body) { memcpy(body + n, sep, sizeof sep - 1); n += sizeof sep - 1; n += fread(body + n, 1, sizeof body - n, pf); }
      fclose(pf); } }
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  unsigned code = ((unsigned)ts.tv_sec * 2654435761u ^ (unsigned)ts.tv_nsec) % 0xFFFFFu + 0x10000u;
  struct addrinfo hints, *ai = NULL; memset(&hints, 0, sizeof hints); hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo("ntfy.sh", "80", &hints, &ai) || !ai) { fprintf(f, "report: dns falhou\n"); return 0; }
  int sk = socket(AF_INET, SOCK_STREAM, 0); int ok = 0;
  if (sk >= 0 && !connect(sk, ai->ai_addr, ai->ai_addrlen)) {
    char hdr[512]; uint32_t fw = kernel_get_fw_version();
    int hl = snprintf(hdr, sizeof hdr, "PUT /%s HTTP/1.1\r\nHost: ntfy.sh\r\nFilename: LPZ_LOG_%05X.txt\r\n"
                      "Title: LPZ report %05X ID %s\r\nMessage: " LPZ_VERSION " fw %x.%02x hz %d hdr %d\r\nContent-Type: text/plain\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                      report_topic(), code, code, g_player_id, (fw >> 24) & 0xff, (fw >> 16) & 0xff, g_diag.hz, g_hdr, n);
    if (send(sk, hdr, hl, 0) == hl) { size_t sent = 0; while (sent < n) { ssize_t w = send(sk, body + sent, n - sent, 0); if (w <= 0) break; sent += (size_t)w; }
      char rsp[64] = {0}; recv(sk, rsp, sizeof rsp - 1, 0); ok = sent == n && !strncmp(rsp + 9, "200", 3);
      fprintf(f, "report %05X: enviado %zu bytes, resposta %.12s\n", code, sent, rsp); }
  } else fprintf(f, "report: conexao falhou\n");
  if (sk >= 0) close(sk); freeaddrinfo(ai);
  return ok ? code : 0;
}
/* (0042) o jogo esta fechando ou ja fechou: sem aviso de parada (fechar o jogo nao e falha) */
static int game_gone(pid_t pid) {
  static union { struct kinfo_proc ki; char raw[4096]; } u; size_t sz = sizeof u;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  if (sysctl(mib, 4, &u, &sz, NULL, 0)) return 1;
  if (sz < __builtin_offsetof(struct kinfo_proc, ki_stat) + 1) return 0;
  return (u.ki.ki_flag & P_WEXIT) || u.ki.ki_stat == SZOMB;
}
static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  void *buf = malloc(sz); if (!buf || sysctl(mib, 4, buf, &sz, NULL, 0)) return -1;
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; p += ki->ki_structsize;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && !strcmp(ki->ki_comm, "eboot.bin") && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static intptr_t sym(pid_t pid, const char *lib, const char *name) {
  uint32_t h = 0; if (kernel_dynlib_handle(pid, lib, &h)) return 0; return kernel_dynlib_dlsym(pid, h, name);
}
#define BASE 0x400000
#define HOOK LPZ_FLIP_HOOK
#define ORIG lpz_flip_original
static int write_code(pid_t pid, intptr_t addr, const void *buf, size_t len) {
  if (!kernel_proc_copyin(pid, buf, addr, len)) return 0;
  intptr_t pg = addr & ~0x3fffL; size_t n = ((addr + len + 0x3fff) & ~0x3fffL) - pg;
  int old = kernel_get_vmem_protection(pid, pg, n);
  if (kernel_mprotect(pid, pg, n, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, len);
  kernel_mprotect(pid, pg, n, old);
  return rc;
}

/* ---------------------------------------------------------------- descritores GFX10 */
static uint64_t g_va, g_game[2], g_gen;
                                   /* g_hdr (declarado antes do send_report): o jogo roda em HDR (formato de tela 24) */
static uint32_t g_disp_fmt = 56;   /* buffers de tela: 56 = 8_8_8_8 (SDR, formato 28 do jogo); 50 = 2_10_10_10 (HDR, formato 24) */   /* g_gen: 3o buffer de tela (boot3) */
static uint64_t img_addr(int i) { return g_va + MP_OFF_IMAGES + MP_IMAGES[i].off; }
static void tdesc(uint32_t *d, uint64_t addr, uint32_t w, uint32_t h, uint32_t layers, uint32_t fmt, uint32_t sw) {
  d[0] = (uint32_t)(addr >> 8);
  d[1] = ((uint32_t)(addr >> 40) & 0xff) | (fmt << 20) | (((w - 1) & 3u) << 30);
  d[2] = ((w - 1) >> 2) | ((h - 1) << 14) | 0x80000000u;     /* ALTURA no bit 14 (como o ps5vk) */
  d[3] = 0xfacu | (sw << 20) | ((layers > 1 ? 13u : 9u) << 28);
  d[4] = layers > 1 ? layers - 1 : 0; d[5] = 0x00400000u; d[6] = 0; d[7] = 0;   /* nivel unico */
}
static void image_desc(uint32_t *d, int img, int k) {
  if (img == MP_GAME_PREV || img == MP_GAME_CUR) {             /* buffer de tela do jogo: 4K, R_X */
    uint64_t a = img == MP_GAME_PREV ? g_game[1 - k] : g_game[k];
    tdesc(d, a, 3840, 2160, 1, g_disp_fmt, 27);
  } else if (img == MP_IMG_OUT) {                                /* 3o buffer de tela (nosso) */
    tdesc(d, g_gen, 3840, 2160, 1, g_disp_fmt, 27);
  } else {
    const struct mp_image *im = &MP_IMAGES[img];
    /* HDR: as nossas imagens de cor guardam o que os buffers de tela guardam, entao sao de 10 bits tambem (mesmo tamanho;
     * vale o formato do descritor). As fotos continuam em 8 bits: sao lidas no PC. */
    uint32_t fmt = im->fmt;
    if (g_hdr && fmt == 56 && img != MP_IMG_SNAP0 && img != MP_IMG_SNAP1) fmt = g_disp_fmt;
    tdesc(d, img_addr(img), im->w, im->h, im->layers, fmt, 0);
  }
}
/* tabela de um passe: S = 0x60 (T# em +0, S# em +0x50), I = 0x20, B = 0x10 */
static uint32_t build_table(uint32_t *t, const struct mp_pass *p, int k) {
  uint32_t at = 0;
  for (int i = 0; i < p->nbind; i++) {
    uint32_t *d = t + at / 4;
    if (p->type[i] == 'S') {
      image_desc(d, p->img[i], k);
      d[20] = 0x92u; d[21] = 0x00fff000u; d[22] = 0x09500000u; d[23] = 0;      /* sampler linear, clamp */
      at += 0x60;
    } else if (p->type[i] == 'I') {
      image_desc(d, p->img[i], k); at += 0x20;
    } else {
      int ui = p->img[i] == MP_UI_BIND;
      uint64_t w = g_va + (ui ? MP_OFF_UI : MP_OFF_WEIGHTS);
      d[0] = (uint32_t)w; d[1] = (uint32_t)(w >> 32) & 0xffff; d[2] = ui ? 4096 + FONT_LEN : MP_WEIGHTS_BYTES; d[3] = 0x31016facu;
      at += 0x10;
    }
  }
  return at;
}
/* ---------------------------------------------------------------- PM4 */
static uint32_t *sh(uint32_t *at, uint32_t reg, int n, const uint32_t *v) {
  at[0] = 0xc0007600u | ((uint32_t)n << 16); at[1] = (reg - 0xb000u) / 4u;
  for (int i = 0; i < n; i++) at[2 + i] = v[i];
  return at + 2 + n;
}
/* espera tudo antes terminar: RELEASE_MEM (flush) grava val, WAIT_REG_MEM espera val.
 * Os valores sobem ao longo da lista (0x1000, 0x1001...), entao um valor antigo nunca
 * satisfaz a espera, nem de um quadro para o outro. (forma ja provada no gen60/interp) */
static uint32_t *barrier(uint32_t *at, uint64_t mk, uint32_t val) {
  at[0] = 0xc0000000u | (6u << 16) | (0x49u << 8); at[1] = (0x30cu << 12) | (5u << 8) | 20u;
  at[2] = 0x20000000u; at[3] = (uint32_t)mk; at[4] = (uint32_t)(mk >> 32); at[5] = val; at[6] = 0; at[7] = 0; at += 8;
  at[0] = 0xc0053c00u; at[1] = 3u | (1u << 4); at[2] = (uint32_t)mk; at[3] = (uint32_t)(mk >> 32); at[4] = val; at[5] = 0xffffffffu; at[6] = 4;
  return at + 7;
}
static uint32_t *g_push_at;   /* onde os push constants do ultimo passe foram escritos */
static uint32_t *emit_pass(uint32_t *at, int pi, uint64_t table, uint64_t mk, uint32_t val) {
  const struct mp_pass *p = &MP_PASSES[pi];
  const struct mp_kernel *kk = &MP_KERNELS[p->k];
  uint64_t cva = g_va + MP_OFF_CODE + kk->off;
  uint32_t v[16];
  v[0] = 8; v[1] = 8; v[2] = kk->nz;                    at = sh(at, 0xb81c, 3, v);
  v[0] = (uint32_t)(cva >> 8); v[1] = (uint32_t)(cva >> 40); at = sh(at, 0xb830, 2, v);
  v[0] = kk->rsrc1; v[1] = kk->rsrc2;                  at = sh(at, 0xb848, 2, v);
  v[0] = 0; v[1] = 0; v[2] = (uint32_t)table;
  uint32_t n = 3;
  if (p->mode == 1) {                                             /* captura: push = endereco da copia */
    int first = 0; while (MP_PASSES[first].mode != 1) first++;
    int which = pi == first ? 0 : 1;
    uint64_t a = img_addr(which ? MP_IMG_SNAP1 : MP_IMG_SNAP0);
    v[n++] = (uint32_t)a; v[n++] = (uint32_t)(a >> 32);
  } else {
    for (int i = 0; i < p->npush; i++) v[n++] = p->push[i];
  }
  g_push_at = at + 2 + 3;
  at = sh(at, 0xb900, (int)n, v);
  at[0] = 0xc0000000u | (3u << 16) | (0x15u << 8);
  at[1] = p->gx; at[2] = p->gy; at[3] = 1; at[4] = 0x1u | 0x40u | 0x8000u; at += 5;
  at[0] = 0xc0000000u | (0x46u << 8); at[1] = 0x407u; at += 2;
  return barrier(at, mk, val);
}
/* lista de um quadro: k = indice do buffer atual; foto = passes de captura em vez da copia */
static uint32_t g_ov_off[2][3], g_ov_solo[2], g_rc_off[2];
static uint32_t build_stream(uint32_t *w, int k, int foto, int solo) {
  int ovj = 0;
  uint64_t mk = g_va + MP_OFF_MARK;
  uint32_t *at = w, v[4];
  uint32_t val = 0x1000;
  at = barrier(at, mk, val++);                                     /* espera o quadro do jogo */
  v[0] = 0; v[1] = 0; v[2] = 0;                         at = sh(at, 0xb810, 3, v);
  v[0] = 0;                                             at = sh(at, 0xb854, 1, v);
  v[0] = 0;                                             at = sh(at, 0xb8a0, 1, v);
  v[0] = 0xffffffffu; v[1] = 0xffffffffu;               at = sh(at, 0xb858, 2, v);
  v[0] = 0; v[1] = 0;                                   at = sh(at, 0xb864, 2, v);
  v[0] = 0; v[1] = 0; v[2] = 0; v[3] = 0;               at = sh(at, 0xb890, 4, v);
#ifdef ORDER
  static const int order[] = {ORDER};
  for (unsigned oi = 0; oi < (foto ? sizeof order / sizeof order[0] : (unsigned)MP_NPASSES); oi++) {
    int i = foto ? order[oi] : (int)oi;
#else
  for (int i = 0; i < MP_NPASSES; i++) {
#endif
    const struct mp_pass *p = &MP_PASSES[i];
    if (solo != (p->mode == 4)) continue;     /* modo 4: lista "so o jogo" (frame gen desligada) */
    if (p->mode == 1 && !foto) continue;
    if (p->mode == 2 && foto) continue;
#ifndef ORDER
    if (p->mode == 3) continue;
#endif
    uint64_t table = g_va + MP_OFF_TABLES + (uint64_t)k * 0x10000 + (uint64_t)i * 0x300;
    if (foto && i >= NPASS_FOTO && p->mode == 0) continue;
    if (!foto && p->mode == 3) continue;     /* depuracao: so os primeiros passes */
    at = emit_pass(at, i, table, mk, 0x1000 + 1 + (uint32_t)i);
    if (p->k == MP_OVERLAY_K && solo) g_ov_solo[k] = (uint32_t)(g_push_at - w);
    else if (p->k == MP_OVERLAY_K && !foto && ovj < 3) g_ov_off[k][ovj++] = (uint32_t)(g_push_at - w);
    if (p->k == MP_RCAS_K && !foto && !solo) g_rc_off[k] = (uint32_t)(g_push_at - w);
  }
  if (foto) {                                                      /* sinal de fim para o injetor */
    uint64_t m2 = mk + 64;
    at[0] = 0xc0000000u | (6u << 16) | (0x49u << 8); at[1] = (0x30cu << 12) | (5u << 8) | 20u;
    at[2] = 0x20000000u; at[3] = (uint32_t)m2; at[4] = (uint32_t)(m2 >> 32); at[5] = MH_DONE_VALUE; at[6] = 0; at[7] = 0; at += 8;
  }
  return (uint32_t)(at - w);
}
/* envio pela area de passagem: copyin na memoria comum, a rotina no jogo copia para a GPU */
static uint64_t g_stg; static uint32_t g_seq;
static int lp_out_1440(void), lp_out_1080(void), lp_out_small(void);   /* (1440p/1080p) lsfg_build.h */
/* (0040) a rotina ja parou (pedido de parada, tela do jogo mudou ou memoria devolvida): nada mais vai para o va/stg dela,
 * que podem ja ter sido devolvidos ao sistema e reaproveitados pelo jogo */
static int fg_stopped(pid_t pid) {
  int32_t sr[2] = {0, 0}; uint32_t tr = 0;
  if (kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, stage), sr, sizeof sr) ||
      kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, disp_trip), &tr, 4)) return 1;
  return sr[0] == 9 || sr[1] || tr;
}
static int upload(pid_t pid, uint64_t va, const void *src, uint64_t len, FILE *f, const char *what) {
  uint64_t off = va - g_va, done = 0; int rc = 0;
  if (fg_stopped(pid)) { fprintf(f, "envio de %s cancelado: a frame gen ja parou (0040)\n", what); return -1; }
  while (done < len && !rc) {
    uint64_t n = len - done < MH_STG_SIZE ? len - done : MH_STG_SIZE, n8 = (n + 7) & ~7ULL;
    if (kernel_proc_copyin(pid, (const uint8_t *)src + done, g_stg, n)) { rc = -1; break; }
    uint64_t req[2] = {off + done, n8}; uint32_t seq = ++g_seq;
    kernel_proc_copyin(pid, req, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_off), 16);
    kernel_proc_copyin(pid, &seq, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_seq), 4);
    int w = 0; uint32_t d = 0;
    for (; w < 1000; w++) { usleep(2000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_done), &d, 4); if (d == seq) break; }   /* (0027) 2 ms */
    if (d != seq) rc = -2;
    if (d != seq && lp_out_small()) {   /* (1440p, do thegl0w e1d36a8) nenhum quadro rodou a copia em 2 s (o jogo travou): cancela o
                                        * pedido, senao uma copia atrasada poria os dados do PROXIMO envio no endereco deste */
      uint32_t dn = 0; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_done), &dn, 4);
      kernel_proc_copyin(pid, &dn, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, copy_seq), 4); g_seq = dn;
    }
    done += n;
  }
  fprintf(f, "envio %-8s %8lu bytes -> %#lx rc=%d\n", what, len, va, rc);
  return rc;
}
static void dump(pid_t pid, uint64_t va, uint64_t len, const char *path) {
  uint8_t *b = malloc(len); if (!b) return;
  if (!kernel_proc_copyout(pid, va, b, len)) { FILE *o = fopen(path, "wb"); if (o) { fwrite(b, 1, len, o); fclose(o); } }
  free(b);
}

#include "lsfg_build.h"
/* ---- menu v1.2: desenha o painel (menu_draw.h) e envia para a GPU so as linhas que mudaram. A imagem vai na memoria do
 * rascunho do MihawkGen (a frame gen fica pausada com o menu aberto); o ovmenu.comp so a mistura no quadro.
 * Ordem: ao abrir, espera a pausa valer (150 ms) antes de escrever; so entao marca a imagem como pronta (UI palavra 2).
 * Ao fechar, a palavra 0 (menu visivel) ja apaga o passe no mesmo quadro em que a frame gen volta. */
static uint32_t g_ovbuf[MD_OW * MD_OH_MAX], g_ovprev[MD_OW * MD_OH_MAX], g_ovtmp[MD_OW * MD_OH_MAX];
static int g_ovimg = -1, g_ov_was_open; static uint64_t g_ov_open_ms;
static int ov_find_img(void) {   /* o passe ovmenu: (alvo, UI = -11, imagem do menu) */
  for (uint32_t i = 0; i < g_lp->npasses; i++) { const struct lp_pass *p = &g_lp->passes[i];
    if (p->nbind == 3 && p->ref[1] == -11 && p->type[2] == 'B' && p->ref[2] >= 0) return p->ref[2]; }
  return -1;
}
static void menu_present(pid_t pid, FILE *f, struct mh_state *s, uint64_t now_ms) {
  /* (30/11) vale em todo pipe que tem o passe ovmenu (MihawkGen + Guard e Lossless + Guard); a imagem tem buffer proprio */
  int img = (s->stage == 5 && s->pipe_kind >= 1 && s->pipe_kind <= LP_NPIPES && g_lp == LP_PIPES[s->pipe_kind - 1]) ? ov_find_img() : -1;
  int on = img >= 0;
  if (on != g_ovmenu || img != g_ovimg) { g_ovmenu = on; g_ovimg = img; g_ov_ready = 0; g_ov_was_open = 0; }
  if (!g_ovmenu) return;
  if (!g_menu_open) { if (g_ov_ready) g_ov_ready = 0; g_ov_was_open = 0; return; }
  if (!g_ov_was_open) { g_ov_was_open = 1; g_ov_open_ms = now_ms; memset(g_ovprev, 0xff, sizeof g_ovprev); g_ov_dirty = 1; }
  if (now_ms - g_ov_open_ms < 150 || !g_ov_dirty) return;
  g_ov_dirty = 0;
  struct md_view v; menu_view(&v);
  int h = md_render(g_ovtmp, MD_OW, MD_OH_MAX, &v);
  int off = (MD_OH_MAX - h) / 2; if (off < 0) off = 0;
  memset(g_ovbuf, 0, sizeof g_ovbuf);
  memcpy(g_ovbuf + (size_t)off * MD_OW, g_ovtmp, (size_t)(h + off <= MD_OH_MAX ? h : MD_OH_MAX - off) * MD_OW * 4);
  /* (0020) so as faixas de linhas que mudaram (juntando faixas a menos de 16 linhas uma da outra) */
  #define OV_ROWDIFF(y) memcmp(g_ovbuf + (size_t)(y) * MD_OW, g_ovprev + (size_t)(y) * MD_OW, MD_OW * 4)
  /* (0026) mudanca maior que um envio (troca de pagina): o painel some enquanto envia e volta inteiro */
  { size_t chg = 0; for (int y = 0; y < MD_OH_MAX; y++) if (OV_ROWDIFF(y)) chg += MD_OW * 4;
    if (g_ov_ready && chg > 3 * MH_STG_SIZE) { g_ov_ready = 0; ui_push(pid); } }   /* (0027) so a troca de pagina (~7 MB) */
  for (int y0 = 0; y0 < MD_OH_MAX; y0++) {
    if (!OV_ROWDIFF(y0)) continue;
    int y1 = y0, gap = 0;
    for (int k = y0 + 1; k < MD_OH_MAX && gap < 16; k++) { if (OV_ROWDIFF(k)) { y1 = k; gap = 0; } else gap++; }
    size_t a = (size_t)y0 * MD_OW, n = (size_t)(y1 - y0 + 1) * MD_OW;
    if (upload(pid, lp_img_addr(g_ovimg) + a * 4, g_ovbuf + a, n * 4, f, "menu") == 0) memcpy(g_ovprev + a, g_ovbuf + a, n * 4);
    else g_ov_dirty = 1;
    y0 = y1;
  }
  #undef OV_ROWDIFF
  if (!g_ov_ready) { g_ov_ready = 1; ui_push(pid); }
}
/* contador de FPS: mede no segundo que passou e le /data/lpz/config.txt (fps_na_tela=0|1) */
static uint64_t g_lc, g_lg, g_lt;
static uint64_t g_min_ticks, g_min_on;   /* (0019) piso por quadro: valor e o que esta ligado no jogo */
static void ov_update(pid_t pid, struct mh_state *s) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  uint64_t now = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
  uint32_t on = (uint32_t)g_set.fps | (g_set.fps && g_hdr ? 2u : 0u);   /* (0019) bit 1: HDR, cores mais baixas */
  if (g_lt && now > g_lt) {
    double dt = (now - g_lt) / 1e6;
    /* mesma ordem da struct: ov_on, ov_real10, ov_tela10 */
    uint32_t v[3] = {on, (uint32_t)((s->calls - g_lc) * 10.0 / dt + 0.5), (uint32_t)((s->calls - g_lc + s->gen_frames - g_lg) * 10.0 / dt + 0.5)};
    kernel_proc_copyin(pid, v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ov_on), sizeof v);
  }
  /* (0019) piso so enquanto a frame gen gera quadros (carregamento, pausa e frame gen desligada ficam de fora) */
  { uint64_t want = s->gen_frames - g_lg >= 5 ? g_min_ticks : 0;
    if (want != g_min_on && !kernel_proc_copyin(pid, &want, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, min_ticks), 8)) g_min_on = want; }
  g_lc = s->calls; g_lg = s->gen_frames; g_lt = now;
}
/* diagnostico de ritmo: intervalos entre entregas do jogo e estado da fila de exibicao */
static double g_tsc_mhz;
static uint64_t rd_tsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
static void pace_report(FILE *f, struct mh_state *s) {
  if (!g_tsc_mhz) { uint64_t a = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a) / 200000.0; }
  uint32_t n = s->ring_i < 32 ? s->ring_i : 32, i0 = s->ring_i - n;
  if (n < 3) return;
  char ln[1600]; int k = snprintf(ln, sizeof ln, "ritmo (ms entre entregas):");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    k += snprintf(ln + k, sizeof ln - k, " %.1f", (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0);
  }
  fprintf(f, "%s\n", ln);
  k = snprintf(ln, sizeof ln, "fila: trocas/entrega,pendentes,tela:");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    k += snprintf(ln + k, sizeof ln - k, " %lu,%u,%u", s->ring[b].flips - s->ring[a].flips, s->ring[b].pending, s->ring[b].curbuf);
  }
  fprintf(f, "%s\n", ln);
  k = snprintf(ln, sizeof ln, "limitador fila_max=%d: espera_us,pend_depois,gcq:", s->fila_max);
  for (uint32_t j = 1; j < n; j++) { uint32_t b = (i0 + j) & 31; k += snprintf(ln + k, sizeof ln - k, " %u,%u,%u", s->ring[b].wait_us, s->ring[b].pend_after, s->ring[b].gcq); }
  fprintf(f, "%s\n", ln);
  fprintf(f, "limitador: esperas=%lu media_us=%lu estouros=%lu\n", s->lat_waits, s->lat_waits ? s->lat_wait_us / s->lat_waits : 0, s->lat_timeouts);
  k = snprintf(ln, sizeof ln, "ms entre trocas exibidas:");
  for (uint32_t j = 1; j < n; j++) {
    uint32_t a = (i0 + j - 1) & 31, b = (i0 + j) & 31;
    if (s->ring[b].last_flip_tsc != s->ring[a].last_flip_tsc)
      k += snprintf(ln + k, sizeof ln - k, " %.1f", (s->ring[b].last_flip_tsc - s->ring[a].last_flip_tsc) / g_tsc_mhz / 1000.0);
  }
  fprintf(f, "%s\n", ln);
}
/* contador continuo de tropecos: entrega do jogo que nao virou exatamente 2 trocas na tela (com a frame gen ligada,
 * cada quadro do jogo = gerado + real; 3 + 1 = um quadro 50 ms e o seguinte 16,7 ms). Relatorio a cada 30 s. */
static uint32_t g_tr_last; static uint64_t g_tr_n, g_tr_bad;
/* detalhe de cada tropeco (para achar a causa): ate 40 linhas por relatorio de 30 s, em /data/lpz/tropecos.txt
 *   jogo_ms  = intervalo entre esta entrega do jogo e a anterior (33,3 = normal; maior = o proprio jogo atrasou)
 *   antes_ms = o intervalo da entrega anterior;  trocas = trocas na tela entre as duas (2 = certo)
 *   pend/pos = quadros pendentes na fila ao chegar / depois do limitador;  espera = us que o limitador segurou
 *   gcq      = estado da fila de comandos do jogo;  tela = buffer na tela */
static FILE *g_trf; static uint32_t g_trf_lines, g_dbl_last;
/* tempo do jogo entre entregas, separado por frame gen [0] desligada / [1] ligada: total, atrasadas (> 34,5 ms) e soma */
static uint64_t g_it_n[2], g_it_late[2]; static double g_it_sum[2], g_it_max[2];
static void trip_sample(struct mh_state *s) {
  if (s->ring_i < 3) { g_tr_last = s->ring_i; return; }
  if (!g_tsc_mhz) { uint64_t a0 = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a0) / 200000.0; }
  uint32_t from = s->ring_i - g_tr_last > 30 ? s->ring_i - 30 : g_tr_last;
  int on = s->fg_on ? 1 : 0;
  for (uint32_t i = from + 1; i < s->ring_i; i++) {
    uint32_t a = (i - 1) & 31, b = i & 31, z = (i - 2) & 31;
    double ms = (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0;
    if (ms > 0 && ms < 200) { g_it_n[on]++; g_it_sum[on] += ms; if (ms > 34.5) g_it_late[on]++; if (ms > g_it_max[on]) g_it_max[on] = ms; }
    if (!on) continue;
    uint64_t d = s->ring[b].flips - s->ring[a].flips;
    g_tr_n++;
    if (d != 2) {
      g_tr_bad++;
      if (g_trf && g_trf_lines < 40) {
        g_trf_lines++;
        fprintf(g_trf, "jogo_ms=%.1f antes_ms=%.1f trocas=%lu pend=%u pos=%u espera=%u gcq=%u tela=%u\n",
                (s->ring[b].tsc - s->ring[a].tsc) / g_tsc_mhz / 1000.0, (s->ring[a].tsc - s->ring[z].tsc) / g_tsc_mhz / 1000.0,
                d, s->ring[b].pending, s->ring[b].pend_after, s->ring[b].wait_us, s->ring[b].gcq, s->ring[b].curbuf);
      }
    }
  }
  g_tr_last = s->ring_i - 1;
}
static void trip_report(FILE *f, int t, struct mh_state *s) {
  for (int k = 0; k < 2; k++) if (g_it_n[k]) {
    fprintf(f, "t=%d tempo do jogo (frame gen %s): media %.1f ms, max %.1f ms, atrasados %.1f%% (%lu de %lu)\n", t, k ? "LIGADA" : "desligada",
            g_it_sum[k] / g_it_n[k], g_it_max[k], 100.0 * g_it_late[k] / g_it_n[k], g_it_late[k], g_it_n[k]);
    g_it_n[k] = g_it_late[k] = 0; g_it_sum[k] = g_it_max[k] = 0;
  }
  if (!g_tr_n) return;
  fprintf(f, "t=%d tropecos: %lu em %lu quadros do jogo (%.1f%%), fila_max=%d, quadros extras: %u\n", t, g_tr_bad / 2, g_tr_n, 100.0 * g_tr_bad / 2 / g_tr_n, s->fila_max, s->dbl_frames - g_dbl_last);
  g_dbl_last = s->dbl_frames;
  if (!g_trf) g_trf = fopen("/data/lpz/tropecos.txt", "w");
  if (g_trf) { fprintf(g_trf, "--- t=%d: %lu de %lu entregas fora de 2 trocas, fila_max=%d\n", t, g_tr_bad, g_tr_n, s->fila_max); fflush(g_trf); }
  g_trf_lines = 0;
  g_tr_n = g_tr_bad = 0;
}
/* (0039) tela do jogo: buffers 0 e 1 da tabela, formato (24 HDR / 28 SDR), aviso de reset e estado da rotina do 3o buffer */
struct disp_id { uint64_t b0, b1; uint32_t reset, cave; uint8_t fmt; };   /* (0040) reset: so o byte 0xE3BDD40 (o jogo usa 0xE3BDD41/42 para outras coisas) */
static int disp_read(pid_t pid, struct disp_id *d) {
  memset(d, 0, sizeof *d);
  return !kernel_proc_copyout(pid, BASE + 0xE3BEE20, &d->b0, 8) && !kernel_proc_copyout(pid, BASE + 0xE3BEE40, &d->b1, 8) &&
         !kernel_proc_copyout(pid, BASE + 0xE3BDD40, &d->reset, 1) && !kernel_proc_copyout(pid, BASE + 0xE7C6F80, &d->cave, 4) &&
         !kernel_proc_copyout(pid, MH_FMT_ADDR, &d->fmt, 1);
}
/* (0039) ideia do gk-lzp-lsfg: na abertura o jogo pode trocar SDR/HDR e refazer os buffers de tela algumas vezes. So segue
 * quando ficou 8 s igual (buffers, formato, sem reset, 3o buffer pronto). Em 2 min sem firmar segue como antes */
static int disp_settle(pid_t pid, FILE *f) {
  struct disp_id a, b; int tries = 0; time_t t0 = time(NULL);
  while (time(NULL) - t0 < 120 && find_game() == pid) {
    if (!can_attach()) return 0;
    int ok = disp_read(pid, &a) && a.b0 && a.b1 && !a.reset && a.cave == 2 && (a.fmt == 24 || a.fmt == 28);
    for (int i = 0; ok && i < (is_reattach ? 4 : 32); i++) { usleep(250000);
      if (!can_attach()) return 0;
      ok = find_game() == pid && disp_read(pid, &b) && !memcmp(&a, &b, sizeof a); }
    tries++;
    if (ok) { fprintf(f, "tela do jogo firme: formato %u (%s), 3o buffer pronto, %d tentativa(s), %ld s\n", a.fmt,
                      a.fmt == 24 ? "HDR" : "SDR", tries, (long)(time(NULL) - t0)); return 1; }
    sleep(1);
  }
  if (is_reattach || !can_attach() || find_game() != pid) return 0;
  memset(&a, 0, sizeof a);
  disp_read(pid, &a);
  fprintf(f, "tela do jogo nao firmou em 2 min (formato %u, reset %u, 3o buffer %u): seguindo assim mesmo\n", a.fmt, a.reset, a.cave);
  return 1;
}
/* publica no estado do jogo as listas (slots) e liga (stage 5) */
static struct disp_id g_disp0; static int g_disp0_ok;   /* (0040) tela do jogo lida junto com g_game */
static void pipe_publish(pid_t pid, struct mh_state *s) {
  if (fg_stopped(pid)) return;   /* (0040) nao religa (stage 5) uma rotina que ja parou: ela devolveria a memoria de novo */
#define PUB(field) kernel_proc_copyin(pid, &s->field, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), sizeof s->field)
  PUB(slot_words); PUB(slot_ov); PUB(slot_rc); PUB(slot_cap); PUB(off_stream); PUB(off_ui); PUB(nvar); PUB(solo0); PUB(pipe_kind);
  s->dbl_pend_max = g_set.fila > 0 ? (uint32_t)g_set.fila : 4;   /* quadro extra: so com a fila ate o nivel normal */
  PUB(off_dbl); PUB(dbl_words); PUB(dbl_ov); PUB(gen_idx2); PUB(dbl_ticks); PUB(dbl_pend_max); PUB(dbl_on);
  uint32_t z = 0; kernel_proc_copyin(pid, &z, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, hist), 4);
  apply_live(pid); ui_push(pid);
  { const struct disp_id *d = &g_disp0; if (g_disp0_ok && d->b0 && d->b1) {   /* (0039) a rotina confere isto a cada quadro */
      /* (0040) a tela de quando os buffers do jogo foram lidos (g_game), nao a de agora: se o jogo trocou no meio, a rotina para */
      s->disp_buf1 = d->b1; s->disp_reset = d->reset; s->disp_fmt = d->fmt; s->disp_buf0 = d->b0;
      PUB(disp_buf1); PUB(disp_reset); PUB(disp_fmt); PUB(disp_buf0); } }
  int32_t st = 5; kernel_proc_copyin(pid, &st, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, stage), 4);
#undef PUB
}
/* modo Lossless (LSFG): codigo, constantes, tabelas (k, h, passe), listas (k, h) + so jogo, fonte, imagem preta */
static int ext_scan(pid_t pid, FILE *f);
static uint32_t g_ext_cnt[2];
static uint64_t g_ext_descriptor_at[LPZ_CACHE_TEXTURES];
static int g_vg_started, g_vg_early;   /* (0034) a frame gen ja ligou nesta sessao; segurada sem a intro */
/* (0034) o jogo comecou de verdade? Le 16 pedacos de 256 bytes da profundidade escolhida, direto da memoria (CPU, sem
 * GPU), e conta palavras com conteudo e as que mudaram desde a leitura anterior. Na tela de carregamento a profundidade
 * fica vazia/parada; com a cena 3D ela enche e muda a cada quadro. Devolve quantos pedacos deu para ler. */
static int dp_probe(pid_t pid, int k, uint64_t a, uint32_t w, uint32_t h, uint32_t *nz, uint32_t *chg) {
  static uint32_t prv[2][16][64]; static uint64_t prv_a[2];
  uint32_t (*prev)[64] = prv[k];
  uint32_t cur[64]; int ok = 0; uint64_t sz = (uint64_t)w * h * 4;
  *nz = *chg = 0;
  if (!a || sz < 0x100000) return 0;
  if (prv_a[k] != a) { memset(prv[k], 0, sizeof prv[k]); prv_a[k] = a; }
  for (int i = 0; i < 16; i++) {
    uint64_t off = (sz / 18 * (uint64_t)(i + 1)) & ~255ULL;
    if (kernel_proc_copyout(pid, a + off, cur, sizeof cur)) continue;
    ok++;
    for (int j = 0; j < 64; j++) { if (cur[j]) (*nz)++; if (cur[j] != prev[i][j]) (*chg)++; prev[i][j] = cur[j]; }
  }
  return ok;
}
static int ext_ready(void) { return g_ext_addr[0] && g_ext_addr[1] && g_ext_cnt[0] >= 30 && g_ext_cnt[1] >= 60; }
static const char *g_why = "";   /* (0042) motivo curto para o aviso de parada */
/* (1440p, do thegl0w) tamanho maximo da textura de vetores/profundidade que cada pipe aceita (os vg_* indexam y * EW + x):
 * os pipes de 60% (LH50, LG50, MG) ate 2304x1296, MG1440 ate a cena de fabrica 2/3 de uma saida 1440p (2560x1440), os outros 67% */
static void ext_max(const struct lp_pipe *p, uint32_t *w, uint32_t *h) {
  int p60 = p == &LH50 || p == &LG50 || p == &MG;
  *w = p == &MG1440 ? 2560u : p == &MG1080 ? 1920u : p60 ? 2304u : 2580u; *h = p == &MG1440 ? 1440u : p == &MG1080 ? 1080u : p60 ? 1296u : 1452u;
  if (p == &LG50 && lp_out_1440()) { *w = 2560u; *h = 1440u; } else if (p == &LG50 && lp_out_1080()) { *w = 1920u; *h = 1080u; }   /* (06/12) Lossless + Guard na saida menor */   /* (1080p) a cena nativa ate 1920x1080 */
}
static int lsfg_upload(pid_t pid, FILE *f, struct mh_state *s) {
  g_va = s->va; g_lp = LP_PIPES[s->pipe_kind - 1];
  g_vg_hold = 0;
  if (g_lp->need_ext && !g_ext_addr[0] && !ext_scan(pid, f)) { if (scan_interrupted) return 0; fprintf(f, "vetores do jogo: texturas nao achadas\n"); g_why = "（未找到游戏画面纹理）"; return 0; }
  if (g_lp->need_ext && !ext_ready()) {                 /* tela de carregamento: as texturas ainda sao provisorias */
    g_vg_hold = 1; fprintf(f, "vetores do jogo: esperando o jogo carregar (vetores %u, profundidade %u referencias)\n", g_ext_cnt[0], g_ext_cnt[1]);
    /* (0042) sem aviso aqui: o boot3 ja disse "60 FPS liga sozinho depois de carregar" */
  } else if (g_lp->need_ext && !g_vg_started) {
    /* (0034) texturas ja prontas na primeira montagem: o jogo pulou a intro (VI-Patch "Skip intro logos") e ainda esta
     * carregando. Ligar a geracao ja no 1o quadro travava a GPU no 2o quadro gerado; segura uns segundos como no caminho
     * normal (o mesmo que roda depois da intro) e so libera com as texturas estaveis numa nova busca. */
    g_vg_hold = 1; g_vg_early = 1; fprintf(f, "vetores do jogo: prontos ja na montagem (intro pulada?): frame gen espera o jogo assentar\n");
  }
  uint32_t emw, emh; ext_max(g_lp, &emw, &emh); if (emh != 1452u) emh += 16;   /* +16: a textura provisoria da tela de carregamento em 60% (2304x1312, issue #11) */
  if (g_lp->need_ext && (!g_ext_addr[0] || !g_ext_addr[1] || g_ext_w[0] > emw || g_ext_h[0] > emh)) {
    fprintf(f, "vetores do jogo: texturas fora do previsto (%ux%u)\n", g_ext_w[0], g_ext_h[0]);
    g_why = "（不支持当前机型或游戏版本）";   /* (0042) */
    /* (0048) seguranca da 0046: com o 1080p do VI-Patch ligado, se mesmo assim a resolucao nao ficou a do LPZ, o aviso diz
     * o que fazer (antes dizia "PS5 Pro", e o jogador estava num PS5 comum) */
    if (vi_on("1080p")) { g_why = "（请将 /data/vi-patch/vipatch.txt 中 1080p 设为 0 后重启游戏）";   /* o arquivo pode ter sobrado de um VI-Patch antigo */ fprintf(f, "  (VI-Patch com 1080p ligado: aviso pede para desligar)\n"); }
    remove("/data/lpz/modo_em_teste");   /* recusa de proposito: nao e queda (a protecao nao deve trocar de modo) */
    return 0; }
  /* (0019) contador novo: o codigo vai num espaco livre da alocacao (depois da fonte; senao, a sobra da area de codigo) */
  static uint32_t ovk[(sizeof OVK_CODE > sizeof OVK1440_CODE ? sizeof OVK_CODE : sizeof OVK1440_CODE) / 4];
  _Static_assert(sizeof OVK1080_CODE <= sizeof ovk, "OVK1080");
  const size_t ovk_len = OUT_SZ(OVK);   /* (1440p/1080p) */
  g_ovk = -1;
  for (uint32_t i = 0; i < g_lp->npasses; i++) if (lp_is_ov(&g_lp->passes[i])) { g_ovk = g_lp->passes[i].k; break; }
  if (g_ovk >= 0) {
    uint64_t a = (g_lp->off_ui + 4096 + FONT_LEN + 255) & ~255ULL, lim = g_lp->off_images;
    if (s->pipe_kind == 9 && lim > MH_OFF_DBL) lim = MH_OFF_DBL;                   /* MihawkGen: as listas duplas ficam ali */
    if (a + ovk_len > lim) { a = ((uint64_t)g_lp->code_len + 255) & ~255ULL; lim = g_lp->off_tables; }
    if (a + ovk_len <= lim) {
      const uint32_t *oc = OVK_SEL(CODE); const uint16_t *oh = OVK_SEL(HI);
      unsigned nh = OUT_NHI(OVK);
      memcpy(ovk, oc, ovk_len);
      for (unsigned j = 0; j < nh; j++) ovk[oh[j]] = (ovk[oh[j]] & 0xffff0000u) | ((uint32_t)(g_va >> 32) & 0xffffu);
      g_ovk_off = a;
    } else g_ovk = -1;
  }
  fprintf(f, "contador de FPS: %s\n", g_ovk >= 0 ? "novo" : "o do pacote (sem espaco para o novo)");
  /* (0021) Guard novo: logo depois do contador, no mesmo espaco livre; so se o passe e o kernel batem com o Guard v1.2.1 */
  /* (1440p) com o pipe 1440p o Guard trocado e o compilado para 2560x1440 (GDK1440), nunca o de 4K */
  static uint32_t gdk[(sizeof GDK_CODE > sizeof GDK1440_CODE ? sizeof GDK_CODE : sizeof GDK1440_CODE) / 4];
  _Static_assert(sizeof GDK1080_CODE <= sizeof gdk, "GDK1080");
  const uint32_t *gdk_code = GDK_SEL(CODE); const uint16_t *gdk_hi = GDK_SEL(HI);
  const size_t gdk_len = OUT_SZ(GDK), gdk_nhi = OUT_NHI(GDK);
  g_gdk = -1;
  for (uint32_t i = 0; i < g_lp->npasses; i++) if (lp_is_guard(&g_lp->passes[i])) { g_gdk = g_lp->passes[i].k; break; }
  if (g_gdk >= 0 && (g_lp->kernels[g_gdk].npush != 2 || g_lp->kernels[g_gdk].scratch || ((g_lp->kernels[g_gdk].rsrc2 >> 1) & 31) != ((GDK_SEL(R2) >> 1) & 31))) g_gdk = -1;
  if (g_gdk >= 0 && g_ovk >= 0) {
    uint64_t a = (g_ovk_off + ovk_len + 255) & ~255ULL, lim = g_lp->off_images;
    if (s->pipe_kind == 9 && lim > MH_OFF_DBL) lim = MH_OFF_DBL;
    if (g_ovk_off < g_lp->off_tables) lim = g_lp->off_tables;                       /* o contador foi para a sobra do codigo */
    if (a + gdk_len <= lim) {
      memcpy(gdk, gdk_code, gdk_len);
      for (unsigned j = 0; j < gdk_nhi; j++) gdk[gdk_hi[j]] = (gdk[gdk_hi[j]] & 0xffff0000u) | ((uint32_t)(g_va >> 32) & 0xffffu);
      g_gdk_off = a;
    } else g_gdk = -1;
  } else g_gdk = -1;
  fprintf(f, "Guard: %s%s\n", g_gdk >= 0 ? "novo (HUD que muda a 60 FPS)" : "o do pacote", g_gdk >= 0 && GDK_IS1440() ? ", 1440p" : g_gdk >= 0 && GDK_IS1080() ? ", 1080p" : "");
  uint64_t tbl_bytes = 2ULL * LP_NVAR * g_lp->npasses * (uint64_t)g_lp->table_sz;
  uint8_t *code = malloc(g_lp->code_len), *tables = calloc(1, tbl_bytes), *streams = calloc(1, 8 * MH_STREAM_SLOT);
  if (!code || !tables || !streams) { free(code); free(tables); free(streams); return 0; }
  memcpy(code, g_lp->code, g_lp->code_len);
  uint32_t hi = (uint32_t)(g_va >> 32);
  for (unsigned j = 0; j < g_lp->nhipatch; j++) { uint32_t *w = (uint32_t *)code + g_lp->hipatch[j]; *w = (*w & 0xffff0000u) | (hi & 0xffffu); }
  for (int k = 0; k < 2; k++) for (int h = 0; h < LP_NVAR; h++) for (uint32_t p = 0; p < g_lp->npasses; p++)
    lp_build_table((uint32_t *)(tables + ((uint64_t)(k * LP_NVAR + h) * g_lp->npasses + p) * (uint64_t)g_lp->table_sz), &g_lp->passes[p], k);
  memset(s->slot_words, 0, sizeof s->slot_words); memset(s->slot_ov, 0, sizeof s->slot_ov); memset(s->slot_rc, 0, sizeof s->slot_rc);
  memset(s->slot_cap, 0, sizeof s->slot_cap);
  for (int k = 0; k < 2; k++) {
    uint32_t ovn;
    for (int h = 0; h < LP_NVAR; h++) {
      int slot = k * LP_NVAR + h;
      s->slot_words[slot] = lp_build_stream((uint32_t *)(streams + slot * MH_STREAM_SLOT), k, h, 0, s->slot_ov[slot], &ovn, s->slot_cap[slot]);
    }
    s->slot_words[6 + k] = lp_build_stream((uint32_t *)(streams + (6 + k) * MH_STREAM_SLOT), k, 0, 1, s->slot_ov[6 + k], &ovn, s->slot_cap[6 + k]);
  }
  s->off_stream = g_lp->off_stream; s->off_ui = g_lp->off_ui; s->nvar = LP_NVAR; s->solo0 = 6;
  fprintf(f, "LSFG listas: %u %u %u / %u %u %u  so jogo %u %u palavras (fluxo %dx%d)\n", s->slot_words[0], s->slot_words[1], s->slot_words[2],
          s->slot_words[3], s->slot_words[4], s->slot_words[5], s->slot_words[6], s->slot_words[7], g_lp->flow_w, g_lp->flow_h);
  int big = 0; for (int i = 0; i < 8; i++) if (s->slot_words[i] * 4 > MH_STREAM_SLOT) big = 1;
  static uint8_t zero[0x10000];
  int ok = !big &&
           upload(pid, g_va, code, g_lp->code_len, f, "codigo") == 0 &&
           (g_ovk < 0 || upload(pid, g_va + g_ovk_off, ovk, ovk_len, f, "contador") == 0) &&
           (g_gdk < 0 || upload(pid, g_va + g_gdk_off, gdk, gdk_len, f, "guard") == 0) &&
           upload(pid, g_va + g_lp->off_tables, tables, tbl_bytes, f, "tabelas") == 0 &&
           upload(pid, g_va + g_lp->off_mark, zero, 0x1000, f, "marcas") == 0 &&
           upload(pid, g_va + g_lp->off_const, g_lp->consts, g_lp->consts_len, f, "constantes") == 0 &&
           upload(pid, g_va + g_lp->off_stream, streams, 8 * MH_STREAM_SLOT, f, "listas") == 0 &&
           upload(pid, g_va + g_lp->off_ui + 4096, FONT, FONT_LEN, f, "fonte") == 0 &&
           upload(pid, lp_img_addr(g_lp->null_img), zero, 0x10000, f, "preta") == 0 &&
           (!g_lp->init || upload(pid, lp_img_addr(g_lp->init_img), g_lp->init, g_lp->init_len, f, "pesos") == 0);
  if (ok) { uint32_t a[4]; kernel_proc_copyout(pid, g_va, a, 16); ok = !memcmp(a, code, 16); fprintf(f, "conferencia ok=%d\n", ok); }
  free(code); free(tables); free(streams);
  if (ok && s->pipe_kind == 9) lp_dbl_setup(pid, f, s);   /* quadro extra (so com o 4o buffer) */
  if (ok) pipe_publish(pid, s);
  return ok;
}
static int pipe_upload(pid_t pid, FILE *f, struct mh_state *s) {
  g_vg_hold = 0;
  if (!lp_out_ok(s->pipe_kind)) {   /* (1440p) swapchain 1440p: so o MihawkGen + Guard tem pipe para ela */
    fprintf(f, "modo %u sem pipe para a saida %ux%u: recusado\n", s->pipe_kind, g_out_w, g_out_h);
    notify("LPZ：1440p 模式下仅支持 MihawkGen + 防护，请在菜单中选择"); return 0;
  }
  if (s->pipe_kind >= 1 && s->pipe_kind <= LP_NPIPES) return lsfg_upload(pid, f, s);
  int ok = 0;
  uint8_t *code = malloc(sizeof MP_CODE), *tables = calloc(1, 0x20000), *streams = calloc(1, 5 * MH_STREAM_SLOT);
  if (!code || !tables || !streams) { free(code); free(tables); free(streams); return 0; }
    g_va = s->va;
    memcpy(code, MP_CODE, sizeof MP_CODE);
    uint32_t hi = (uint32_t)(g_va >> 32);
    for (unsigned j = 0; j < sizeof MP_HIPATCH / 4; j++) { uint32_t *w = (uint32_t *)code + MP_HIPATCH[j]; *w = (*w & 0xffff0000u) | (hi & 0xffffu); }
    for (int k = 0; k < 2; k++)
      for (int p = 0; p < MP_NPASSES; p++) build_table((uint32_t *)(tables + k * 0x10000 + p * 0x300), &MP_PASSES[p], k);
    memset(s->slot_words, 0, sizeof s->slot_words); memset(s->slot_ov, 0, sizeof s->slot_ov); memset(s->slot_rc, 0, sizeof s->slot_rc);
    memset(s->slot_cap, 0, sizeof s->slot_cap);
    s->slot_words[0] = build_stream((uint32_t *)streams, 0, 0, 0);
    s->slot_words[1] = build_stream((uint32_t *)(streams + MH_STREAM_SLOT), 1, 0, 0);
    s->slot_words[2] = build_stream((uint32_t *)(streams + 2 * MH_STREAM_SLOT), 0, 1, 0);
    s->slot_words[3] = build_stream((uint32_t *)(streams + 3 * MH_STREAM_SLOT), 0, 0, 1);
    s->slot_words[4] = build_stream((uint32_t *)(streams + 4 * MH_STREAM_SLOT), 1, 0, 1);
    for (int k = 0; k < 2; k++) { s->slot_ov[k][0] = g_ov_off[k][0]; s->slot_ov[k][1] = g_ov_off[k][1]; s->slot_ov[k][2] = g_ov_off[k][2]; s->slot_ov[3 + k][0] = g_ov_solo[k]; s->slot_rc[k] = g_rc_off[k]; }
    s->off_stream = MP_OFF_STREAM; s->off_ui = MP_OFF_UI; s->nvar = 1; s->solo0 = 3; s->pipe_kind = 0;
    fprintf(f, "MihawkGen listas: k0=%u k1=%u foto=%u so jogo=%u/%u palavras\n", s->slot_words[0], s->slot_words[1], s->slot_words[2], s->slot_words[3], s->slot_words[4]);
    static uint8_t zero[0x1000];
    ok = upload(pid, g_va + MP_OFF_CODE, code, sizeof MP_CODE, f, "codigo") == 0 &&
         upload(pid, g_va + MP_OFF_TABLES, tables, 0x20000, f, "tabelas") == 0 &&
         upload(pid, g_va + MP_OFF_MARK, zero, sizeof zero, f, "marcas") == 0 &&
         upload(pid, g_va + MP_OFF_STREAM, streams, 5 * MH_STREAM_SLOT, f, "listas") == 0 &&
         upload(pid, g_va + MP_OFF_UI + 4096, FONT, FONT_LEN, f, "fonte") == 0 &&
         upload(pid, g_va + MP_OFF_WEIGHTS, WEIGHTS, WEIGHTS_LEN, f, "pesos") == 0;
    if (ok) {   /* confere uma amostra de cada regiao */
      uint32_t a[4];
      kernel_proc_copyout(pid, g_va + MP_OFF_CODE, a, 16); ok &= !memcmp(a, code, 16);
      kernel_proc_copyout(pid, g_va + MP_OFF_WEIGHTS + WEIGHTS_LEN - 16, a, 16); ok &= !memcmp(a, WEIGHTS + WEIGHTS_LEN - 16, 16);
      fprintf(f, "conferencia ok=%d\n", ok);
    }
    if (ok) {
      pipe_publish(pid, s);
    }
  free(code); free(tables); free(streams);
  return ok;
}
/* protecao contra queda na montagem de um modo: marcador com o tipo; apagado depois de 15 s gerando quadros */
#define MODE_GUARD "/data/lpz/modo_em_teste"
static int g_guard_msg = -2, g_guard_on, g_guard_t = -1; static uint64_t g_guard_frames;
static void guard_set(uint32_t kind) {
  FILE *gm = fopen(MODE_GUARD, "w"); if (gm) { fprintf(gm, "%u\n", kind); fclose(gm); }
  g_guard_on = 0; g_guard_t = -1;                        /* o laco principal arma a contagem */
}
static uint32_t want_kind(void) { if (!g_has_lsfg) return g_set.modo == 7 ? 9u : 0u;
  return g_set.modo == 7 ? 9u : g_set.modo == 6 ? 8u : g_set.modo == 5 ? 7u : g_set.modo == 4 ? 5u : g_set.modo == 3 ? 6u : g_set.modo == 2 ? 4u : g_set.modo == 1 ? 1u + (uint32_t)g_set.fluxo : 0u; }
static uint64_t kind_size(uint32_t kind) { return kind ? LP_PIPES[kind - 1]->total : MP_OFF_TOTAL; }
/* espaco que sobra na lista do jogo a cada quadro (os quadros pulados acontecem quando falta) */
static int g_cb_logged;
static void space_report(FILE *f, struct mh_state *s) {
  fprintf(f, "espaco na lista (palavras): minimo=%u pulados=%lu margem=%u pedidos=%u ok=%u\n  por faixa de 1024:", s->sp_min, s->skip_space, s->margin, s->grow_calls, s->grow_ok);
  for (int i = 0; i < 16; i++) fprintf(f, " %u", s->sp_hist[i]);
  fprintf(f, "\n");
  if (s->cb_dumped && !g_cb_logged) {
    g_cb_logged = 1; fprintf(f, "estrutura da lista:");
    for (int i = 0; i < 16; i++) fprintf(f, " %#lx", s->cb_dump[i]);
    fprintf(f, "\n");
  }
}

/* procura na memoria do jogo os descritores (T#) das texturas de vetores de movimento (16_16_FLOAT) e de
 * profundidade (32_FLOAT, arranjo Z) do tamanho de tela; fica com a mais referenciada de cada */
static uint64_t g_dp_good;   /* profundidade que ja mostrou conteudo com o jogo rodando: TRAVADA (nunca mais troca) */
#define DP_KNOWN 0x105e820000ULL   /* a profundidade do jogo dirigindo (mesmo endereco em todas as sessoes; a outra e a do menu) */
/* (1440p nativo, do thegl0w 928b7ba) a camada do HUD no 1440p nativo (mesmo endereco nas sessoes p27 e p29, como o DP_KNOWN) */
#define HUD_KNOWN_NAT 0xfbe7460000ULL
/* (1440p nativo, do thegl0w 643f57c) p27, p29 e p32 morreram com a GPU parada no vg_ext, o 1o passe que le as texturas do jogo
 * pelos descritores achados na varredura. No nativo nao ha endereco de profundidade conhecido: um descritor velho cuja
 * memoria o jogo ja nao mapeia derruba a GPU. Cada textura escolhida tem que estar dentro da memoria mapeada do jogo
 * (entradas seguidas do vmmap); a que nao estiver sai (vetores/profundidade: a frame gen espera). */
static int vm_covers(pid_t pid, uint64_t a, uint64_t len) {   /* 1 coberto, 0 nao, -1 nao deu para saber */
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid}; size_t sz = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz = sz * 4 / 3; char *map = malloc(sz); if (!map) return -1;
  if (sysctl(mib, 4, map, &sz, NULL, 0)) { free(map); return -1; }
  uint64_t end = a + len;
  for (int hop = 0; hop < 256 && a < end; hop++) {
    int adv = 0;
    for (char *p = map; p < map + sz;) {
      struct kinfo_vmentry *e = (struct kinfo_vmentry *)p; if (e->kve_structsize <= 0) break; p += e->kve_structsize;
      if (a >= e->kve_start && a < e->kve_end) { a = e->kve_end; adv = 1; break; }
    }
    if (!adv) break;
  }
  free(map); return a >= end;
}
static int ext_mapped(pid_t pid, FILE *f, int e) {
  if (!g_ext_addr[e]) return 1;
  uint64_t bpp = (e >= 2 && e <= 5 && g_ext_fmt[e] == 71) ? 8 : 4, len = ((uint64_t)g_ext_w[e] * g_ext_h[e] * bpp + 0xffff) & ~0xffffULL;
  int r = vm_covers(pid, g_ext_addr[e], len), rm = 1;
  uint64_t meta = (uint64_t)(g_ext_desc[e][7] & 0x00ffffffu) << 16;   /* metadados de compressao (palavra 7 do descritor) */
  if (meta) rm = vm_covers(pid, meta, 0x10000);
  if (rm == 0) fprintf(f, "  textura %d %#lx: metadados %#lx fora da memoria mapeada (so aviso)\n", e, g_ext_addr[e], meta);
  if (r == 0) { fprintf(f, "  textura %d %#lx (%ux%u) fora da memoria mapeada do jogo: descartada\n", e, g_ext_addr[e], g_ext_w[e], g_ext_h[e]); return 0; }
  return 1;
}
struct ext_c { uint64_t base; uint32_t fmt, sw, w, h, n, d[8]; uint64_t descriptor_at; };
#define LPZ_POWER_POLL_MS 20

static int poll_power_detach(void) {
  if (detach_pending) return 1;
  struct lpz_shell_state state = lpz_shell_read(&shell);
  if (lpz_shell_working(state)) return 0;
  detach_state = state;
  return detach_pending = 1;
}

static int stop_game_work(pid_t pid) {
  return poll_power_detach() || game_state(pid) != 0;
}
static int ext_scan(pid_t pid, FILE *f) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, pid}; size_t sz = 0;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return 0;
  sz = sz * 4 / 3; char *map = malloc(sz);
  if (!map || sysctl(mib, 4, map, &sz, NULL, 0)) { free(map); return 0; }
  static struct ext_c c[256]; int nc = 0;
  static struct { uint64_t base; uint32_t fmt, sw, w, h, w6, w7, n; } x[768]; int nx = 0;   /* diagnostico: tudo no tamanho de render */
  const uint32_t CH = 1 << 20; uint8_t *buf = malloc(CH);
  time_t t0 = time(NULL); uint64_t total = 0;
  uint64_t next_poll = 0;
  for (char *p = map; buf && p < map + sz;) {
    struct kinfo_vmentry *e = (struct kinfo_vmentry *)p;
    if (e->kve_structsize <= 0) break;
    p += e->kve_structsize;
    uint64_t len = e->kve_end - e->kve_start;
    if (!(e->kve_protection & 1) || len > (2ULL << 30) || e->kve_start < 0x1000000000ULL || e->kve_start >= 0x1100000000ULL) continue;
    for (uint64_t off = 0; off < len; off += CH) {
      uint64_t now = lpz_monotonic_ms();
      if (now >= next_poll) {
        if (stop_game_work(pid)) goto interrupted;
        next_poll = now + LPZ_POWER_POLL_MS;
      }
      uint32_t n = len - off < CH ? (uint32_t)(len - off) : CH;
      if (kernel_proc_copyout(pid, e->kve_start + off, buf, n)) break;
      total += n;
      const uint32_t *wv = (const uint32_t *)buf;
      for (uint32_t i = 0; i + 8 <= n / 4; i++) {
        uint32_t w1 = wv[i + 1], w2 = wv[i + 2], w3 = wv[i + 3];
        if ((w3 >> 28) != 9) continue;
        uint32_t fmt = (w1 >> 20) & 0x1ff, sw = (w3 >> 20) & 0x1f;
        { uint32_t xw = ((w2 & 0x3fff) << 2 | w1 >> 30) + 1, xh = ((w2 >> 14) & 0x3fff) + 1;
          if (xw >= 1900 && xw <= 2400 && xh >= 1060 && xh <= 1320) {
            uint64_t xb = ((uint64_t)wv[i] << 8) | ((uint64_t)(w1 & 0xff) << 40); uint32_t x6 = wv[i + 6] & 0x00ff0000u; int j;
            for (j = 0; j < nx; j++) if (x[j].base == xb && x[j].fmt == fmt && x[j].w6 == x6) { x[j].n++; break; }
            if (j == nx && nx < 768) { x[nx].base = xb; x[nx].fmt = fmt; x[nx].sw = sw; x[nx].w = xw; x[nx].h = xh; x[nx].w6 = x6; x[nx].w7 = wv[i + 7]; x[nx].n = 1; nx++; }
          } }
        int col4k = (fmt == 56 || fmt == 50 || fmt == 36 || fmt == 71) && sw == 27;
        if (!((fmt == 29 && sw == 27) || (fmt == 22 && sw == 24) || col4k)) continue;
        uint32_t w = ((w2 & 0x3fff) << 2 | w1 >> 30) + 1, h = ((w2 >> 14) & 0x3fff) + 1;
        if (w < 1280 || h < 720 || w > 3840 || h > 2160 || (long)w * 9 - (long)h * 16 > (long)w / 8 || (long)h * 16 - (long)w * 9 > (long)w / 8) continue;
        uint64_t base = ((uint64_t)wv[i] << 8) | ((uint64_t)(w1 & 0xff) << 40);
        /* (0056, do thegl0w, fork true-1440p b5834ca) palavras 6-7 tem que parecer de descritor: palavra 6 so bits 16-23
         * (0x7b0000 / 0x6b0000 / 0x280000), palavra 7 zero ou os metadados de compressao logo depois da textura (ate 256 MB).
         * Uma copia de 8 palavras com lixo depois das 6 primeiras e o bit 20 ligado substituia a certa (regra do HDR abaixo) e
         * a GPU lia metadados de endereco errado. Nos reports: 10 de 113 sessoes escolheram um desses (quadradinhos, #79) */
        { uint32_t w6 = wv[i + 6], w7 = wv[i + 7]; uint64_t meta = (uint64_t)(w7 & 0x00ffffffu) << 16;
          if ((w6 & 0xff00ffffu) || (w7 && ((w7 & 0xff000000u) || meta <= base || meta - base > 0x10000000ULL))) continue; }
        int j; for (j = 0; j < nc; j++) if (c[j].base == base && c[j].fmt == fmt) { c[j].n++;
          /* (30/11, HDR) a mesma textura aparece com 2 descritores (palavra 6 = 0x7b0000 e 0x6b0000). Em SDR o 1o achado era
           * o 0x7b e os vetores vinham certos; em HDR o 1o e o 0x6b e vinham com lixo. Fica o que tem o bit 20. */
          if ((wv[i + 6] & 0x00100000u) && !(c[j].d[6] & 0x00100000u)) {
            memcpy(c[j].d, wv + i, sizeof c[j].d);
            c[j].descriptor_at = e->kve_start + off + (uint64_t)i * 4;
          }
          break; }
        if (j == nc && nc < 256) {
          c[nc] = (struct ext_c){base, fmt, sw, w, h, 1, {0}, e->kve_start + off + (uint64_t)i * 4};
          memcpy(c[nc].d, wv + i, sizeof c[nc].d);
          nc++;
        }
      }
    }
    if (time(NULL) - t0 > 60) break;
  }
  free(buf); free(map);
  if (!access("/data/lpz/diag_texturas", F_OK)) {   /* diagnostico: lista completa (em HDR os vetores chegam com lixo) */
    for (int j = 0; j < nx; j++) if (x[j].n >= 3) fprintf(f, "  tex base=%#lx fmt=%u sw=%u %ux%u w6=%#x meta=%#x vezes=%u\n", x[j].base, x[j].fmt, x[j].sw, x[j].w, x[j].h, x[j].w6, x[j].w7, x[j].n);
    fprintf(f, "  (texturas no tamanho de render: %d variantes)\n", nx);
  }
  int best[2] = {-1, -1};
  for (int j = 0; j < nc; j++) {   /* escolha grudada: a textura em uso continua se ainda existir (>= 20 referencias) */
    int e = c[j].fmt == 29 ? 0 : 1;
    if (g_ext_addr[e] && c[j].base == g_ext_addr[e] && c[j].n >= 20) best[e] = -2 - j;
    if (c[j].n >= 3) fprintf(f, "  candidato %s base=%#lx %ux%u sw=%u vezes=%u\n", e ? "profundidade" : "vetores", c[j].base, c[j].w, c[j].h, c[j].sw, c[j].n);
    if (e == 0 && best[0] > -2 && (best[0] < 0 || c[j].n > c[best[0]].n)) best[0] = j;
  }
  if (best[0] <= -2) best[0] = -2 - best[0];
  int stick1 = -1; for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && g_ext_addr[1] && c[j].base == g_ext_addr[1] && c[j].n >= 20) stick1 = j;
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h)
    if (best[1] < 0 || c[j].n > c[best[1]].n) best[1] = j;
  if (stick1 >= 0 && best[0] >= 0 && c[stick1].w == c[best[0]].w && c[stick1].h == c[best[0]].h) best[1] = stick1;
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && c[j].base == DP_KNOWN && c[j].n >= 3 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h) best[1] = j;   /* a conhecida primeiro */
  for (int j = 0; j < nc; j++) if (g_dp_good && c[j].fmt == 22 && c[j].base == g_dp_good && c[j].n >= 3 && best[0] >= 0 && c[j].w == c[best[0]].w && c[j].h == c[best[0]].h) best[1] = j;
  int alt = -1;   /* a outra candidata (a GPU conta o conteudo das duas; o injetor fica com a que tem) */
  for (int j = 0; j < nc; j++) if (c[j].fmt == 22 && best[1] >= 0 && j != best[1] && c[j].base != c[best[1]].base && c[j].n >= 20 && c[j].w == c[best[1]].w && c[j].h == c[best[1]].h)
    if (alt < 0 || c[j].n > c[alt].n) alt = j;
  g_ext_cnt[0] = best[0] >= 0 ? c[best[0]].n : 0; g_ext_cnt[1] = best[1] >= 0 ? c[best[1]].n : 0;
  /* candidatas a cena sem HUD: texturas de cor 4K (fora os buffers de tela), as 4 mais referenciadas */
  uint64_t hud_prev = g_ext_addr[2];   /* (0027) a camada do HUD ja escolhida fica, se ainda estiver entre as candidatas */
  for (int e = 2; e < 6; e++) g_ext_addr[e] = 0;
  /* (1440p, do thegl0w) no nativo o pos/UI e a camada do HUD sao do tamanho da saida (2560x1440); sem nativo, 4K */
  const uint32_t hw = g_native ? g_out_w : 3840u, hh = g_native ? g_out_h : 2160u;
  for (int e = 2; e < 6; e++) {
    int bj = -1;
    if (e == 2 && g_native) {   /* (928b7ba) no jogo as texturas 2560x1440 da propria cena (G-buffer) tem mais referencias que a
                                 * camada do HUD: a mais referenciada virava cena e o HUD entortava (p29). Fica o endereco
                                 * conhecido, senao a escolha anterior enquanto existir */
      int prev = -1;
      for (int j = 0; j < nc; j++) {
        if (c[j].fmt != 56 || c[j].w != hw || c[j].h != hh) continue;
        if (c[j].base == HUD_KNOWN_NAT) { bj = j; break; }
        if (hud_prev && c[j].base == hud_prev && c[j].n >= 3) prev = j;
      }
      if (bj < 0) bj = prev;
      if (bj >= 0) fprintf(f, "  camada do HUD (1440p nativo): %#lx %s\n", c[bj].base, c[bj].base == HUD_KNOWN_NAT ? "(endereco conhecido)" : "(a mesma de antes)");
    }
    if (bj < 0)
    for (int j = 0; j < nc; j++) {
      if (!(c[j].fmt == 56 || (e > 2 && (c[j].fmt == 50 || c[j].fmt == 36 || c[j].fmt == 71))) || c[j].w != hw || c[j].h != hh) continue;   /* a 1a (camada do HUD) e RGBA8 */
      if (c[j].base == g_game[0] || c[j].base == g_game[1] || c[j].base == g_gen) continue;
      int used = 0; for (int q = 2; q < e; q++) if (g_ext_addr[q] == c[j].base) used = 1;
      if (!used && (bj < 0 || c[j].n > c[bj].n)) bj = j;
      if (e == 2 && hud_prev && c[j].base == hud_prev && c[j].fmt == 56) { bj = j; break; }   /* (0027) no mapa a mais usada e a do mapa */
    }
    if (bj < 0) break;
    g_ext_addr[e] = c[bj].base; g_ext_w[e] = c[bj].w; g_ext_h[e] = c[bj].h; g_ext_sw[e] = c[bj].sw; g_ext_fmt[e] = c[bj].fmt; g_ext_n[e] = c[bj].n;
    g_ext_descriptor_at[e] = c[bj].descriptor_at;
    for (int q = 0; q < 8; q++) g_ext_desc[e][q] = c[bj].d[q];
    fprintf(f, "  cena sem HUD? candidata %d: %#lx formato %u vezes %u\n", e - 2, c[bj].base, c[bj].fmt, c[bj].n);
  }
  fprintf(f, "varredura: %.0f MiB em %ld s\n", total / 1048576.0, (long)(time(NULL) - t0));
  for (int e = 0; e < 2; e++) if (best[e] >= 0) {
    g_ext_addr[e] = c[best[e]].base; g_ext_w[e] = c[best[e]].w; g_ext_h[e] = c[best[e]].h; g_ext_sw[e] = c[best[e]].sw;
    g_ext_descriptor_at[e] = c[best[e]].descriptor_at;
    for (int q = 0; q < 8; q++) g_ext_desc[e][q] = c[best[e]].d[q];
    fprintf(f, "  descritor:"); for (int q = 0; q < 8; q++) fprintf(f, " %08x", g_ext_desc[e][q]); fprintf(f, "\n");
    if (e == 0) {   /* diagnostico de HDR: a mesma textura de vetores lida de outras 2 formas (so para a captura) */
      for (int v = 7; v <= 8; v++) { g_ext_addr[v] = g_ext_addr[0]; g_ext_w[v] = g_ext_w[0]; g_ext_h[v] = g_ext_h[0]; g_ext_sw[v] = g_ext_sw[0]; memcpy(g_ext_desc[v], g_ext_desc[0], sizeof g_ext_desc[0]); }
      g_ext_desc[7][6] &= 0x000fffffu; g_ext_desc[7][7] = 0;     /* 7: CRU - sem compressao (bits 20-23 e endereco dos metadados zerados) */
      g_ext_desc[8][6] &= ~0x00100000u;                          /* 8: com compressao, sem o bit 20 (o descritor 0x6b) */
    }
    fprintf(f, "escolhido %s: %#lx %ux%u\n", e ? "profundidade" : "vetores", g_ext_addr[e], g_ext_w[e], g_ext_h[e]);
  }
  g_ext_addr[6] = 0;
  if (alt >= 0) { g_ext_descriptor_at[6] = c[alt].descriptor_at; g_ext_addr[6] = c[alt].base; g_ext_w[6] = c[alt].w; g_ext_h[6] = c[alt].h; g_ext_sw[6] = c[alt].sw; for (int q = 0; q < 8; q++) g_ext_desc[6][q] = c[alt].d[q];
                  fprintf(f, "  outra candidata a profundidade: %#lx\n", g_ext_addr[6]); }
  if (g_native) {   /* (643f57c) calibracao: o buffer de tela do proprio jogo tem que aparecer mapeado, senao o vmmap nao lista a memoria da GPU */
    int cal = g_game[0] ? vm_covers(pid, g_game[0], (uint64_t)g_out_w * g_out_h * 4) : -1, bad = 0;
    if (cal != 1) fprintf(f, "  conferencia da memoria: o buffer de tela %#lx nao aparece no mapa (%d): conferencia desligada\n", g_game[0], cal);
    else {
      for (int e = 0; e <= 6; e++) if (!ext_mapped(pid, f, e)) { g_ext_addr[e] = 0; if (!e) g_ext_addr[7] = g_ext_addr[8] = 0; if (e < 2) { g_ext_cnt[e] = 0; best[e] = -1; } bad++; }
      fprintf(f, "  texturas conferidas na memoria mapeada: %s\n", bad ? "alguma descartada" : "todas ok");
    }
  }
  return best[0] >= 0 || best[1] >= 0;

interrupted:
  free(buf);
  free(map);
  scan_interrupted = 1;
  return 0;
}
/* refaz as tabelas de descritores e as listas (depois de achar as texturas do jogo) */
static int lsfg_rebuild(pid_t pid, FILE *f, struct mh_state *s) {
  uint64_t tbl_bytes = 2ULL * LP_NVAR * g_lp->npasses * (uint64_t)g_lp->table_sz;
  uint8_t *tables = calloc(1, tbl_bytes), *streams = calloc(1, 8 * MH_STREAM_SLOT);
  if (!tables || !streams) { free(tables); free(streams); return 0; }
  for (int k = 0; k < 2; k++) for (int h = 0; h < LP_NVAR; h++) for (uint32_t p = 0; p < g_lp->npasses; p++)
    lp_build_table((uint32_t *)(tables + ((uint64_t)(k * LP_NVAR + h) * g_lp->npasses + p) * (uint64_t)g_lp->table_sz), &g_lp->passes[p], k);
  /* (1440p, do thegl0w e1d36a8) frame gen ligada: as tabelas e listas eram reescritas no lugar com a GPU podendo rodar elas.
   * No nativo as candidatas a HUD mudam quase toda busca (p29 t=120: GPU parou no vg_ext logo depois das tabelas, o jogo
   * fechou). Pausa antes: a lista "so o jogo" nao usa esses descritores; depois de 3 dela, nenhuma lista normal esta
   * rodando. Envio que falhar deixa a frame gen em pausa (g_rb_hold) e o laco tenta de novo; volta so com um completo. */
  if (lp_out_small() && s->stage == 5) {
    int32_t z = 0; uint32_t s0 = 0, s1 = 0; int i;
    kernel_proc_copyin(pid, &z, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fg_on), 4); g_rb_hold = 1;
    kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, solo_frames), &s0, 4);
    for (i = 0; i < 50; i++) { usleep(10000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, solo_frames), &s1, 4); if (s1 - s0 >= 3) break; }
    usleep(20000);
    fprintf(f, "  refazer: frame gen em pausa (%u quadros so do jogo em %d0 ms)\n", s1 - s0, i + 1);
  }
  if (g_native && (!g_ext_addr[0] || !g_ext_addr[1])) {   /* (643f57c) vetores ou profundidade descartados (fora do mapa): nada para rodar */
    if (s->stage == 5) g_rb_hold = 1;
    fprintf(f, "  refazer: sem vetores ou profundidade validos, frame gen fica em pausa (nova busca em 5 s)\n");
    free(tables); free(streams); return 0;
  }
  int ok = upload(pid, g_va + g_lp->off_tables, tables, tbl_bytes, f, "tabelas") == 0;
  if (ok && g_lp->need_ext) {                            /* o tamanho da textura do jogo vai nas listas (push) */
    for (int k = 0; k < 2; k++) {
      uint32_t ovn;
      for (int h = 0; h < LP_NVAR; h++) { int slot = k * LP_NVAR + h;
        s->slot_words[slot] = lp_build_stream((uint32_t *)(streams + slot * MH_STREAM_SLOT), k, h, 0, s->slot_ov[slot], &ovn, s->slot_cap[slot]); }
      s->slot_words[6 + k] = lp_build_stream((uint32_t *)(streams + (6 + k) * MH_STREAM_SLOT), k, 0, 1, s->slot_ov[6 + k], &ovn, s->slot_cap[6 + k]);
    }
    ok = upload(pid, g_va + g_lp->off_stream, streams, 8 * MH_STREAM_SLOT, f, "listas") == 0;
    if (ok && s->pipe_kind == 9) lp_dbl_setup(pid, f, s);
    if (ok) pipe_publish(pid, s);
  }
  free(tables); free(streams);
  if (g_rb_hold) {
    if (ok) { g_rb_hold = 0; apply_live(pid); }   /* completo: a frame gen volta como o menu diz */
    else fprintf(f, "  refazer falhou: frame gen fica em pausa, nova tentativa em 5 s\n");
  }
  return ok;
}
/* captura (diagnostico): no proximo quadro a secao de captura roda; depois copia os 3 recortes para arquivos */
static int g_cap_n;
static int cap_once(pid_t pid, FILE *f, struct mh_state *s, const char *pre, int quiet) {
  if (s->pipe_kind < 1 || s->pipe_kind > LP_NPIPES || !LP_PIPES[s->pipe_kind - 1]->cap_img[0]) {
    fprintf(f, "captura: so nos modos com captura\n"); notify("LPZ：画面捕获需要启用防护模式"); return 0;
  }
  const struct lp_pipe *lp = LP_PIPES[s->pipe_kind - 1];
  if (!g_ext_addr[0] && !g_ext_addr[1]) {
    notify("LPZ：正在扫描游戏运动矢量...");
    if (ext_scan(pid, f)) lsfg_rebuild(pid, f, s);
  }
  if (stop_game_work(pid)) return 0;
  uint32_t before = s->cap_done, one = 1, now = before;
  kernel_proc_copyin(pid, &one, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, cap_req), 4);
  for (int i = 0; i < 60 && now == before; i++) { usleep(50000); kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, cap_done), &now, 4); }
  if (now == before) { fprintf(f, "captura: o quadro nao rodou\n"); return 0; }
  usleep(quiet ? 60000 : 200000);
  static const char *nome0[8] = {"anterior", "atual", "gerado", "vetores", "profundidade", "x", "x", "x"};
  static const char *nome2[8] = {"anterior", "atual", "gerado", "cand0", "cand1", "cand2", "cand3", "x"};
  static const char *nome3[8] = {"anterior", "atual", "gerado", "gerado_zoom", "profundidade", "vetores", "x", "x"};
  static const char *nome1[8] = {"anterior", "atual", "vetores", "profundidade", "prof_anterior", "x", "x", "x"};
  static const char *nome5[8] = {"gerado", "zoom_gerado", "zoom_atual", "legenda_gerado", "hud", "profundidade", "x", "x"};
  const char *const *nome = IS_LPCAP(lp) ? nome1 : (IS_MG(lp) || lp == &LG50) ? nome5 : (lp == &VGP || lp == &LH50) ? nome2 : nome0;
  size_t bmax = 2304 * 1296 * 4;   /* (1440p) ou a maior captura do pipe */
  for (int j = 0; j < 8; j++) if (lp->cap_img[j]) { size_t n = (size_t)lp->images[lp->cap_img[j]].w * lp->images[lp->cap_img[j]].h * 4; if (n > bmax) bmax = n; }
  uint8_t *b = malloc(bmax); if (!b) return 0;
  for (int j = 0; j < 8; j++) {
    if (!lp->cap_img[j]) continue;
    uint64_t a = s->va + lp->off_images + lp->images[lp->cap_img[j]].off;
    uint32_t cw = lp->images[lp->cap_img[j]].w, ch = lp->images[lp->cap_img[j]].h; size_t len = (size_t)cw * ch * 4;
    char path[96]; snprintf(path, sizeof path, "%s%s.rgba", pre, nome[j]);
    int rc = kernel_proc_copyout(pid, a, b, len);
    FILE *o = rc ? NULL : fopen(path, "wb"); if (o) { fwrite(b, 1, len, o); fclose(o); }
    if (!quiet || rc) fprintf(f, "captura: %s %ux%u rc=%d\n", path, cw, ch, rc);
  }
  free(b);
  return 1;
}
static void capture(pid_t pid, FILE *f, struct mh_state *s) {
  char pre[64]; snprintf(pre, sizeof pre, "/data/lpz/cap%d_", ++g_cap_n);
  if (cap_once(pid, f, s, pre, 0)) notify("LPZ：画面捕获完成");
}
/* gravacao (diagnostico): 60 capturas, uma por segundo, em /data/lpz/rec/NN_*.rgba */
static void record(pid_t pid, FILE *f, struct mh_state *s) {
  mkdir("/data/lpz/rec", 0777);
  notify("LPZ：开始录制 60 秒画面");
  fprintf(f, "gravacao: comeco\n");
  struct timespec t0, tn; clock_gettime(CLOCK_MONOTONIC, &t0);
  int ok = 0;
  for (int i = 0; i < 60; i++) {
    char pre[64]; snprintf(pre, sizeof pre, "/data/lpz/rec/%02d_", i);
    ok += cap_once(pid, f, s, pre, 1);
    for (;;) { clock_gettime(CLOCK_MONOTONIC, &tn); if ((tn.tv_sec - t0.tv_sec) * 1000 + (tn.tv_nsec - t0.tv_nsec) / 1000000 >= (i + 1) * 1000) break; usleep(20000); }
  }
  fprintf(f, "gravacao: %d de 60 capturas\n", ok);
  notify("LPZ：录制完成");
}
/* tempo na GPU da nossa lista (relogio da GPU gravado no comeco, antes da montagem e no fim) */
static uint64_t g_ts_last0, g_ts_n, g_ts_sum, g_ts_max, g_ts_cmp_sum, g_ts_per_sum, g_ts_per_n;
static uint64_t g_prof_sum[24], g_prof_cnt[24];
static void gpu_time_sample(pid_t pid, struct mh_state *s) {
  uint64_t v[3]; if (kernel_proc_copyout(pid, s->va + g_lp->off_mark + 0x200, v, sizeof v)) return;
  if (!v[0] || v[0] == g_ts_last0 || v[2] < v[0] || v[2] - v[0] > 100000000ULL) return;
  if (g_ts_last0 && v[0] > g_ts_last0 && v[0] - g_ts_last0 < 10000000ULL) { g_ts_per_sum += v[0] - g_ts_last0; g_ts_per_n++; }
  g_ts_last0 = v[0];
  uint64_t d = v[2] - v[0]; g_ts_n++; g_ts_sum += d; if (d > g_ts_max) g_ts_max = d;
  if (v[1] > v[0] && v[1] < v[2]) g_ts_cmp_sum += v[2] - v[1];
  /* perfil por passe (30/11): marcas em mk + 0x300; duracao = ate a proxima marca deste quadro (ou o fim da lista) */
  uint64_t pt[24];
  if (g_prof_n > 0 && !kernel_proc_copyout(pid, s->va + g_lp->off_mark + 0x300, pt, sizeof pt)) {
    for (int a = 0; a < g_prof_n; a++) {
      if (pt[a] < v[0] || pt[a] > v[2]) continue;           /* marca de outro quadro (passe que nao rodou neste) */
      uint64_t nx = v[2];
      for (int b = 0; b < g_prof_n; b++) if (b != a && pt[b] > pt[a] && pt[b] <= v[2] && pt[b] < nx) nx = pt[b];
      g_prof_sum[a] += nx - pt[a]; g_prof_cnt[a]++;
    }
  }
}
static void gpu_time_report(FILE *f) {
  if (!g_ts_n) return;
  /* relogio: assume 100 MHz; confere pelo intervalo entre quadros (deveria dar ~33,3 ms) */
  double per = g_ts_per_n ? (double)g_ts_per_sum / g_ts_per_n / 100000.0 : 0;
  fprintf(f, "GPU nossa lista: media %.2f ms, max %.2f ms, parte com vetores (+contador) %.2f ms (%lu quadros; intervalo entre quadros %.1f ms a 100 MHz)\n",
          g_ts_sum / (double)g_ts_n / 100000.0, g_ts_max / 100000.0, g_ts_cmp_sum / (double)g_ts_n / 100000.0, g_ts_n, per);
  fprintf(f, "perfil (passe:grupos=ms):");
  for (int a = 0; a < g_prof_n; a++) {
    const struct lp_pass *p = &g_lp->passes[g_prof_pass[a]];
    if (g_prof_cnt[a] && (uint32_t)g_prof_pass[a] < g_lp->npasses) fprintf(f, " %d:k%d:%ux%u=%.2f", g_prof_pass[a], p->k, p->gx, p->gy, g_prof_sum[a] / (double)g_prof_cnt[a] / 100000.0);
    g_prof_sum[a] = g_prof_cnt[a] = 0;
  }
  fputc(10, f);
  g_ts_n = g_ts_sum = g_ts_max = g_ts_cmp_sum = g_ts_per_sum = g_ts_per_n = 0;
}
/* v1.2: durante o jogo, confere o que a frame gen precisa (motion blur desligado, resolucao interna do LPZ, ate 60%).
 * Se outro payload mudou (ex.: um unlocker que reaplica as dele), restaura com o jogo congelado um instante e avisa
 * uma vez. Bytes desconhecidos ficam como estao (o boot3 ja avisou na abertura). */
static int g_enf_warned;
static void enforce_needs(pid_t pid, FILE *f, uint64_t calls) {
  /* seguranca: so com o jogo vivo e entregando quadros (fechando, travado ou carregando: nao mexe) */
  static uint64_t last_calls;
  int alive = calls != last_calls; last_calls = calls;
  if (!alive || find_game() != pid) return;
  static const uint32_t MB_RVA[2] = {0x4067792u, 0x64bbf36u};
  static const uint8_t MB_ORIG[6] = {0x8a, 0x80, 0x28, 0x05, 0x00, 0x00}, MB_PATCH[6] = {0x30, 0xc0, 0x90, 0x90, 0x90, 0x90};
  static const uint8_t RES_ORIG[18] = {0xc4, 0xe2, 0x79, 0x18, 0x05, 0x23, 0x0c, 0x99, 0x03, 0xc5, 0xf8, 0x13, 0x87, 0x90, 0x00, 0x00, 0x00, 0xc3};
  static const uint8_t RES_TAIL[13] = {0x89, 0x87, 0x90, 0x00, 0x00, 0x00, 0x89, 0x87, 0x94, 0x00, 0x00, 0x00, 0xc3};
  float fv = RES_VAL[g_res_boot] / 100.0f;
  uint8_t want[18]; want[0] = 0xb8; memcpy(want + 1, &fv, 4); memcpy(want + 5, RES_TAIL, 13);
  /* (1440p/1080p) a escala que o boot3 usou: nativo = res1440n_pct (sempre escrita); saida 1440p sem nativo = res_1440 abaixo de
   * 2/3, senao a do jogo (67 = original, nunca acima: 0.67 crashou) */
  if (lp_out_1080() && g_native) { fv = res1080n_pct() / 100.0f; memcpy(want + 1, &fv, 4); }   /* (1080p) a mesma conta do boot3 */
  else if (lp_out_1440() && g_native) { fv = res1440n_pct() / 100.0f; memcpy(want + 1, &fv, 4); }
  else if (lp_out_1440()) { if (res1440_pct() >= 67) memcpy(want, RES_ORIG, 18); else { fv = res1440_pct() / 100.0f; memcpy(want + 1, &fv, 4); } }
  uint8_t cur[18]; int fix_mb[2] = {0, 0}, fix_res = 0;
  for (int i = 0; i < 2; i++) if (!kernel_proc_copyout(pid, BASE + MB_RVA[i], cur, 6) && !memcmp(cur, MB_ORIG, 6)) fix_mb[i] = 1;
  if (!kernel_proc_copyout(pid, BASE + 0x62eadc0u, cur, 18) && memcmp(cur, want, 18) &&
      (!memcmp(cur, RES_ORIG, 18) || (cur[0] == 0xb8 && !memcmp(cur + 5, RES_TAIL, 13)))) fix_res = 1;
  if (!fix_mb[0] && !fix_mb[1] && !fix_res) return;
  if (g_game_paused) return;   /* (0008) jogo suspenso: nao mexe */
  int frozen = !kill(pid, SIGSTOP); g_self_stop = frozen;   /* (0008) o congelamento e nosso: as copias seguem */
  if (!frozen || find_game() != pid) { if (frozen) kill(pid, SIGCONT); g_self_stop = 0; return; }   /* nao congelou ou o jogo esta saindo: desiste */
  /* com o jogo parado, confere de novo: so escreve se os bytes ainda sao os esperados */
  for (int i = 0; i < 2; i++) if (fix_mb[i] && (kernel_proc_copyout(pid, BASE + MB_RVA[i], cur, 6) || memcmp(cur, MB_ORIG, 6))) fix_mb[i] = 0;
  if (fix_res && (kernel_proc_copyout(pid, BASE + 0x62eadc0u, cur, 18) || !(!memcmp(cur, RES_ORIG, 18) || (cur[0] == 0xb8 && !memcmp(cur + 5, RES_TAIL, 13))))) fix_res = 0;
  for (int i = 0; i < 2; i++) if (fix_mb[i]) write_code(pid, BASE + MB_RVA[i], MB_PATCH, 6);
  if (fix_res) write_code(pid, BASE + 0x62eadc0u, want, 18);
  kill(pid, SIGCONT); g_self_stop = 0;
  if (!fix_mb[0] && !fix_mb[1] && !fix_res) return;
  g_diag.enforced++;   /* (0011) */
  fprintf(f, "outro payload mudou o que a frame gen precisa (motion blur %d %d, resolucao %d): restaurado\n", fix_mb[0], fix_mb[1], fix_res);
  if (!g_enf_warned) { g_enf_warned = 1; notify("LPZ：检测到其他补丁修改了分辨率或动态模糊，已自动恢复"); }
}
/* troca de modo com o jogo rodando: a rotina no jogo desmonta (libera a memoria), depois aloca o tamanho do outro modo */
static int pipe_switch(pid_t pid, FILE *f, struct mh_state *s, uint32_t kind) {
#define SETF(field, val) do { __typeof__(s->field) _v = (val); kernel_proc_copyin(pid, &_v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), sizeof _v); } while (0)
  fprintf(f, "troca de modo -> %s %d%%\n", kind ? "LSFG" : "MihawkGen", kind ? LP_PIPES[kind - 1]->flow_pct : 0);
  { uint32_t tr = 0; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, disp_trip), &tr, 4);
    if (tr) { fprintf(f, "  recusada: a tela do jogo mudou, a frame gen so volta quando o jogo reabrir (0039)\n"); return 0; } }
  if (stop_game_work(pid)) return 0;
  SETF(req_stop, 1);
  int i;
  for (i = 0; i < 60; i++) {
    if (stop_game_work(pid)) return 0;
    usleep(50000);
    if (!kernel_proc_copyout(pid, MH_STATE_ADDR, s, sizeof *s) &&
        (s->stage == 9 || s->stage < 0)) break;
    usleep(50000);
  }
  if (stop_game_work(pid)) return 0;
  if (s->stage != 9) { fprintf(f, "  desmontagem: stage=%d\n", s->stage); return 0; }
  SETF(pipe_kind, kind); SETF(size, kind_size(kind));
  SETF(after_stop, 0); SETF(rate_mode, 0); SETF(hist, 0u);
  SETF(stage, 0); SETF(req_stop, 0);
  for (i = 0; i < 60; i++) {
    if (stop_game_work(pid)) return 0;
    usleep(50000);
    if (!kernel_proc_copyout(pid, MH_STATE_ADDR, s, sizeof *s) &&
        (s->stage == 3 || s->stage < 0)) break;
    usleep(50000);
  }
  if (stop_game_work(pid)) return 0;
  fprintf(f, "  alocacao: stage=%d rc_alloc=%#x va=%#lx stg=%#lx\n", s->stage, s->rc_alloc, s->va, s->stg);
  if (s->stage != 3 || !s->stg) return 0;
  g_stg = s->stg;
  int ok = pipe_upload(pid, f, s);
  fprintf(f, "  troca ok=%d\n", ok);
  return ok;
#undef SETF
}
static void notify_framegen(const char *msg) {
  notify(is_reattach ? "LPZ：60 FPS 补帧已自动恢复" : msg);
}

static int restore_slot(pid_t pid, intptr_t address, const void *original, size_t len) {
  uint8_t actual[8];
  return !game_state(pid) && !write_code(pid, address, original, len) &&
         !kernel_proc_copyout(pid, address, actual, len) && !memcmp(original, actual, len);
}

static int read_slot(pid_t pid, intptr_t slot, uint64_t *value) {
  return !game_state(pid) && !kernel_proc_copyout(pid, slot, value, sizeof *value);
}

static int quiet_pad(pid_t pid) {
  uint32_t zero = 0, masks[2] = {0, 0};
  return !game_state(pid) &&
         !kernel_proc_copyin(pid, &zero, MH_STATE_ADDR + offsetof(struct mh_state, menu_open), sizeof zero) &&
         !kernel_proc_copyin(pid, masks, MH_STATE_ADDR + offsetof(struct mh_state, mask_c1), sizeof masks);
}

/* Never overwrite another plugin's chain head. Keep our callable trampoline intact. */
static int release_got(pid_t pid, FILE *f, intptr_t slot, uint64_t mine, uint64_t next) {
  uint64_t current;
  if (!read_slot(pid, slot, &current)) return 0;
  if (current == mine) return next && next != mine && restore_slot(pid, slot, &next, sizeof next);
  fprintf(f, "[rest] %s GOT owned externally (%#lx != %#lx), preserving chain\n",
          slot == MH_PAD_GOT ? "pad" : "rate", current, mine);
  if (slot == MH_PAD_GOT) {
    uint64_t head = current != next ? current : 0;
    return !kernel_proc_copyin(pid, &head, MH_STATE_ADDR + offsetof(struct mh_state, pad_chain_head), sizeof head);
  }
  return 1;
}

static int keep_pad_bridge(pid_t pid, FILE *f, uint64_t mine, uint64_t next) {
  uint64_t current;
  if (!quiet_pad(pid) || !read_slot(pid, MH_PAD_GOT, &current)) return 0;
  uint64_t head = current != mine && current != next ? current : 0;
  if (kernel_proc_copyin(pid, &head, MH_STATE_ADDR + offsetof(struct mh_state, pad_chain_head), sizeof head))
    return 0;
  fprintf(f, "[rest] pad bridge kept in passthrough (got=%#lx mine=%#lx next=%#lx)\n",
          current, mine, next);
  return 1;
}

static void clear_texture_cache(void) {
  unlink(LPZ_TEXTURE_CACHE);
  unlink(LPZ_TEXTURE_CACHE_TMP);
}

static void save_texture_cache(pid_t pid) {
  clear_texture_cache();
  struct disp_id current;
  if (!g_vg_started || !ext_ready() || !g_disp0_ok ||
      !disp_read(pid, &current) || current.cave != 2 || current.reset ||
      memcmp(&current, &g_disp0, sizeof current)) return;

  _Static_assert(NEXT == LPZ_CACHE_TEXTURES, "cache slot count");
  struct lpz_texture_cache c = {
    .magic = LPZ_CACHE_MAGIC, .version = LPZ_CACHE_VERSION, .size = sizeof c,
    .pid = (uint32_t)pid, .b0 = current.b0, .b1 = current.b1, .fmt = current.fmt,
    .reset = current.reset, .started = 1, .dp_good = g_dp_good,
  };
  memcpy(c.addr, g_ext_addr, sizeof c.addr);
  memcpy(c.descriptor_at, g_ext_descriptor_at, sizeof c.descriptor_at);
  memcpy(c.w, g_ext_w, sizeof c.w);
  memcpy(c.h, g_ext_h, sizeof c.h);
  memcpy(c.sw, g_ext_sw, sizeof c.sw);
  memcpy(c.texture_fmt, g_ext_fmt, sizeof c.texture_fmt);
  memcpy(c.n, g_ext_n, sizeof c.n);
  memcpy(c.desc, g_ext_desc, sizeof c.desc);
  memcpy(c.count, g_ext_cnt, sizeof c.count);
  FILE *out = fopen(LPZ_TEXTURE_CACHE_TMP, "wb");
  if (!out) return;
  int ok = fwrite(&c, sizeof c, 1, out) == 1 && !fflush(out) && !fsync(fileno(out));
  int closed = fclose(out);
  if (!ok || closed || rename(LPZ_TEXTURE_CACHE_TMP, LPZ_TEXTURE_CACHE))
    unlink(LPZ_TEXTURE_CACHE_TMP);
}

static int restore_texture_cache(pid_t pid) {
  struct lpz_texture_cache c;
  FILE *in = fopen(LPZ_TEXTURE_CACHE, "rb");
  if (!in) return 0;
  int exact = fread(&c, sizeof c, 1, in) == 1 && fgetc(in) == EOF && !ferror(in);
  fclose(in);
  if (!exact || !g_disp0_ok || g_disp0.cave != 2 ||
      !lpz_texture_cache_matches(&c, (uint32_t)pid, g_disp0.b0, g_disp0.b1, g_disp0.fmt, g_disp0.reset))
    return 0;

  /* The display can remain unchanged while a game texture is replaced.
     Check the original descriptors and texture mappings before reusing them.
     Slots 7 and 8 are CPU-side variants derived from verified slot 0. */
  for (int i = 0; i <= 6; i++) {
    if (!c.addr[i]) continue;
    uint32_t descriptor[8], readable;
    if (!c.descriptor_at[i] || !can_attach() ||
        kernel_proc_copyout(pid, c.descriptor_at[i], descriptor, sizeof descriptor) ||
        memcmp(c.desc[i], descriptor, sizeof descriptor) ||
        kernel_proc_copyout(pid, c.addr[i], &readable, sizeof readable)) return 0;
  }
  if ((c.addr[7] && c.addr[7] != c.addr[0]) || (c.addr[8] && c.addr[8] != c.addr[0])) return 0;
  memcpy(g_ext_addr, c.addr, sizeof c.addr);
  memcpy(g_ext_descriptor_at, c.descriptor_at, sizeof c.descriptor_at);
  memcpy(g_ext_w, c.w, sizeof c.w);
  memcpy(g_ext_h, c.h, sizeof c.h);
  memcpy(g_ext_sw, c.sw, sizeof c.sw);
  memcpy(g_ext_fmt, c.texture_fmt, sizeof c.texture_fmt);
  memcpy(g_ext_n, c.n, sizeof c.n);
  memcpy(g_ext_desc, c.desc, sizeof c.desc);
  memcpy(g_ext_cnt, c.count, sizeof c.count);
  g_dp_good = c.dp_good;
  g_vg_started = 1;
  return 1;
}

static int request_stop(pid_t pid) {
  uint32_t stop = 1;
  return kernel_proc_copyin(pid, &stop, MH_STATE_ADDR + offsetof(struct mh_state, req_stop), sizeof stop);
}

static int detach_mihawk(pid_t pid, FILE *f, struct lpz_shell_state trigger,
                         int pad_rc, uint64_t pad_orig, int rate_rc, uint64_t rate_orig) {
  web_close();
  struct mh_state snapshot = {0};
  const char *result = "game exited";
  int req_written = 0, attempted = 0, req_rc = -1, read_rc = -1;
  int post_wake = 0, announced = 0, hook_step = 0;
  int failure = 0;
  uint64_t last_progress = lpz_monotonic_ms(), hook_restored_at = 0, next_pid_check = 0;
  for (;;) {
    struct lpz_shell_state state = lpz_shell_read(&shell);
    int gs = game_state(pid);
    /* Preserve v1's one stop request in the still-running window, even if
       ShellUI already signalled standby. No polling game memory here. */
    int main_running = (state.valid & (1u << LPZ_SYSTEM_STATE)) && state.state == 1000;
    if (!attempted && main_running && !gs) {
      attempted = 1;
      req_rc = request_stop(pid);
      req_written = req_rc == 0;
    }
    if (!lpz_shell_working(state) || gs == 1) {
      post_wake = 1;
      usleep(250000);
      continue;
    }
    if (gs == 2) break;
    uint64_t now = lpz_monotonic_ms();
    if (now >= next_pid_check) {
      next_pid_check = now + 250;
      if (find_game() != pid) break;
    }
    if (!announced) {
      unlink(LPZ_REATTACH);
      unlink(LPZ_REATTACH_TMP);
      if (g_trf) { fflush(g_trf); fsync(fileno(g_trf)); fclose(g_trf); g_trf = NULL; }
      if (scan_interrupted) fprintf(f, "[rest] ext_scan aborted for focus/sleep\n");
      fprintf(f, "[rest] detach: focus=%#x state=%u status=%#llx valid=%#x req_rc=%d\n",
              trigger.focus, trigger.state, (unsigned long long)trigger.status, trigger.valid, req_rc);
      fflush(f);
      fsync(fileno(f));
      announced = 1;
    }
    if (!req_written) {
      req_rc = request_stop(pid);
      req_written = req_rc == 0;
    }
    if (hook_step == 0 && req_written) {
      struct mh_state current;
      read_rc = kernel_proc_copyout(pid, MH_STATE_ADDR, &current, sizeof current);
      if (!read_rc) {
        if (snapshot.stage != current.stage || snapshot.after_stop != current.after_stop) last_progress = now;
        snapshot = current;
        if (snapshot.stage == 9) {
          failure = snapshot.rc_munmap || snapshot.rc_release || snapshot.rc_stg_unmap ||
                    snapshot.rc_rate_back || snapshot.rate_mode == 1;
          if (failure) { result = "GPU release/flip-rate verification failed"; break; }
          hook_step = 1;
        }
      }
    }
    if (hook_step) {
      /* Re-check before each write and resume the same step after standby. */
      if (!lpz_shell_working(lpz_shell_read(&shell)) || game_state(pid)) continue;
      uint32_t unhooked = 0;
      int ok = 1;
      switch (hook_step) {
        case 1:
          if (pad_rc == 0 || snapshot.pad_linked)
            ok = keep_pad_bridge(pid, f, MH_BLOB_ADDR + BLOB_PAD_OFF, pad_orig);
          break;
        case 2: if (rate_rc == 0) ok = release_got(pid, f, MH_RATE_GOT, MH_BLOB_ADDR + BLOB_RATE_OFF, rate_orig); break;
        case 3: if (rate_rc == 0) ok = !kernel_proc_copyin(pid, &unhooked, MH_STATE_ADDR + offsetof(struct mh_state, rate_hooked), sizeof unhooked); break;
        case 4: ok = restore_slot(pid, HOOK, ORIG, sizeof ORIG); break;
        case 5:
          if (now - hook_restored_at < 100) { usleep(20000); continue; }
          result = "hooks restored";
          break;
      }
      if (!ok) {
        if (!lpz_shell_working(lpz_shell_read(&shell)) || game_state(pid)) continue;
        result = "hook restoration failed";
        failure = hook_step;
        break;
      }
      if (hook_step == 4) hook_restored_at = lpz_monotonic_ms();
      if (hook_step++ < 5) continue;
      remove(MODE_GUARD);
      g_guard_on = 0;
      remove("/data/lpz/ib_em_teste");
      save_texture_cache(pid);
      FILE *mark = fopen(LPZ_REATTACH_TMP, "w");
      if (mark) {
        int saved = fprintf(mark, "%d\n", pid) > 0 && !fflush(mark) && !fsync(fileno(mark));
        int closed = fclose(mark);
        if (saved && !closed && !rename(LPZ_REATTACH_TMP, LPZ_REATTACH)) result = "ready";
        else unlink(LPZ_REATTACH_TMP);
      }
      break;
    }
    usleep(now - last_progress >= 3000 ? 100000 : 20000);
  }
  if (strcmp(result, "ready")) clear_texture_cache();
  fprintf(f, "[rest] detach %s (phase=%s req_rc=%d read_rc=%d after_stop=%u stage=%d unmap=%#x release=%#x staging=%#x rate=%#x hook_failure=%d)\n",
          result, post_wake ? "post-wake" : "pre-suspend", req_rc, read_rc,
          snapshot.after_stop, snapshot.stage, snapshot.rc_munmap, snapshot.rc_release,
          snapshot.rc_stg_unmap, snapshot.rc_rate_back, failure);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  return 0;
}

int main(void) {
  mkdir("/data/lpz", 0777); mkdir("/data/lpz/mh", 0777);
  /* (correcao 0002, ideia do thegl0w) outro LPZ ja instalou o gancho neste jogo (um segundo launcher ainda vivo): sai antes
   * de abrir o log ou mexer no marcador de queda e nas configuracoes, que sao do que esta rodando */
  { pid_t gp = find_game(); uint8_t hk[5];
    if (gp > 0 && !kernel_proc_copyout(gp, HOOK, hk, 5) && memcmp(hk, ORIG, 5)) { notify("LPZ 已在运行中。如需加载其他版本，请重启 PS5"); return 1; } }
  /* (0010) o log da sessao anterior fica em mihawk_prev.txt: depois de um kernel panic o console reinicia, o LPZ carrega
   * de novo e antes apagava justamente o log do crash. O fim dele diz se a sessao terminou normal */
  int prev_end = -1;   /* -1 sem log anterior, 0 terminou no meio, 1 terminou normal */
  /* (0036) um log so: o launcher ja abriu o LPZ_LOG.txt desta carga (e guardou o anterior em LPZ_LOG_prev.txt); aqui so
   * acrescenta. Rodando sem o launcher, o arquivo pode crescer: passou de 4 MB, vira o _prev */
  { FILE *o = fopen("/data/lpz/LPZ_LOG.txt", "rb"); long cur = 0;
    if (o) { fseek(o, 0, SEEK_END); cur = ftell(o); fclose(o); }
    if (cur > 4 * 1024 * 1024) { remove("/data/lpz/LPZ_LOG_prev.txt"); rename("/data/lpz/LPZ_LOG.txt", "/data/lpz/LPZ_LOG_prev.txt"); } }
  { FILE *o = fopen("/data/lpz/LPZ_LOG_prev.txt", "rb");
    if (o) { char tail[1024]; fseek(o, 0, SEEK_END); long sz = ftell(o); fseek(o, sz > 1000 ? sz - 1000 : 0, SEEK_SET);
      size_t n = fread(tail, 1, 1000, o); tail[n] = 0; fclose(o);
      prev_end = (strstr(tail, "jogo fechou") || strstr(tail, "jogo fechando") || strstr(tail, "devolvido")) ? 1 : 0; } }
  FILE *f = fopen("/data/lpz/LPZ_LOG.txt", "a"); if (!f) return 1;
  setvbuf(f, NULL, _IONBF, 0);
  fprintf(f, "----- frame gen (MihawkGen) -----\n");
  g_diag.prev_end = prev_end;   /* (0011) */
  if (prev_end >= 0) fprintf(f, "carga anterior: %s (log em LPZ_LOG_prev.txt)\n", prev_end ? "terminou normal" : "terminou no meio (queda, kernel panic, repouso ou console desligado)");
#ifdef NO_LSFG
  { char why[96]; g_has_lsfg = lp_pack_load("/data/lpz/lossless.pack", why, sizeof why, 0); snprintf(g_pack_msg, sizeof g_pack_msg, "%s", why); }   /* Lossless do proprio jogador */
#endif
  settings_load(); player_id_load();
  if (!access(MODE_GUARD, F_OK)) {                     /* a ultima montagem de modo nao chegou aos 15 s: caiu */
    FILE *gm = fopen(MODE_GUARD, "r"); int bad = -1; if (gm) { if (fscanf(gm, "%d", &bad) != 1) bad = -1; fclose(gm); }
    remove(MODE_GUARD);
    /* (v1.2.1) so volta quando quem caiu foi o Lossless: volta para o padrao (MihawkGen + Guard). Se foi o proprio padrao (tipo 9),
     * quase sempre o jogo so foi fechado (ou o console dormiu) antes dos 15 s: fica como esta. Antes ia para "MihawkGen sem Guard"
     * e ficava gravado para sempre (sem a correcao da personagem; visto em varios reports da v1.2). */
    g_guard_msg = bad;
    if (bad != 9 && g_set.modo != 7) {
      g_set.modo = 7; g_set.fluxo = 0; g_modo_saved = g_set.modo; g_fluxo_saved = 0; settings_save();
      notify("LPZ：上次 Lossless 模式提前退出，已切回 MihawkGen");
    }
  }
  fprintf(f, "pacote do Lossless (/data/lpz/lossless.pack): %s\n", g_pack_msg);
  pid_t pid = find_game(); fprintf(f, "lpz framegen mihawk modo=%d pid=%d passes=%d kernels=%d total=%#llx\n", MODE, pid, MP_NPASSES, MP_NKERNELS, MP_OFF_TOTAL);
  if (pid < 0) { fclose(f); notify("LPZ：请先启动游戏"); return 1; }
  app_info_t app = {0};
  if (!sceKernelGetAppInfo(pid, &app)) game_app_id = app.app_id;
  lpz_shell_open(&shell, f, game_app_id);
  atexit(close_shell_flags);
  if (!can_attach() || game_state(pid)) { fclose(f); return 1; }
  is_reattach = lpz_reattach_ready(pid);
  if (is_reattach && unlink(LPZ_REATTACH)) { fclose(f); return 1; }
  if (!is_reattach) clear_texture_cache();
  uint8_t cur[5]; kernel_proc_copyout(pid, HOOK, cur, 5);
  if (memcmp(cur, ORIG, 5)) { fprintf(f, "gancho ocupado\n"); fclose(f); notify("LPZ：钩子已被占用"); return 1; }
  /* (1440p, do thegl0w) tamanho da saida = a swapchain do jogo: o CSettingsManager::ApplySettings copia para estas globais
   * antes de iniciar o video (o launcher nos chama depois dos buffers de tela registrados). Com o 1440p do boot3 (saida=1440)
   * fica 2560x1440: os pipes 1440p entram no lugar dos 4K. Qualquer outro valor (ou nao lido) = 4K como antes (so vai
   * para o log: o caminho 4K nao muda). */
  { uint32_t ow = 0, oh = 0;
    if (kernel_proc_copyout(pid, BASE + 0xe7bba84, &ow, 4) || kernel_proc_copyout(pid, BASE + 0xe7bba88, &oh, 4)) ow = oh = 0;
    fprintf(f, "saida do jogo (swapchain): %ux%u\n", ow, oh);
    uint32_t mt0[2] = {0, 0};   /* (06/12) sem a tabela de modos nativa os buffers de tela do jogo sao 4K (3840x2160), mesmo com a
                                 * swapchain dizendo 2560x1440: lido no console (HDR, nativo=0), o jogo redesenha os 32 MB inteiros
                                 * a cada quadro. Os pipes de 1440p escreviam so os primeiros 14 MB do 3o buffer: a parte de baixo
                                 * da tela ficava preta nos quadros gerados. Sem a tabela: pipes de 4K, como no 4K normal */
    int nat0 = !kernel_proc_copyout(pid, BASE + 0x9aaacc0, mt0, 8) && mt0[0] == ow && mt0[1] == oh;
    uint8_t fmt0 = 0; kernel_proc_copyout(pid, MH_FMT_ADDR, &fmt0, 1);
    /* (06/12) HDR (formato 24): mesmo com a tabela nativa o jogo desenha os buffers de tela em 4K (lido no console: os 32 MB
     * mudam a cada quadro). Com os pipes de 1440p a parte de baixo dos quadros gerados ficava preta e o menu saia picado.
     * Em HDR: pipes de 4K; a cena continua no tamanho nativo (boot3) */
    if (nat0 && fmt0 == 24 && ((ow == 2560 && oh == 1440) || (ow == 1920 && oh == 1080))) {   /* qualquer TV: em HDR o jogo desenha 4K */
      fprintf(f, "saida %ux%u nativa em HDR: buffers de tela 4K, pipes de 4K\n", ow, oh); nat0 = 0; mt0[0] = mt0[1] = 0; }
    else if (((ow == 2560 && oh == 1440) || (ow == 1920 && oh == 1080)) && !nat0)
      fprintf(f, "saida %ux%u sem a tabela de modos nativa (%ux%u): buffers de tela 4K, pipes de 4K\n", ow, oh, mt0[0], mt0[1]);
    if (((ow == 2560 && oh == 1440) || (ow == 1920 && oh == 1080)) && nat0) {   /* (1080p) a mesma coisa para 1920x1080 */
      int r = (int)oh;
      lp_set_output(ow, oh); g_out_res = r; fprintf(f, "saida %dp: pipes de %ux%u; motion blur desligado\n", r, ow, oh);
      if (g_has_lsfg) {   /* (06/12) Lossless + Guard: a secao do pacote para esta saida */
        char why[96]; g_has_lsfg = lp_pack_load("/data/lpz/lossless.pack", why, sizeof why, (uint32_t)r); snprintf(g_pack_msg, sizeof g_pack_msg, "%s", why);
        fprintf(f, "pacote do Lossless para %dp: %s\n", r, g_pack_msg); }
      if (!lp_out_ok(want_kind())) {   /* (6cfa5c0, so a parte do modo) modo gravado sem pipe nessa saida: roda o MihawkGen + Guard */
        fprintf(f, "modo %d sem pipe %dp: fica o MihawkGen + Guard nesta sessao\n", g_set.modo, r); g_set.modo = 7; }
      uint32_t mt[2] = {0, 0};   /* boot3 nativo: a constante da tabela de modos de video {3840,2160} virou o tamanho da saida */
      g_native = !kernel_proc_copyout(pid, BASE + 0x9aaacc0, mt, 8) && mt[0] == ow && mt[1] == oh;
      fprintf(f, "tabela de modos de video: %ux%u (%s)\n", mt[0], mt[1], g_native ? "nativo: HUD e pos do tamanho da saida" : "tela 4K: HUD e pos em 4K");
      int np = r == 1080 ? res1080n_pct() : res1440n_pct();
      if (g_native) fprintf(f, "escala da cena (%dp nativo): %d%% = %ux%u\n", r, np, ow * np / 100, oh * np / 100);
    } }
  /* (0060) pedido do usuario: o aviso "game detected" sai na abertura do jogo e o PS5 quase nunca mostra (tela de inicio);
   * ate o "60 FPS ON" nao havia nada. Este sai ~10 s depois, ja nas telas de carregamento */
  if (!is_reattach) notify("LPZ：正在加载 60 FPS，加载完成后自动开启");
  struct mh_state s; memset(&s, 0, sizeof s);
  s.fn_dmsize  = sym(pid, "libkernel.sprx", "sceKernelGetDirectMemorySize");
  s.fn_alloc   = sym(pid, "libkernel.sprx", "sceKernelAllocateDirectMemory");
  s.fn_map     = sym(pid, "libkernel.sprx", "sceKernelMapDirectMemory");
  s.fn_munmap  = sym(pid, "libkernel.sprx", "sceKernelMunmap");
  s.fn_release = sym(pid, "libkernel.sprx", "sceKernelReleaseDirectMemory");
  s.fn_submit  = sym(pid, "libSceAgcDriver.sprx", "sceAgcDriverSubmitDcb");
  s.fn_setflip = kernel_proc_getlong(pid, BASE + 0xa3eb6c0);
  s.pipe_kind = want_kind(); s.size = kind_size(s.pipe_kind); s.mode = MODE;
  /* lista por ponteiro: se a ultima sessao com ela caiu (marcador ainda existe), desliga */
  if (g_ib && !access("/data/lpz/ib_em_teste", F_OK)) { g_ib = 0; settings_save(); fprintf(f, "lista por ponteiro: sessao anterior caiu, desligada\n"); }
  if (g_ib) { FILE *m = fopen("/data/lpz/ib_em_teste", "w"); if (m) fclose(m); } else remove("/data/lpz/ib_em_teste");
  s.use_ib = g_ib; s.margin = 128; s.use_grow = 1;
  fprintf(f, "lista por ponteiro (IB)=%d\n", g_ib);
  s.fn_mmap = sym(pid, "libkernel.sprx", "mmap");
  s.fn_wait = sym(pid, "libSceAgcDriver.sprx", "sceAgcDriverWaitUntilSafeForRendering");
  s.fn_fliprate = MODE == 2 ? sym(pid, "libSceVideoOut.sprx", "sceVideoOutSetFlipRate") : 0;
  s.fn_flipstatus = sym(pid, "libSceVideoOut.sprx", "sceVideoOutGetFlipStatus");
  s.fn_vblank = sym(pid, "libSceVideoOut.sprx", "sceVideoOutGetVblankStatus");   /* (0006) frequencia real da tela */
  s.fn_usleep = sym(pid, "libkernel.sprx", "sceKernelUsleep");
  s.fila_max = g_set.fila; s.fg_on = g_set.fg;
  s.mask_c1 = COMBOS[g_set.c_menu].mask; s.mask_c2 = COMBOS[g_set.c_fg].mask;
  if (!disp_settle(pid, f)) { fclose(f); return 1; }
  for (int i = 0; i < 2; i++) g_game[i] = kernel_proc_getlong(pid, BASE + 0xE3BEE20 + i * 32);
  g_disp0_ok = disp_read(pid, &g_disp0) && g_disp0.b0 == g_game[0] && g_disp0.b1 == g_game[1];   /* (0040) */
  if (!g_disp0_ok) fprintf(f, "tela do jogo mudou durante a leitura: a rotina nao confere a tela nesta sessao\n");
  if (is_reattach) {
    int hit = restore_texture_cache(pid);
    if (!can_attach() || game_state(pid)) { fclose(f); return 1; }
    clear_texture_cache();
    fprintf(f, hit ? "[rest] texture cache hit (pid=%d, skip ext_scan)\n"
                   : "[rest] texture cache miss (pid=%d)\n", pid);
  }
  uint32_t gst[10]; kernel_proc_copyout(pid, BASE + 0xE7C6F80, gst, sizeof gst);
  g_gen = *(uint64_t *)&gst[2]; s.gen_idx = (int32_t)gst[1];
  fprintf(f, "3o buffer: estado=%u indice=%u va=%#lx; buffers nossos=%u (4o: indice %u, va %#lx)\n", gst[0], gst[1], g_gen,
          gst[9], gst[9] == 2 ? gst[1] + 1 : 0, gst[9] == 2 ? g_gen + 0x2000000 : 0);
  { uint32_t mt = 0; kernel_proc_copyout(pid, BASE + 0xE7C6F80 + 0x60, &mt, 4);   /* (0039) */
    fprintf(f, "3o buffer: memoria tipo %u%s\n", mt, mt == 12 ? " (HDR)" : mt == 11 ? " (SDR)" : " (rotina antiga)"); }
  { uint32_t ax[2] = {0}; kernel_proc_copyout(pid, BASE + 0xE7C6F80 + 0x28, ax, sizeof ax);   /* (0037) */
    fprintf(f, "2a saida de video do jogo: %s; entrada dela na tabela: %s\n", ax[1] ? "LIGADA" : "desligada",
            ax[0] == 2 ? "devolvida" : ax[0] == 1 ? "guardada, NAO devolvida" : "rotina antiga (sem 0037)"); }
  /* (correcao 0005) avisos claros no lugar de "start the game with lpz_boot3 loaded" (o arquivo nem existe mais; issue #29):
   * estado 0 = o boot3 nao pegou a abertura do jogo; estado >3 = outra ferramenta escreveu nessa memoria (ex.: mod menu
   * ARISE, issue #9: "uesphere/LSOPlug" no lugar do estado) */
  if (gst[0] != 2 || !g_gen) {
    fprintf(f, "3o buffer ausente: estado=%#x\n", gst[0]); fclose(f);
    if (gst[0] == 0) notify("LPZ：60 FPS 已停用，必须在启动游戏前加载 LPZ，请关闭游戏重开");
    else if (gst[0] > 3) notify("LPZ：60 FPS 已停用，其他插件占用了所需内存，游戏将以 30 FPS 运行");
    else notify("LPZ：60 FPS 补帧未能启动，请关闭游戏后重新打开");
    return 1; }
  /* (0019) piso de tempo por entrega do jogo: 28 ms em rdtsc (o jogo e 30 FPS = 33 ms; 60 FPS = velocidade 2x) */
  if (!g_tsc_mhz) { uint64_t a0 = rd_tsc(); usleep(200000); g_tsc_mhz = (rd_tsc() - a0) / 200000.0; }
  /* (0052) 28 -> 32,5 ms. Reports da v1.3.3 (NEH74W 48% de tropecos, 5H4FJL 15%): com um patch de 60 FPS (VI-Patch, XML do
   * OnionHEN / PS Patch System), que desde a v1.3.2 convive com o LPZ, o jogo entrega a cada 28-31 ms; com o piso em 28 ms ele
   * passava, o quadro gerado nao cabia nas 2 atualizacoes (fila 1 troca/entrega) e a imagem tropecava (ghosting, "travado").
   * Na v1.3.1 o piso segurou no maximo 34 ms por sessao; na v1.3.3, 27 a 174 s. Jogo travado em 30 entrega a ~33,3 ms
   * (32,6 no minimo nos logs bons): 32,5 so pega o jogo destravado */
  g_min_ticks = s.fn_usleep && access("/data/lpz/sem_piso", F_OK) ? (uint64_t)(32.5 * 1000.0 * g_tsc_mhz) : 0;   /* ligado pelo ov_update */
  fprintf(f, "piso por quadro do jogo: %s (relogio %.1f MHz)\n", g_min_ticks ? "32,5 ms com a frame gen gerando" : "desligado (/data/lpz/sem_piso)", g_tsc_mhz);
  /* quadro extra: so com o 4o buffer (boot3 da Private). Conta corrente da tela em unidades de 1 atualizacao (16,67 ms) */
  s.gen_idx2 = -1;
  if (gst[9] == 2) {
    /* desligado por padrao: com a GPU no limite (cidade), a rede 2x atrasou o jogo (35 -> 36,6 ms) e piorou.
     * Para testar: criar /data/lpz/quadro_extra */
    g_gen2 = g_gen + 0x2000000; s.gen_idx2 = (int32_t)gst[1] + 1; s.dbl_on = !access("/data/lpz/quadro_extra", F_OK);
    s.dbl_ticks = (uint64_t)(16.6667 * 1000.0 * g_tsc_mhz);
    fprintf(f, "quadro extra: ligado (relogio %.1f MHz, conta corrente da tela)\n", g_tsc_mhz);
  }
  if (!s.fn_dmsize || !s.fn_alloc || !s.fn_map || !s.fn_munmap || !s.fn_release || !s.fn_submit || !s.fn_setflip || !s.fn_mmap || !s.fn_wait || !g_game[0] || !g_game[1]) {
    fclose(f); notify("LPZ：60 FPS 补帧未能启动，请重启游戏重试"); return 1;
  }
  struct mh_state prev_state = {0};
  { const char *vc = vi_hard_conflict();   /* (0038) o VI-Patch tem prioridade */
    if (vc) { fprintf(f, "VI-Patch \"%s\" ligado: usa a mesma memoria do LPZ; nada injetado\n", vc); fclose(f);
      { char m[256]; snprintf(m, sizeof m, "LPZ：60 FPS 已停用，请先关闭 VI-Patch 中的「%s」选项", vc); notify(m); } return 1; }
    static uint8_t st0[0xF00]; int stbusy = 0;   /* (0038) a pagina do estado tem que estar zerada ou ser a nossa */
    if (kernel_proc_copyout(pid, MH_STATE_ADDR, st0, sizeof st0)) { fprintf(f, "estado ilegivel\n"); fclose(f); return 1; }
    memcpy(&prev_state, st0, sizeof prev_state);
    if (prev_state.magic != MH_MAGIC) for (size_t i = 0; i < sizeof st0; i++) stbusy |= st0[i];
    if (stbusy) { fprintf(f, "area do estado (%#llx) em uso por outro patch\n", (unsigned long long)MH_STATE_ADDR); fclose(f);
      notify("LPZ：60 FPS 已停用，其他插件占用了所需内存，游戏将以 30 FPS 运行"); return 1; } }
  _Static_assert(sizeof BLOB <= MH_BLOB_MAX && MH_BLOB_MAX <= EH_BLOB_MAX, "rotina grande demais");
  { uint64_t ehb = eh_cave_base(pid, f);   /* (0038) mesma conta do boot3: a rotina do 3o buffer fica em +0, o blob em +0x200 */
    if (!ehb || eh_make_exec(pid, ehb, f)) { fprintf(f, "area de codigo no .eh_frame indisponivel; nada injetado\n"); fclose(f);
      notify("LPZ：60 FPS 补帧未能启动，请重启游戏重试"); return 1; }
    g_blob_addr = ehb + EH_BLOB_OFF; fprintf(f, "blob em %#lx\n", g_blob_addr); }
  uint8_t existing_blob[sizeof BLOB];
  int same_blob = prev_state.magic == MH_MAGIC && !kernel_proc_copyout(pid, MH_BLOB_ADDR, existing_blob, sizeof existing_blob) &&
                  !memcmp(existing_blob, BLOB, sizeof existing_blob);
  uint64_t pad_mine = MH_BLOB_ADDR + BLOB_PAD_OFF, rate_mine = MH_BLOB_ADDR + BLOB_RATE_OFF;
  uint64_t sys_padread = sym(pid, "libScePad.sprx", "scePadReadState");
  uint64_t cur_pad = 0, cur_rate = 0;
  if (!read_slot(pid, MH_PAD_GOT, &cur_pad) || !read_slot(pid, MH_RATE_GOT, &cur_rate) ||
      !can_attach() || game_state(pid)) { fclose(f); return 1; }
  if (!same_blob && (prev_state.magic == MH_MAGIC || cur_pad == pad_mine || cur_rate == rate_mine)) {
    fprintf(f, "[rest] previous trampoline differs; close the game before loading LPZ\n");
    fclose(f);
    return 1;
  }
  if (sys_padread >= MH_BLOB_ADDR && sys_padread < MH_BLOB_ADDR + sizeof BLOB) sys_padread = 0;
  int reuse_pad = is_reattach && same_blob && prev_state.stage == 9 && prev_state.pad_linked &&
                  !(prev_state.fn_padread >= MH_BLOB_ADDR && prev_state.fn_padread < MH_BLOB_ADDR + sizeof BLOB);
  if (!sys_padread && reuse_pad && cur_pad == prev_state.fn_padread) sys_padread = prev_state.fn_padread;
  struct lpz_pad_plan pad = lpz_pad_plan(cur_pad, pad_mine, sys_padread, reuse_pad, prev_state.fn_padread);
  /* Preserve the old trampoline's callable target even if a new head has
     appeared. Do not forward to an unknown head that could call us. */
  if (reuse_pad && pad.action == LPZ_PAD_SKIP) pad.next = prev_state.fn_padread;
  if ((!pad.next && cur_pad == pad_mine) || (reuse_pad && prev_state.fn_padread != pad.next)) {
    fclose(f);
    return 1;
  }
  s.fn_padread = pad.next;
  s.pad_linked = pad.action == LPZ_PAD_REUSE || reuse_pad;
  s.pad_chain_head = pad.action == LPZ_PAD_REUSE && cur_pad != pad_mine ? cur_pad : 0;
  if (pad.action == LPZ_PAD_SKIP) { s.mask_c1 = 0; s.mask_c2 = 0; }
  uint64_t pad_orig = pad.next;
  uint64_t rate_orig = s.fn_fliprate ? s.fn_fliprate : (same_blob ? prev_state.fn_rate_game : 0);
  if (rate_orig == rate_mine || (!rate_orig && cur_rate == rate_mine)) { fclose(f); return 1; }
  s.fn_rate_game = rate_orig;
  if (kernel_proc_copyin(pid, &s, MH_STATE_ADDR, sizeof s)) {
    fprintf(f, "falha estado\n");
    fclose(f);
    return 1;
  }
  int rc = same_blob ? 0 : eh_write(pid, MH_BLOB_ADDR, BLOB, sizeof BLOB);   /* (0038) a area continua executavel */
  uint8_t chk[16]; kernel_proc_copyout(pid, MH_BLOB_ADDR, chk, 16);
  if (rc || memcmp(chk, BLOB, 16)) { fprintf(f, "falha blob\n"); fclose(f); notify("LPZ：60 FPS 补帧未能启动，请重启游戏重试"); return 1; }
  uint64_t magic = MH_MAGIC; kernel_proc_copyin(pid, &magic, MH_STATE_ADDR, 8);
  int32_t rel = (int32_t)(MH_BLOB_ADDR - (HOOK + 5));
  uint8_t mine[5] = {0xe8}; memcpy(mine + 1, &rel, 4);
  rc = write_code(pid, HOOK, mine, 5); fprintf(f, "gancho rc=%d\n", rc);
  if (rc) { fclose(f); return 1; }
  int pad_rc = -1;
  uint64_t observed;
  if (pad.action == LPZ_PAD_REUSE) {
    pad_rc = 0;
    fprintf(f, "[rest] reusing existing pad chain: got=%#lx mine=%#lx next=%#lx\n",
            cur_pad, pad_mine, pad_orig);
  } else if (pad.action == LPZ_PAD_INSTALL && read_slot(pid, MH_PAD_GOT, &observed) && observed == cur_pad) {
    pad_rc = write_code(pid, MH_PAD_GOT, &pad_mine, sizeof pad_mine);
    if (!pad_rc) {
      uint32_t linked = 1;
      kernel_proc_copyin(pid, &linked, MH_STATE_ADDR + offsetof(struct mh_state, pad_linked), sizeof linked);
    }
  }
  fprintf(f, "controle: scePadReadState=%#lx system=%#lx got=%#lx gancho rc=%d\n",
          pad_orig, sys_padread, cur_pad, pad_rc);
  g_diag.pad_rc = pad_rc;

  int rate_rc = -1;
  if (same_blob && cur_rate == rate_mine && rate_orig) rate_rc = 0;
  else if (rate_orig && cur_rate == rate_orig && read_slot(pid, MH_RATE_GOT, &observed) && observed == cur_rate)
    rate_rc = write_code(pid, MH_RATE_GOT, &rate_mine, sizeof rate_mine);
  fprintf(f, "taxa do jogo: sceVideoOutSetFlipRate=%#lx (sistema %#lx) gancho rc=%d\n",
          cur_rate, s.fn_fliprate, rate_rc);
  g_diag.rate_rc = rate_rc;
  if (rate_rc == 0) {
    uint32_t one = 1;
    kernel_proc_copyin(pid, &one, MH_STATE_ADDR + offsetof(struct mh_state, rate_hooked), sizeof one);
  }
  if (pad_rc != 0) { char ip[32], m[256];   /* (v1.2.1) sem gancho do controle o menu nao abre (visto no 7.00): manda para a pagina */
    if (web_ip(ip, sizeof ip)) snprintf(m, sizeof m, "LPZ：手柄快捷键当前不可用，请访问 http://%s:%d 调整设置", ip, WEB_PORT);
    else snprintf(m, sizeof m, "LPZ：当前主机不支持手柄快捷键菜单");
    notify(m); }
#define RD() kernel_proc_copyout(pid, MH_STATE_ADDR, &s, sizeof s)
#define SETI(field, val) do { int32_t _v = (val); kernel_proc_copyin(pid, &_v, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, field), 4); } while (0)
#define CHECK_DETACH() do { \
  while (!poll_power_detach() && game_state(pid) == 1) usleep(20000); \
  if (detach_pending) return detach_mihawk(pid, f, detach_state, pad_rc, pad_orig, rate_rc, rate_orig); \
  if (game_state(pid) == 2) { fclose(f); return 0; } \
} while (0)
  int i;
  for (i = 0; i < 50; i++) {
    usleep(100000);
    struct lpz_shell_state state = lpz_shell_read(&shell);
    if (!lpz_shell_working(state))
      return detach_mihawk(pid, f, state, pad_rc, pad_orig, rate_rc, rate_orig);
    RD();
    if (s.stage == 3 || s.stage < 0) break;
  }
  fprintf(f, "alocacao: stage=%d fmt=%d rc_alloc=%#x rc_map=%#x va=%#lx stg=%#lx\n", s.stage, s.fmt, s.rc_alloc, s.rc_map, s.va, s.stg);
  g_disp_fmt = s.fmt == 24 ? 50u : 56u;
  g_hdr = s.fmt == 24; g_hdr_now = g_hdr; g_hdr_novec = g_hdr;
  { int reg = -1; FILE *tr = fopen("/data/lpz/tela_reg", "r"); if (tr) { if (fscanf(tr, "%d", &reg) != 1) reg = -1; fclose(tr); }
    FILE *th = fopen("/data/lpz/tela_hdr", "w"); if (th) { fprintf(th, "%d %d\n", g_hdr, reg); fclose(th); } }   /* (06/12) HDR visto + opcao do PS5 */   /* (06/12) o boot3 le na proxima abertura */   /* (0044) HDR comeca sem vetores */
  if (g_hdr && access("/data/lpz/hdr_avisado", F_OK)) {   /* (0013) uma vez por console */
    FILE *ha = fopen("/data/lpz/hdr_avisado", "w"); if (ha) fclose(ha);
    }   /* (0041) sem aviso de "experimental": o HDR e um modo normal (so Performance: o jogo nao da vetores em HDR, 0044) */
     /* HDR: os buffers de tela (os do jogo e o nosso) sao palavras 2:10:10:10, em PQ */
  if (g_hdr) { fprintf(f, "HDR: buffers de tela de 10 bits (formato 24), descritores como 2_10_10_10; Guard %s\n", g_hdr_guard ? "ligado" : "parado (hdr_guard=0)");
  }
  if (g_hdr) { apply_live(pid); ui_push(pid); }   /* as chaves do Guard (paradas em HDR) valem antes de montar o pipe */
  g_stg = s.stg;
  if (s.stage == 3 && g_stg) {   /* teste da area de passagem: 64 bytes ida e volta */
    uint8_t t1[64], t2[64]; for (int j = 0; j < 64; j++) t1[j] = (uint8_t)(j * 7 + 1);
    int r1 = kernel_proc_copyin(pid, t1, g_stg, 64), r2 = kernel_proc_copyout(pid, g_stg, t2, 64);
    fprintf(f, "teste passagem: copyin=%d copyout=%d igual=%d\n", r1, r2, !memcmp(t1, t2, 64));
    if (r1 || r2 || memcmp(t1, t2, 64)) g_stg = 0;
  }
  if (g_guard_msg != -2) fprintf(f, "protecao: a montagem do tipo %d caiu na sessao anterior; voltando para o modo %d\n", g_guard_msg, g_set.modo);
  guard_set(s.pipe_kind);
  int ok;
  do {
    scan_interrupted = 0;
    ok = s.stage == 3 && g_stg ? pipe_upload(pid, f, &s) : 0;
    CHECK_DETACH();
  } while (!ok && scan_interrupted);
  if (ok && MODE == 1) {
    uint32_t mark = 0;
    uint32_t prog = 0, lastprog = 0;
    for (i = 0; i < 60; i++) {
      usleep(100000); RD(); if (s.stage < 0) break;
      kernel_proc_copyout(pid, g_va + MP_OFF_MARK, &prog, 4);
      if (prog != lastprog) { fprintf(f, "  t=%d00ms etapa concluida=%#x (passe %d)\n", i + 1, prog, (int)prog - 0x1001); lastprog = prog; }
      kernel_proc_copyout(pid, g_va + MP_OFF_MARK + 64, &mark, 4); if (mark == MH_DONE_VALUE) break;
    }
    fprintf(f, "foto: stage=%d rc_submit=%#x marcador=%#x apos %d00 ms\n", s.stage, s.rc_submit, mark, i + 1);
    if (mark == MH_DONE_VALUE) {
      dump(pid, img_addr(MP_IMG_SNAP0), 960 * 540 * 4, "/data/lpz/mh/entrada0.rgba");
      dump(pid, img_addr(MP_IMG_SNAP1), 960 * 540 * 4, "/data/lpz/mh/entrada1.rgba");
      int fin = 0; for (int q = 0; q < MP_NPASSES; q++) if (MP_PASSES[q].mode == 0) fin = q;
      int last_flow = MP_PASSES[fin].img[2], last_mask = MP_PASSES[fin].img[3];
      dump(pid, img_addr(last_flow), MP_IMAGES[last_flow].w * MP_IMAGES[last_flow].h * 8, "/data/lpz/mh/fluxo.rgba16f");
      dump(pid, img_addr(last_mask), MP_IMAGES[last_mask].w * MP_IMAGES[last_mask].h * 8, "/data/lpz/mh/mascara.rgba16f");
      /* quadro gerado: 3840x2160 -> 1920x1080 (um pixel a cada 2) */
      uint8_t *big = malloc(0x1fe0000); uint32_t *half = malloc(1920 * 1080 * 4);
      if (big && half && !kernel_proc_copyout(pid, g_gen, big, 0x1fe0000)) {
        for (int y = 0; y < 1080; y++) for (int x = 0; x < 1920; x++) {
          uint32_t sx = x * 2, sy = y * 2;
          size_t local = ((sy << 4) & 0x70u) ^ ((sy << 5) & 0xf00u) ^ ((sy << 9) & 0x1000u) ^ ((sy << 8) & 0x4000u) ^
                         ((sx << 2) & 0x0cu) ^ ((sx << 5) & 0x380u) ^ ((sx << 4) & 0x400u) ^ ((sx << 6) & 0x800u) ^ ((sx << 9) & 0xa000u);
          size_t off = ((size_t)(sy / 128) * 30 + sx / 128) * 0x10000 + local;
          half[y * 1920 + x] = *(uint32_t *)(big + off);
        }
        FILE *o = fopen("/data/lpz/mh/gerado.rgba", "wb"); if (o) { fwrite(half, 4, 1920 * 1080, o); fclose(o); }
      }
      fprintf(f, "arquivos salvos (fluxo %dx%d)\n", MP_IMAGES[last_flow].w, MP_IMAGES[last_flow].h);
    }
  } else if (ok && MODE == 2) {
#ifdef AUTO
    g_web_pid = pid; web_open();
    if (!g_vg_hold) { char hm[256]; snprintf(hm, sizeof hm, "LPZ：60 FPS 补帧已开启（按住 %s 打开菜单）", COMBOS[g_set.c_menu].name);   /* (0042) */
      notify_framegen(hm); }
#else
    notify("LPZ：MihawkGen 已开启 30 秒");
#endif
    uint64_t lc = 0, lg = 0;
#ifdef AUTO
    /* modo automatico: ligada ate o jogo fechar (o jogo fechando libera tudo sozinho) */
    int t_switch = 0, t_vg_on = 0, trip_told = 0; uint64_t gen_switch = 0;
    uint64_t next_shell_poll = 0;
    for (int t = 0; ; t++) {
      if (!trip_told && g_gone_pid != pid && !g_game_paused) {   /* (0039) */
        uint32_t tr = 0; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, disp_trip), &tr, 4);
        if (tr) { trip_told = 1; fprintf(f, "t=%d a tela do jogo mudou (buffers/HDR-SDR/reset): frame gen parada ate o jogo reabrir\n", t); fflush(f);
          notify("LPZ：画面模式变化，60 FPS 已暂停，重启游戏后恢复"); } }
      /* (0051) issues #83/#90/#84: com o jogo suspenso (modo de repouso) o injetor fica QUIETO: sem a porta 7979 aberta, sem
       * gravar no disco (o fsync de 5 em 5 s), conferindo o estado do jogo 1 vez por segundo em vez de 100. */
      if (g_game_paused && g_gone_pid != pid) {
        if (poll_power_detach())
          return detach_mihawk(pid, f, detach_state, pad_rc, pad_orig, rate_rc, rate_orig);
        if (g_web >= 0) { web_close(); fprintf(f, "t=%d repouso: porta 7979 fechada ate o jogo voltar\n", t); }
        sleep(1); int st = game_state(pid);
        if (poll_power_detach())
          return detach_mihawk(pid, f, detach_state, pad_rc, pad_orig, rate_rc, rate_orig);
        if (st == 2) g_gone_pid = pid; else if (st == 1) continue; else g_game_paused = 0;
      }
      if (g_web < 0 && t % 2 == 0 && !g_game_paused) web_open();       /* (o launcher solta a porta ao disparar o injetor) */
      for (int q = 0; q < 100; q++) {                /* controle: 100 leituras por segundo */
        if (g_web >= 0) web_poll(10); else usleep(10000);   /* espera atendendo a pagina */
        uint64_t now = lpz_monotonic_ms();
        if (now >= next_shell_poll) {
          next_shell_poll = now + LPZ_POWER_POLL_MS;
          if (poll_power_detach())
            return detach_mihawk(pid, f, detach_state, pad_rc, pad_orig, rate_rc, rate_orig);
        }
        if (g_gone_pid == pid) break;                 /* (0007) o jogo esta fechando: nao toca mais nele */
        if (g_game_paused) {                          /* (0008) parado/suspenso (repouso): so confere o estado, sem tocar */
          int st = game_state(pid); if (st == 2) { g_gone_pid = pid; break; } if (st == 1) continue; g_game_paused = 0; }
        uint32_t pb[3] = {0, 0, 0}; kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, pad_buttons), pb, 12);
        uint32_t b = pb[0]; g_taps = pb[2];   /* (0020) pad_or: o que foi apertado desde a ultima leitura */
        if (pb[2]) { uint32_t z = 0; kernel_proc_copyin(pid, &z, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, pad_or), 4); }
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        menu_tick(pid, b, (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, f);
        menu_present(pid, f, &s, (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
        if (s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && (q & 1) == 0) gpu_time_sample(pid, &s);
      }
      if (t % 5 == 4 && !g_game_paused) { fflush(f); fsync(fileno(f)); }   /* (0051) nada de disco com o jogo suspenso */   /* (0023: fflush antes; as linhas ficavam no buffer do processo) (0010) no disco a cada 5 s: as ultimas linhas sobrevivem a um panic */
      if (g_gone_pid == pid) { fprintf(f, "t=%d jogo fechando: parei de tocar na memoria dele, gerados=%lu\n", t, s.gen_frames); fclose(f); return 0; }
      { /* (0008) jogo parado/suspenso (modo de repouso): pausa tudo ate ele voltar a rodar */
        static int was_paused; static uint64_t calls0; static int t_calls = -1, still_logged;
        if (g_game_paused != was_paused) { was_paused = g_game_paused; if (g_game_paused) g_diag.pauses++;   /* (0011) */
          fprintf(f, "t=%d jogo %s (stat=%d flag=%#lx)\n", t, g_game_paused ? "parado/suspenso: pausei, sem tocar na memoria dele" : "rodando de novo: voltei", g_last_stat, g_last_flag);
          t_calls = -1; }
        if (g_game_paused) continue;
        if (s.calls != calls0 || t_calls < 0) { calls0 = s.calls; t_calls = t; still_logged = 0; }
        else if (t - t_calls >= 3 && !still_logged) { still_logged = 1; game_state(pid);
          fprintf(f, "t=%d jogo sem trocar quadros ha %d s (stat=%d flag=%#lx)\n", t, t - t_calls, g_last_stat, g_last_flag); } }
      if (t % 10 == 9) gpu_time_report(f);
      { static uint32_t last_held; if (s.game_rate_held != last_held && t % 10 == 0) {   /* (0009) */
          fprintf(f, "t=%d o jogo pediu 30 Hz (menu/cutscene): segurado em 60 Hz (%u de %u pedidos, ultimo=%d)\n", t, s.game_rate_held, s.game_rate_calls, s.game_rate_last);
          last_held = s.game_rate_held; } }
      { static uint32_t last_fast; if (s.fast_n != last_fast && t % 10 == 0) {   /* (0019) */
          fprintf(f, "t=%d piso de 32,5 ms: segurou o jogo %u ms no total (ele ia passar de 30 FPS)\n", t, s.fast_n / 2);
          /* (0052) o jogo quer passar de 30 FPS o tempo todo: um patch de 60 FPS esta ligado. Avisa uma vez */
          { static uint32_t base_fast; static int t_base = -1, told;
            if (t_base < 0 || t - t_base >= 60) { base_fast = last_fast; t_base = t; }
            if (!told && s.fast_n / 2 - base_fast / 2 >= 5000) { told = 1;
              fprintf(f, "  o jogo quer passar de 30 FPS (patch de 60 FPS ligado?)%s\n", vi_on("60 FPS") ? ": VI-Patch com 60 FPS ligado" : "");
              notify(vi_on("60 FPS") ? "LPZ：请关闭 VI-Patch 中的 60 FPS 选项，LPZ 已自动提供 60 FPS"
                                     : "LPZ：检测到其他 60 FPS 补丁正在运行，请关闭以避免画面卡顿"); } }
          last_fast = s.fast_n; } }
      { static int32_t last_fix; if (s.rate_fix != last_fix) { fprintf(f, "t=%d o jogo voltou para 30 Hz: 60 Hz de novo (%d vezes)\n", t, s.rate_fix); last_fix = s.rate_fix; } }
      if (t % 5 == 2) enforce_needs(pid, f, s.calls);   /* outro patch mexeu em resolucao / motion blur? devolve */
      if (g_rb_hold && t % 5 == 4 && s.stage == 5) {   /* (1440p) refazer falhou ou sem texturas validas: tenta de novo */
        if (g_native && (!g_ext_addr[0] || !g_ext_addr[1])) { ext_scan(pid, f); CHECK_DETACH(); }
        int r = lsfg_rebuild(pid, f, &s); CHECK_DETACH(); fprintf(f, "t=%d refazer de novo: ok=%d\n", t, r); }
      {   /* rasgo na tela: o jogo pode pedir troca sem vsync; a rotina no jogo troca por vsync (arquivo /data/lpz/sem_vsync desliga) */
        static uint32_t last_fm = 0xffffffffu, last_fv = 0xffffffffu;
        FILE *sv = fopen("/data/lpz/sem_vsync", "rb"); uint32_t fv = sv ? 0u : 1u, fm = 0; if (sv) fclose(sv);
        if (fv != last_fv) { kernel_proc_copyin(pid, &fv, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, force_vsync), 4); last_fv = fv; }
        kernel_proc_copyout(pid, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, game_flip_mode), &fm, 4);
        if (fm != last_fm) { fprintf(f, "t=%d troca de tela: modo do jogo=%u (%s), forcar vsync=%u\n", t, fm, fm == 1 ? "vsync" : (fm == 2 || fm == 3 || fm == 6) ? "SEM vsync: rasga" : "outro", fv); last_fm = fm; }
      }
      if (g_report_req) {   /* "Report a problem" no menu */
        /* anti-spam: 1 report a cada 15 min e no maximo 3 por dia por console (guardado em /data/lpz/report_envios) */
        time_t now = time(NULL); long last[3] = {0, 0, 0}; int nl = 0;
        FILE *rf = fopen("/data/lpz/report_envios", "r");
        if (rf) { while (nl < 3 && fscanf(rf, "%ld", &last[nl]) == 1) nl++; fclose(rf); }
        int recent = 0, today = 0;
        for (int i = 0; i < nl; i++) { if (now - last[i] < 15 * 60) recent = 1; if (now - last[i] < 24 * 3600) today++; }
        if (recent || today >= 3) {
          snprintf(g_msg, sizeof g_msg, recent ? "  刚刚已发送，请 15 分钟后再试" : "  已达上限：每天最多发送 3 次");
          g_report_req = 0; ui_push(pid);
          goto report_done;
        }
        fflush(f); unsigned c = send_report(f, &s); char m[256];
        if (c) { rf = fopen("/data/lpz/report_envios", "w");
          if (rf) { fprintf(rf, "%ld\n", (long)now); for (int i = 0; i < nl && i < 2; i++) fprintf(rf, "%ld\n", last[i]); fclose(rf); } }
        if (c) { snprintf(g_msg, sizeof g_msg, "  已发送！本机 ID：%s", g_player_id); snprintf(m, sizeof m, "LPZ：问题日志已发送（编号 %05X），感谢反馈！", c); }
        else if (!g_network) { snprintf(g_msg, sizeof g_msg, "  网络功能已关闭 (network=0)"); snprintf(m, sizeof m, "LPZ：反馈功能已关闭（config.txt 中 network=0）"); }   /* (0012) */
        else { snprintf(g_msg, sizeof g_msg, "  发送失败，请检查网络连接"); snprintf(m, sizeof m, "LPZ：日志发送失败，请检查 PS5 网络连接"); }
        notify(m); g_report_req = 0; ui_push(pid);
      }
      report_done:;
      RD(); ov_update(pid, &s);
      if (s.stage == 5 && want_kind() != s.pipe_kind && !g_menu_open && !lp_out_ok(want_kind())) {   /* (1440p) modo sem pipe nessa saida */
        static const int K2M0[] = {0, 1, 1, 1, 2, 4, 3, 5, 6, 7};
        fprintf(f, "modo %u sem pipe para a saida %ux%u: fica o modo %u\n", want_kind(), g_out_w, g_out_h, s.pipe_kind);
        g_set.modo = s.pipe_kind <= 9 ? K2M0[s.pipe_kind] : 7;
        snprintf(g_msg, sizeof g_msg, "  %dp 不支持：%s", g_out_res, MODO_NAME[g_set.modo]); ui_push(pid);
        notify(g_set.modo == 6 ? "LPZ：当前分辨率下的 Lossless 需要重新生成 lossless.pack" : "LPZ：该模式需要 4K 输出，请将输出分辨率设为 4K 并重启游戏");
      }
      if (s.stage == 5 && want_kind() != s.pipe_kind && !g_menu_open) {   /* so depois de fechar o menu: nada de modos no caminho */
        guard_set(want_kind());   /* troca de modo pelo menu: desmonta e monta o outro */
        { char nm[256]; snprintf(nm, sizeof nm, "LPZ：正在切换至 %s，请稍候...", MODO_NAME[g_set.modo]); notify(nm); }   /* (0027) */
        uint32_t old_kind = s.pipe_kind; int r = pipe_switch(pid, f, &s, want_kind());
        CHECK_DETACH();
        { char nm[256]; snprintf(nm, sizeof nm, r ? "LPZ：%s 已就绪" : "LPZ：%s 切换失败，已恢复原模式", MODO_NAME[g_set.modo]); notify(nm); }
        snprintf(g_msg, sizeof g_msg, r ? "  已就绪：%s" : "  切换失败，已自动恢复", MODO_NAME[g_set.modo]);
        if (!r) { static const int K2M[] = {0, 1, 1, 1, 2, 4, 3, 5, 6, 7}; g_set.modo = old_kind <= 9 ? K2M[old_kind] : 1; if (old_kind >= 1 && old_kind <= 3) g_set.fluxo = (int)old_kind - 1; pipe_switch(pid, f, &s, old_kind); CHECK_DETACH(); }
        ui_push(pid);
        RD(); t_switch = t; gen_switch = s.gen_frames;
      }
      if ((g_modo_saved != g_set.modo || g_fluxo_saved != g_set.fluxo) && want_kind() == s.pipe_kind && t - t_switch >= 10 && s.gen_frames > gen_switch + 200) {
        g_modo_saved = g_set.modo; g_fluxo_saved = g_set.fluxo; settings_save(); fprintf(f, "modo %d confirmado e gravado\n", g_set.modo);
      }
      if (g_guard_on && t - g_guard_t >= 15 && s.stage == 5 && s.gen_frames + s.solo_frames > g_guard_frames + 300) { remove(MODE_GUARD); g_guard_on = 0; fprintf(f, "protecao: modo %u ok\n", s.pipe_kind); }
      if (!g_guard_on && g_guard_t < 0) { g_guard_t = t; g_guard_frames = s.gen_frames + s.solo_frames; g_guard_on = 1; }
      if (t == 30 && g_ib && s.gen_frames + s.solo_frames > 300) { remove("/data/lpz/ib_em_teste"); fprintf(f, "lista por ponteiro: ok\n"); }
      if (g_hdr) { FILE *hv = fopen("/data/lpz/hdr_com_vetores", "rb"); int arq = hv != NULL; if (hv) fclose(hv);   /* (0041/0044) */
        /* (0044) TESTADO 03/12 (test43): em HDR nem a 2304x1296 (mesmo descritor do SDR) traz vetores - com eles a imagem fica
         * toda chuviscada (a sessao principal ja tinha visto: lida crua e cena). Em HDR os vetores ficam DESLIGADOS como na
         * v1.3.1; /data/lpz/hdr_com_vetores (so para teste) liga, e mesmo assim nunca com a textura provisoria (2304x1312) */
        int prov = g_ext_w[0] && abs((int)g_ext_h[0] * 16 - (int)g_ext_w[0] * 9) > 16;
        int nv = !arq || prov;
        if (nv != g_hdr_novec) { g_hdr_novec = nv; apply_live(pid); ui_push(pid); g_ov_dirty = 1;
          fprintf(f, "t=%d HDR: vetores do jogo %s (%s, %ux%u)\n", t, nv ? "DESLIGADOS" : "ligados",
                  prov ? "textura provisoria do carregamento" : arq ? "arquivo hdr_com_vetores" : "padrao em HDR", g_ext_w[0], g_ext_h[0]); } }
      if (g_hdr) { FILE *hg = fopen("/data/lpz/hdr_sem_guard", "rb"); int on = hg == NULL; if (hg) fclose(hg);   /* arquivo presente: gerador puro em HDR */
        if (on != g_hdr_guard) { g_hdr_guard = on; apply_live(pid); ui_push(pid); fprintf(f, "t=%d HDR: Guard %s (arquivo hdr_sem_guard)\n", t, on ? "ligado" : "parado"); } }
      if (!access("/data/lpz/capturar", F_OK)) { remove("/data/lpz/capturar"); capture(pid, f, &s); CHECK_DETACH(); RD(); }
      if (!access("/data/lpz/gravar", F_OK)) { remove("/data/lpz/gravar"); record(pid, f, &s); CHECK_DETACH(); RD(); }
      if (t == 20 || (t > 0 && t % 120 == 0)) space_report(f, &s);
      if (g_vg_hold && s.stage == 5 && (g_vg_early || t % 5 == 0) && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        uint64_t a0 = g_ext_addr[0], a1 = g_ext_addr[1], a2 = g_ext_addr[2];
        int r = 0;
        if (g_vg_early) {   /* (0034) sem a intro: as texturas ja sao as finais; espera a cena 3D aparecer na profundidade */
          static int live, full, logt = -100, last_ok = -1;
          uint32_t nz, chg, nz2 = 0, chg2 = 0;
          int ok = dp_probe(pid, 0, g_ext_addr[1], g_ext_w[1], g_ext_h[1], &nz, &chg), tot = ok * 64;
          int ok2 = g_ext_addr[6] ? dp_probe(pid, 1, g_ext_addr[6], g_ext_w[6], g_ext_h[6], &nz2, &chg2) : 0;   /* a outra candidata */
          (void)ok2;
          if (nz2 > nz) { nz = nz2; chg = chg2; }
          int has = ok && nz * 5 >= (uint32_t)tot;              /* >= 20% das amostras com conteudo (o mesmo corte do contador da GPU) */
          full = has ? full + 1 : 0;
          live = has && chg * 50 >= (uint32_t)tot ? live + 1 : 0; /* e >= 2% mudando de um segundo para o outro */
          if (t - logt >= 5 || ok != last_ok) { logt = t; last_ok = ok; fprintf(f, "t=%d jogo comecou? profundidade %u de %d com conteudo, %u mudaram (leitura %d de 16)\n", t, nz, tot, chg, ok); }
          r = live >= 2 || full >= 10 || (!ok && t >= 10);       /* cena viva 2 s; ou cheia e parada 10 s (pausa); ou sem leitura: 10 s */
          if (r) fprintf(f, "t=%d jogo comecou (%s)\n", t, live >= 2 ? "cena 3D na profundidade" : full >= 10 ? "profundidade cheia" : "sem leitura da profundidade: por tempo");
        } else {
          int scanned = ext_scan(pid, f);
          CHECK_DETACH();
          if (scanned && ext_ready() && g_ext_w[0] <= 2580 && g_ext_h[0] <= 1452) {
            int ch = g_ext_addr[0] != a0 || g_ext_addr[1] != a1 || g_ext_addr[2] != a2;
            r = ch ? lsfg_rebuild(pid, f, &s) : 1;
            CHECK_DETACH();
          }
        }
        {
          if (r) { g_vg_hold = 0; g_vg_early = 0; g_vg_started = 1; apply_live(pid); t_vg_on = t; fprintf(f, "t=%d vetores do jogo prontos: frame gen ligada\n", t);
                   { char hm[256], ip[32]; g_web_pid = pid; web_open();
      (void)ip; snprintf(hm, sizeof hm, "LPZ：60 FPS 补帧已开启（按住 %s 打开菜单）", COMBOS[g_set.c_menu].name);   /* (0042) */
      notify_framegen(hm); } }
        }
        RD();
      }
      if (!g_vg_hold && t_vg_on >= 0 && (t == t_vg_on + 30 || t == t_vg_on + 120) && s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        uint64_t a0 = g_ext_addr[0], a1 = g_ext_addr[1], a2 = g_ext_addr[2];
        fprintf(f, "t=%d nova busca das texturas do jogo\n", t);
        int scanned = ext_scan(pid, f);
        CHECK_DETACH();
        if ((scanned && (g_ext_addr[0] != a0 || g_ext_addr[1] != a1 || g_ext_addr[2] != a2) && g_ext_w[0] <= 2580 && g_ext_h[0] <= 1452) ||
            (g_native && (!g_ext_addr[0] || !g_ext_addr[1]))) {   /* (643f57c) descartada fora do mapa: o lsfg_rebuild pausa a frame gen */
          int r = lsfg_rebuild(pid, f, &s); CHECK_DETACH(); fprintf(f, "  texturas mudaram: tabelas e listas refeitas ok=%d\n", r);
        }
        RD();
      }
      /* profundidade: a GPU conta, a cada quadro, quantas amostras de cada candidata tem conteudo (e[4] a escolhida,
       * e[5] a outra). Dirigindo, a do jogo esta cheia e a outra (do menu) vazia; se a escolhida ficar vazia 2 s e a
       * outra cheia, troca (tabelas refeitas). A que provar conteudo fica preferida nas buscas seguintes. */
      if (!g_vg_hold && s.stage == 5 && s.pipe_kind >= 1 && s.pipe_kind <= LP_NPIPES && LP_PIPES[s.pipe_kind - 1]->need_ext) {
        static int empty, logt = -100; int ei = -1;
        for (uint32_t i = 0; i < g_lp->nimages; i++) if (g_lp->images[i].w == 64 && g_lp->images[i].h == 1 && g_lp->images[i].fmt == 22) ei = (int)i;
        uint32_t mx[6] = {0, 0, 0, 0, 0, 0}, e[6];
        if (ei >= 0) for (int q = 0; q < 12; q++) { if (!kernel_proc_copyout(pid, lp_img_addr(ei), e, 24)) for (int z = 0; z < 6; z++) if (e[z] > mx[z]) mx[z] = e[z]; usleep(3000); }
        uint32_t smp = (mx[0] / 4u) * (mx[1] / 4u);
        if (smp && mx[4] > smp / 5u && !g_dp_good) { g_dp_good = g_ext_addr[1]; fprintf(f, "t=%d profundidade %#lx com conteudo: travada\n", t, g_dp_good); }
        /* reserva (so se a conhecida nao existir nesta sessao): troca uma vez para a que tem conteudo; depois de travada, nunca */
        empty = (!g_dp_good && smp && g_ext_addr[6] && mx[4] < smp / 100u && mx[5] > smp / 20u) ? empty + 1 : 0;
        if (t - logt >= 10) { logt = t; fprintf(f, "t=%d profundidade: escolhida %#lx com conteudo %u, outra %#lx com %u (de %u amostras), mudou %u\n", t, g_ext_addr[1], mx[4], g_ext_addr[6], mx[5], smp, mx[2]); }
        if (empty >= 2) {
          empty = 0;
          uint64_t ta = g_ext_addr[1]; uint32_t tw = g_ext_w[1], th = g_ext_h[1], tsw = g_ext_sw[1], td[8];
          uint64_t descriptor_at = g_ext_descriptor_at[1];
          g_ext_descriptor_at[1] = g_ext_descriptor_at[6];
          g_ext_descriptor_at[6] = descriptor_at;
          memcpy(td, g_ext_desc[1], sizeof td);
          g_ext_addr[1] = g_ext_addr[6]; g_ext_w[1] = g_ext_w[6]; g_ext_h[1] = g_ext_h[6]; g_ext_sw[1] = g_ext_sw[6]; memcpy(g_ext_desc[1], g_ext_desc[6], sizeof td);
          g_ext_addr[6] = ta; g_ext_w[6] = tw; g_ext_h[6] = th; g_ext_sw[6] = tsw; memcpy(g_ext_desc[6], td, sizeof td);
          int r = lsfg_rebuild(pid, f, &s);
          CHECK_DETACH();
          fprintf(f, "t=%d profundidade vazia (%u de %u): trocada para %#lx, refeito ok=%d\n", t, mx[4], smp, g_ext_addr[1], r);
        }
      }
      if (find_game() != pid) { fprintf(f, "jogo fechou apos %d s, gerados=%lu\n", t, s.gen_frames); fclose(f); return 0; }
      RD();
      if (t == 10 || t == 30 || t == 90 || (t > 90 && t % 120 == 0)) pace_report(f, &s);
      if (s.stage == 5) trip_sample(&s);
      if (t % 30 == 0) trip_report(f, t, &s);
      { /* (0006) frequencia real da tela: a frame gen e feita para 60 Hz; em 120 Hz o ritmo quebra (issue #42) */
        /* (0050) issues #82/#75: o "t" do laco NAO e segundo de relogio (um passo demora mais ou menos conforme o trabalho);
         * dividir por ele dava 171/185/136 Hz seguidos de ~70 Hz em TV de 60 Hz (reports 4NLHQW, HX5UCD, 3B65EK) e o aviso de
         * 120 Hz saia sozinho. Agora mede com o relogio real (CLOCK_MONOTONIC) e so avisa com 2 janelas seguidas entre 100 e
         * 140 Hz (120 Hz de verdade da ~120 sempre; um salto do contador depois de um carregamento nao passa de uma janela) */
        static uint64_t vb0, vms0; static int vt0 = -1, hz_logged, hz120_warned, hz_hi;
        struct timespec vts; clock_gettime(CLOCK_MONOTONIC, &vts); uint64_t vms = (uint64_t)vts.tv_sec * 1000 + vts.tv_nsec / 1000000;
        if (s.vbl_count && (vt0 < 0 || vms - vms0 >= 5000)) {
          if (vt0 >= 0 && s.vbl_count > vb0) {
            double hz = (double)(s.vbl_count - vb0) * 1000.0 / (double)(vms - vms0); g_diag.hz = (int)(hz + 0.5);   /* (0011) */
            int hi = hz > 100 && hz < 140; hz_hi = hi ? hz_hi + 1 : 0;
            if (!hz_logged || (hz > 100) != (hz_logged > 100)) { fprintf(f, "t=%d tela: %.0f Hz\n", t, hz); hz_logged = (int)hz; }
            if (hz_hi >= 2 && !hz120_warned) { hz120_warned = 1;
              /* (0049) issue #75: o VI-Patch v1.9.1 vem com "120 Hz" ligado por padrao e poe a tela em 120 Hz mesmo com o
               * 120 Hz desligado nas configuracoes do PS5; o aviso antigo mandava mexer no PS5 e nao resolvia */
              if (vi_on("120 Hz")) { fprintf(f, "  (VI-Patch com 120 Hz ligado)\n"); notify("LPZ：检测到 VI-Patch 开启了 120 Hz，请在 VI-Patch 中关闭以获得流畅 60 FPS"); }
              else notify("LPZ：当前 PS5 输出为 120 Hz，请在主机视频设置中关闭 120 Hz 以获得流畅 60 FPS"); }
          }
          vb0 = s.vbl_count; vt0 = t; vms0 = vms;
        } }
      if (t % 30 == 5 && s.pipe_kind >= 1 && g_lp->scr_wave) {    /* registrador de scratch do jogo (guardado pela lista) */
        uint32_t tr = 0xdeadbeef; kernel_proc_copyout(pid, s.va + g_lp->off_mark + 0x100, &tr, 4);
        fprintf(f, "t=%d TMPRING do jogo=%#x (o nosso=%#x)\n", t, tr, g_lp->scr_waves | ((g_lp->scr_wave >> 10) << 12));
      }
      if (t % 60) { if (s.stage < 0) break; lc = s.calls; lg = s.gen_frames; continue; }
#else
    for (int t = 0; t < DUR; t++) {
      sleep(1); RD(); ov_update(pid, &s);
      if (t == 10 || t == 25) pace_report(f, &s);
#endif
      fprintf(f, "t=%2d stage=%d chamadas/s=%lu gerados/s=%lu palavras=%u skip(esp=%lu ruim=%lu idx=%lu espera=%lu rc=%#x)\n", t + 1, s.stage,
              s.calls - lc, s.gen_frames - lg, s.last_words, s.skip_space, s.skip_bad, s.skip_idx, s.skip_wait, s.wait_rc);
      lc = s.calls; lg = s.gen_frames;
      if (s.stage < 0) break;
    }
  }
  if (pad_rc == 0 || reuse_pad) { quiet_pad(pid); release_got(pid, f, MH_PAD_GOT, pad_mine, pad_orig); }
  if (rate_rc == 0) { uint32_t z0 = 0; kernel_proc_copyin(pid, &z0, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, rate_hooked), 4);   /* (0020) */
    release_got(pid, f, MH_RATE_GOT, rate_mine, rate_orig); }
  SETI(req_stop, 1);
  for (i = 0; i < 50; i++) { usleep(100000); RD(); if (s.stage == 9 || s.stage == -1 || s.stage == -2 || s.stage == -4) break; }
  fprintf(f, "taxa de troca: 60Hz rc=%#x  volta 30Hz rc=%#x\n", s.rc_rate, s.rc_rate_back);
  fprintf(f, "parada: stage=%d munmap=%#x release=%#x gerados=%lu\n", s.stage, s.rc_munmap, s.rc_release, s.gen_frames);
  int urc = write_code(pid, HOOK, ORIG, 5);
  kernel_proc_copyout(pid, HOOK, cur, 5);
  fprintf(f, "desinstalado rc=%d original=%d\n", urc, !memcmp(cur, ORIG, 5));
  fclose(f);
#ifdef AUTO
  usleep(1500000);
  if (!game_gone(pid) && find_game() == pid) { char m[256]; snprintf(m, sizeof m, "LPZ：60 FPS 补帧已停止%s，游戏继续以 30 FPS 运行", g_why); notify(m); }   /* (0042) era "MihawkGen OFF" */
#else
  notify(MODE == 1 ? "LPZ：MihawkGen 快照已保存" : "LPZ：MihawkGen 已关闭");
#endif
  return 0;
}
