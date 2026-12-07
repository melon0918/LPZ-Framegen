/* Menoli boot3 - na abertura: 3o buffer de tela (intercepta o registro dos buffers do jogo,
 * acrescentando um nosso no mesmo conjunto) + reduz o heap de render ("transient") do jogo na abertura, para sobrar
 * memoria direta livre (para a frame gen). Nao altera arquivos: so a memoria do processo.
 *
 * Fluxo: rodar com o jogo FECHADO -> espera o jogo abrir (ate 10 min) -> congela o processo
 * (SIGSTOP) -> confere os bytes originais e que o heap ainda nao foi criado -> troca
 * 0x2d80 paginas (728 MB) por HEAP_PAGES -> descongela. Log em /data/lpz/LPZ_LOG.txt (0036: um log so)
 * Baseado nos enderecos publicados pelo an FPS unlocker for PS5 (base_highres). */
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <ps5/kernel.h>
#include "../shared/lpz_notify.h"
#include "../shared/tv_res.h"   /* (06/12) Output resolution: Auto (resolucao da TV pelo log do sistema) */
#ifdef FOUR_BUF
#include "cave4.h"   /* versao Private: 3o e 4o buffer (quadro extra quando o jogo atrasa) */
#else
#include "cave.h"
#include "../shared/vi_guard.h"   /* (0038) convivencia com o VI-Patch (do Kuri - LPZ): o VI-Patch tem prioridade */
#include "../shared/ehcave.h"    /* (0038) a rotina do 3o buffer vive no fim do .eh_frame do jogo (do Kuri - LPZ) */
static uint64_t g_cave_va;
#endif
typedef struct { uint32_t app_id; uint64_t u1; uint32_t app_type; char title_id[10]; char u2[0x3c]; } app_info_t;
int sceKernelGetAppInfo(pid_t pid, app_info_t *info);
/* (0042) aviso de falha com motivo: marca para o launcher nao repetir um aviso generico */
static void notify_fail(const char *msg);
static void notify(const char *msg) {
  lpz_notify(msg);
}
#define BASE            0x400000UL
#define HEAP_IMM        (BASE + 0x3e0fb70)   /* b8 50350000 (Pro) bb 802d0000 (base) */
#define HEAP_CREATED    (BASE + 0xe3d1f20)   /* qword: paginas do heap, 0 ate ser criado */
#define HEAP_PAGES_STOCK 0x2d80u             /* 728 MB em paginas de 64 KB */
#ifdef FOUR_BUF
#define POOL_CUT         0xA000000ULL        /* 160 MB: 2 buffers de tela (64) + MihawkGen (94) */
#else
#define POOL_CUT         0x8000000ULL        /* 128 MB tirados do pool principal */
#endif
static const uint8_t STOCK[10] = {0xb8, 0x50, 0x35, 0x00, 0x00, 0xbb, 0x80, 0x2d, 0x00, 0x00};

static FILE *g_log;
static long ms_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

static pid_t find_game(void) {
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0}; size_t sz = 0; pid_t found = -1;
  if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
  sz += 16 * 1024;
  void *buf = malloc(sz); if (!buf) return -1;
  if (sysctl(mib, 4, buf, &sz, NULL, 0)) { free(buf); return -1; }
  for (char *p = buf; p < (char *)buf + sz;) { struct kinfo_proc *ki = (struct kinfo_proc *)p; if (ki->ki_structsize <= 0) break; p += ki->ki_structsize;
    if (strcmp(ki->ki_comm, "eboot.bin")) continue;
    app_info_t ai; memset(&ai, 0, sizeof ai);
    if (!sceKernelGetAppInfo(ki->ki_pid, &ai) && strstr(ai.title_id, "38500")) { found = ki->ki_pid; break; } }
  free(buf); return found;
}
static int read_weather_fix(void) {   /* (0004, danidomi) "weather_fix=0" no config deixa o clima para outro patch */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "weather_fix=", 12)) v = atoi(l + 12); fclose(c); }
  return v;
}
static int read_no_vignette(void) {
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "no_vignette=", 12)) v = atoi(l + 12); fclose(c); }
  return v != 0;
}
#include <errno.h>
#ifndef P_WEXIT
#define P_WEXIT 0x02000   /* sys/proc.h: saindo */
#endif
#ifndef SZOMB
#define SZOMB 5           /* sys/proc.h: zumbi */
#endif
static int game_leaving(pid_t pid) {   /* (0007/0008) o jogo esta fechando ou ja fechou: nao tocar nele */
  if (pid <= 0) return 0;
  static union { struct kinfo_proc ki; char raw[4096]; } u; size_t sz = sizeof u;
  int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, pid};
  if (sysctl(mib, 4, &u, &sz, NULL, 0)) return errno == ESRCH;
  if (sz < __builtin_offsetof(struct kinfo_proc, ki_stat) + 1) return 0;
  return (u.ki.ki_flag & P_WEXIT) || u.ki.ki_stat == SZOMB;
}
static int lpz_copyin(pid_t pid, const void *b, intptr_t a, size_t n) { return game_leaving(pid) ? -1 : kernel_proc_copyin(pid, b, a, n); }
static int lpz_copyout(pid_t pid, intptr_t a, void *b, size_t n) { return game_leaving(pid) ? -1 : kernel_proc_copyout(pid, a, b, n); }
#define kernel_proc_copyin lpz_copyin
#define kernel_proc_copyout lpz_copyout
static int write_code(pid_t pid, intptr_t addr, const void *buf, size_t len) {
  if (!kernel_proc_copyin(pid, buf, addr, len)) return 0;
  intptr_t pg = addr & ~0x3fffL; size_t n = ((addr + len + 0x3fff) & ~0x3fffL) - pg;
  int old = kernel_get_vmem_protection(pid, pg, n);
  if (kernel_mprotect(pid, pg, n, PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
  int rc = kernel_proc_copyin(pid, buf, addr, len);
  kernel_mprotect(pid, pg, n, old);
  return rc;
}
static const uint32_t POOL_RVAS[10] = {0xc7a3e1u, 0xc7a627u, 0x148f3b7u, 0x64a230eu, 0x67a2cf2u,
                                       0x8480de4u, 0x84811d7u, 0x85443a4u, 0x8b032ecu, 0x8b03968u};
static const uint64_t POOL_STOCK = 0x185c00000ULL;
/* ---- 1440p NATIVO (porte do fork do thegl0w, commits bac1bdd, 64df9e6, ee4afc5, 928b7ba). DESLIGADO por padrao:
 * "saida=1440" no config liga; "nativo=0" deixa so a swapchain 1440p (tela 4K). Tudo com o jogo congelado, logo depois do
 * gancho do 3o buffer, antes do ApplySettings. Cada byte e conferido antes; escrita que falhar e desfeita.
 *  - saida: as 3 leituras de largura/altura do CSettingsManager::ApplySettings viram imediatos 2560x1440 (sites publicados
 *    pelo HSgod, output_res; os bytes sao do thegl0w). Callback de tamanho de render: so sem nativo ("saida_cb").
 *  - nativo: a constante 0x9aaacc0 = {3840,2160,60,1} da tabela de modos de video (0xe3bd480) e as entradas ja preenchidas
 *    a partir dela (SDR 0xe3bd4ac, HDR 0xe3bd504) viram 2560x1440: o jogo inteiro ve uma tela 1440p (como numa TV 1080p).
 *    Console (thegl0w, exp1440-f): escala 1.0 rodou 271 s estavel; sem a tabela caia em 6-7 s.
 *  - viewports/HUD ("ui_1440=0" deixa como vem; true-1440p v0.3.0 do thegl0w, patches 4 e 5): os 12 vmovsd do par de
 *    tamanho de tela 0xe7bbaa4 passam a ler a constante (so o rel32: tela de carregamento pequena); a UI feita em 4K:
 *    GetWidth/GetHeight da tela de UI = 3840/2160, o layout das raizes em 3840x2160, e a medida das raizes le o 2/3 do
 *    proprio jogo (0x9c7b9ec) no lugar de 1.0.
 * Convivencia com o VI-Patch: das opcoes dele, so as de resolucao (1080p, 720p) mexem num byte nosso daqui (o TAA2U da
 * escala); com uma delas ligada o 1440p inteiro fica de fora (log). */
static int g_saida, g_nativo;   /* 1440 ou 1080 / 1 quando aplicados */
static int read_cfg(const char *key, int def) {
  int v = def; size_t n = strlen(key); FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, key, n) && l[n] == '=') v = atoi(l + n + 1); fclose(c); }
  return v;
}
/* (06/12) HDR na abertura do jogo. A opcao "HDR" do PS5 (Tela e video > Saida de video) e a chave 0x0a150000 do registro
 * do sistema: 1 = desligado, 0 = automatico (achada no console comparando o registro inteiro com o HDR ligado e desligado;
 * so ela mudou). Desligado = SDR com certeza. Automatico = HDR se a TV aceitar: vale o que a ultima sessao viu
 * (/data/lpz/tela_hdr, "hdr chave", gravado pelo mihawk) se ela teve a mesma chave; senao conta como HDR.
 * O registro e lido pela libSceRegMgr (-lSceRegMgr no build; carregar na hora com dlsym pelo nome nao achou a funcao). */
int sceRegMgrGetInt(uint32_t key, int *val);
static int read_reg_hdr(void) {   /* valor da chave (0/1/...) ou -1 se nao leu */
  int v = -1; return sceRegMgrGetInt(0x0a150000u, &v) == 0 ? v : -1;
}
static int read_tela_hdr(void) {   /* 1 = HDR, 0 = SDR, -1 = nao sabe */
  int reg = read_reg_hdr(), h = -1, r = -2;
  FILE *c = fopen("/data/lpz/tela_hdr", "r"); if (c) { if (fscanf(c, "%d %d", &h, &r) < 1) h = -1; fclose(c); }
  FILE *w = fopen("/data/lpz/tela_reg", "w"); if (w) { fprintf(w, "%d\n", reg); fclose(w); }   /* o mihawk junta ao tela_hdr */
  int v = reg == 1 ? 0 : reg >= 0 ? (r == reg && h >= 0 ? h : 1) : h;
  fprintf(g_log, "HDR na abertura: opcao do PS5 %s (chave %d), ultima sessao %s -> %s\n", reg == 1 ? "desligado" : reg >= 0 ? "automatico" : "nao lida",
          reg, h == 1 ? "HDR" : h == 0 ? "SDR" : "?", v == 1 ? "HDR" : v == 0 ? "SDR" : "nao sabe");
  return v;
}
static int modetab_check(pid_t pid, int filled[2]) {   /* 0 = original (pode aplicar), <0 = bytes desconhecidos: nao mexe */
  static const uint8_t K4[16] = {0x00, 0x0f, 0, 0, 0x70, 0x08, 0, 0, 0x3c, 0, 0, 0, 0x01, 0, 0, 0};   /* {3840,2160,60,1} */
  static const uint32_t ENT[2] = {0xe3bd4acu, 0xe3bd504u};
  uint8_t k[16]; uint32_t t[4];
  if (kernel_proc_copyout(pid, BASE + 0x9aaacc0, k, 16) || memcmp(k, K4, 16)) return -1;
  for (int i = 0; i < 2; i++) {   /* cada entrada: toda zero (inicializador ainda nao rodou) ou exatamente a do 4K */
    if (kernel_proc_copyout(pid, BASE + ENT[i], t, 16)) return -2;
    filled[i] = !memcmp(t, K4, 16);
    if (!filled[i] && (t[0] | t[1] | t[2] | t[3])) return -3;
  }
  return 0;
}
static int modetab_write(pid_t pid, const int filled[2], uint32_t w, uint32_t h) {
  static const uint32_t SITE[3] = {0x9aaacc0u, 0xe3bd4acu, 0xe3bd504u};
  for (int i = 0; i < 3; i++) {
    if (i && !filled[i - 1]) continue;
    uint32_t wh[2] = {w, h}, chk[2];
    if (write_code(pid, BASE + SITE[i], wh, 8) || kernel_proc_copyout(pid, BASE + SITE[i], chk, 8) || chk[0] != w || chk[1] != h) {
      static const uint32_t K4WH[2] = {3840, 2160};   /* desfaz: tabela pela metade e o 1080p de reserva do teste d */
      for (int j = 0; j <= i; j++) if (!j || filled[j - 1]) write_code(pid, BASE + SITE[j], K4WH, 8);
      return -1 - i;
    }
  }
  return 0;
}
static const struct { uint32_t rva; uint8_t op[4]; uint32_t old, neu; } VP[12] = {
  {0x44a3343u, {0xc5,0xfb,0x10,0x05}, 0x0a318759u, 0x05607975u}, {0x44a3552u, {0xc5,0xfb,0x10,0x05}, 0x0a31854au, 0x05607766u},
  {0x44a3768u, {0xc5,0xfb,0x10,0x05}, 0x0a318334u, 0x05607550u}, {0x44a397eu, {0xc5,0xfb,0x10,0x05}, 0x0a31811eu, 0x0560733au},
  {0x44a3b94u, {0xc5,0xfb,0x10,0x05}, 0x0a317f08u, 0x05607124u}, {0x44a3daau, {0xc5,0xfb,0x10,0x05}, 0x0a317cf2u, 0x05606f0eu},
  {0x853ec26u, {0xc5,0xfb,0x10,0x0d}, 0x0627ce76u, 0x0156c092u}, {0x853ee73u, {0xc5,0xfb,0x10,0x0d}, 0x0627cc29u, 0x0156be45u},
  {0x853f0c0u, {0xc5,0xfb,0x10,0x0d}, 0x0627c9dcu, 0x0156bbf8u}, {0x853f30du, {0xc5,0xfb,0x10,0x0d}, 0x0627c78fu, 0x0156b9abu},
  {0x853f55au, {0xc5,0xfb,0x10,0x0d}, 0x0627c542u, 0x0156b75eu}, {0x853f7a7u, {0xc5,0xfb,0x10,0x0d}, 0x0627c2f5u, 0x0156b511u},
};
/* os pontos da UI (5a getters, 5b layout das raizes, 5c rel32 da escala) */
static const struct fix_ui { uint32_t rva; uint8_t len, old[9], neu[9]; } UI5[7] = {
  {0x1963f30u, 6, {0x8b, 0x05, 0x2a, 0xa3, 0x3e, 0x0b}, {0xb8, 0x00, 0x0f, 0x00, 0x00, 0xc3}},               /* mov eax,3840; ret */
  {0x1963f40u, 6, {0x8b, 0x05, 0x1e, 0xa3, 0x3e, 0x0b}, {0xb8, 0x70, 0x08, 0x00, 0x00, 0xc3}},               /* mov eax,2160; ret */
  {0x1c8ac97u, 7, {0x44, 0x8b, 0x2d, 0xc2, 0x35, 0x0c, 0x0b}, {0x41, 0xbd, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r13d,3840 */
  {0x1c8acb2u, 6, {0x8b, 0x05, 0xac, 0x35, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8b12au, 7, {0x44, 0x8b, 0x25, 0x2f, 0x31, 0x0c, 0x0b}, {0x41, 0xbc, 0x00, 0x0f, 0x00, 0x00, 0x90}},   /* mov r12d,3840 */
  {0x1c8b145u, 6, {0x8b, 0x05, 0x19, 0x31, 0x0c, 0x0b},       {0xb8, 0x70, 0x08, 0x00, 0x00, 0x90}},         /* mov eax,2160 */
  {0x1c8a400u, 9, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xd3, 0xfe, 0xfe, 0x07}, {0xc4, 0xe2, 0x79, 0x18, 0x05, 0xe3, 0x15, 0xff, 0x07}},   /* vbroadcastss [1.0] -> [2/3] (1080p: ui_write troca o rel32) */
};
/* (1080p) a mesma escala do HUD para uma saida 1920x1080: 0.5 = 1920/3840, a constante 0.5f do proprio jogo em 0x9aaa210
 * (conferida no eboot: 00 00 00 3f); rel32 do vbroadcastss (fim 0x1c8a409) = 0x07e1fe07 */
static const uint8_t UI_HALF[9] = {0xc4, 0xe2, 0x79, 0x18, 0x05, 0x07, 0xfe, 0xe1, 0x07};
static int g_ui_out;   /* 1440 ou 1080: qual escala o ui_write escreve */
static const uint8_t *ui_neu(int j) { return j == 6 && g_ui_out == 1080 ? UI_HALF : UI5[j].neu; }
static int ui_check(pid_t pid) {   /* 0 = tudo original */
  uint8_t cur[9]; uint32_t rel, k23 = 0, kh = 0;
  for (int i = 0; i < 12; i++)
    if (kernel_proc_copyout(pid, BASE + VP[i].rva, cur, 8) || memcmp(cur, VP[i].op, 4) || (memcpy(&rel, cur + 4, 4), rel != VP[i].old)) return -1 - i;
  for (int i = 0; i < 7; i++)
    if (kernel_proc_copyout(pid, BASE + UI5[i].rva, cur, UI5[i].len) || memcmp(cur, UI5[i].old, UI5[i].len)) return -20 - i;
  if (kernel_proc_copyout(pid, BASE + 0x9c7b9ecu, &k23, 4) || k23 != 0x3f2aaaabu) return -30;   /* o 2/3 do jogo */
  if (g_ui_out == 1080 && (kernel_proc_copyout(pid, BASE + 0x9aaa210u, &kh, 4) || kh != 0x3f000000u)) return -31;   /* o 0.5 do jogo */
  return 0;
}
static int ui_write(pid_t pid) {
  int i, j, rc = 0; uint8_t chk[9];
  for (i = 0; i < 12 && !rc; i++)
    if (write_code(pid, BASE + VP[i].rva + 4, &VP[i].neu, 4) || kernel_proc_copyout(pid, BASE + VP[i].rva + 4, chk, 4) || memcmp(chk, &VP[i].neu, 4)) rc = -1 - i;
  for (j = 0; j < 7 && !rc; j++)
    if (write_code(pid, BASE + UI5[j].rva, ui_neu(j), UI5[j].len) || kernel_proc_copyout(pid, BASE + UI5[j].rva, chk, UI5[j].len) || memcmp(chk, ui_neu(j), UI5[j].len)) rc = -20 - j;
  if (rc) {   /* devolve tudo o que foi tentado (o que falhou incluido) */
    for (int q = 0; q < i; q++) write_code(pid, BASE + VP[q].rva + 4, &VP[q].old, 4);
    for (int q = 0; q < j; q++) write_code(pid, BASE + UI5[q].rva, UI5[q].old, UI5[q].len);
  }
  return rc;
}
/* (1080p) out = 1440 ou 1080. O 1080p e sempre nativo (tabela de modos + HUD): sem ela a cena seguiria o tamanho do 4K
 * (2304x1296), maior que a saida, e a frame gen recusaria. Retorna out = aplicado, 0 = ficou 4K */
static int apply_saida(pid_t pid, int out) {   /* congelado, antes da swapchain existir */
  static const uint32_t OUT_RVA[3] = {0x3f73db4u, 0x3f73dc9u, 0x3f73dd7u};   /* mov eax,[rbx+0xe10] / mov eax,[rbx+0xe14] / mov ecx,[rbx+0xe14] */
  static const uint8_t OUT_ORIG[3][6] = {{0x8b, 0x83, 0x10, 0x0e, 0, 0}, {0x8b, 0x83, 0x14, 0x0e, 0, 0}, {0x8b, 0x8b, 0x14, 0x0e, 0, 0}};
  static const uint8_t S1[6] = {0x8b, 0x88, 0x08, 0x06, 0, 0}, S2[6] = {0x8b, 0x90, 0x0c, 0x06, 0, 0};   /* callback de tamanho de render */
  static const uint8_t C1[7] = {0x0f, 0x45, 0x88, 0xf0, 0x05, 0, 0}, C2[7] = {0x0f, 0x45, 0x90, 0xf4, 0x05, 0, 0};
  static const uint8_t NOP7[7] = {0x0f, 0x1f, 0x80, 0, 0, 0, 0};
  const uint32_t w = out == 1080 ? 1920 : 2560, h = out == 1080 ? 1080 : 1440;
  int nat = out == 1080 || read_cfg("nativo", 1) != 0, filled[2] = {0, 0}, ui = read_cfg("ui_1440", 1) != 0;
  int hdr = read_tela_hdr();   /* (06/12) le o registro do PS5 na hora: ja na 1a abertura */
  /* (06/12) vale tambem com o PS5 mandando 1080p para a tela: medido no console (saida de video em 1080p, HDR), o jogo
   * desenha os buffers de tela em 4K do mesmo jeito (32 MB por quadro) e o PS5 reduz. Em HDR nao ha saida menor que o 4K */
  if (out == 1080 && hdr == 1) {   /* (06/12) 1080p em HDR: a tela final do jogo e 4K de qualquer jeito (como no 1440p) e o 1080p
                                    * so roda com a tabela de modos, que em HDR deixa o menu e o HUD pequenos: fica o 4K */
    fprintf(g_log, "1080p: HDR (tela final 4K): fica a saida 4K\n"); return 0; }
  if (out == 1440 && nat && hdr == 1) {
    /* (06/12) HDR: o jogo desenha a tela final em 4K mesmo com a tabela de modos nativa (lido no console: os 32 MB dos buffers
     * de tela mudam a cada quadro), entao a TV recebe 4K de qualquer jeito. Com a tabela, o menu do jogo e o HUD saiam no canto
     * (desenhados em 2560x1440 dentro do 4K). Em HDR fica a saida 1440p sem a tabela (a que abre). /data/lpz/tela_hdr e
     * gravado pelo mihawk a cada sessao (formato de tela do jogo); trocar SDR/HDR no PS5 vale a partir da sessao seguinte */
    nat = 0; fprintf(g_log, "1440p nativo: HDR (tela final 4K): fica a saida 1440p sem a tabela de modos\n");
  }
  g_ui_out = out;
  if (vi_on("1080p") || vi_on("720p")) {   /* mexem no TAA2U (a escala da cena): o 1440p/1080p nao convive com eles */
    fprintf(g_log, "%dp: VI-Patch com %s ligado (mexe na mesma escala): nao aplicado, saida 4K\n", out, vi_on("1080p") ? "1080p" : "720p"); return 0; }
  for (int i = 0; i < 3; i++) {
    uint8_t c6[6]; if (kernel_proc_copyout(pid, BASE + OUT_RVA[i], c6, 6) || memcmp(c6, OUT_ORIG[i], 6)) { fprintf(g_log, "saida %dp: local %d diferente, saida 4K\n", out, i); return 0; }
  }
  if (nat) { int rc = modetab_check(pid, filled);
    if (rc && out == 1080) { fprintf(g_log, "1080p: tabela de modos de video diferente (rc=%d), saida 4K\n", rc); return 0; }
    if (rc) { fprintf(g_log, "1440p nativo: tabela de modos de video diferente (rc=%d), fica a saida 1440p sem ela\n", rc); nat = 0; } }
  if (nat && ui) { int rc = ui_check(pid);
    if (rc) { fprintf(g_log, "%dp nativo: viewports/HUD com bytes diferentes (rc=%d): ficam como vem\n", out, rc); ui = 0; } }
  int cb = read_cfg("saida_cb", nat ? 0 : 1) != 0;   /* nativo (como no teste f): o callback fica como vem */
  if (cb) {
    uint8_t a[6], b[6], c[7], d[7];
    if (kernel_proc_copyout(pid, BASE + 0x64fe33f, a, 6) || kernel_proc_copyout(pid, BASE + 0x64fe352, b, 6) ||
        kernel_proc_copyout(pid, BASE + 0x64fe368, c, 7) || kernel_proc_copyout(pid, BASE + 0x64fe375, d, 7) ||
        memcmp(a, S1, 6) || memcmp(b, S2, 6) || memcmp(c, C1, 7) || memcmp(d, C2, 7)) { fprintf(g_log, "saida %dp: callback diferente, fica como vem\n", out); cb = 0; }
  }
  for (int i = 0; i < 3; i++) {
    uint32_t v = i == 0 ? w : h; uint8_t p[6] = {(uint8_t)(i == 2 ? 0xb9 : 0xb8), 0, 0, 0, 0, 0x90}; memcpy(p + 1, &v, 4);
    if (write_code(pid, BASE + OUT_RVA[i], p, 6)) {   /* escrita pela metade deixaria largura e altura trocadas: desfaz */
      for (int j = 0; j < i; j++) write_code(pid, BASE + OUT_RVA[j], OUT_ORIG[j], 6);
      fprintf(g_log, "saida %dp: escrita %d falhou, saida 4K\n", out, i); return 0;
    }
  }
  if (nat) {   /* depois dos pontos da saida (tabela que falhar deixa o teste c: saida 1440p, tela 4K) */
    int rc = modetab_write(pid, filled, w, h);
    if (rc && out == 1080) {   /* 1080p sem a tabela nao roda (a cena ficaria maior que a saida): volta a saida para 4K */
      for (int j = 0; j < 3; j++) write_code(pid, BASE + OUT_RVA[j], OUT_ORIG[j], 6);
      fprintf(g_log, "1080p: escrita da tabela falhou (rc=%d), desfeita: saida 4K\n", rc); return 0; }
    if (rc) { fprintf(g_log, "1440p nativo: escrita da tabela falhou (rc=%d), desfeita: saida 1440p sem ela\n", rc); nat = 0; }
    else fprintf(g_log, "%dp nativo: tabela de modos de video %ux%u (constante; ja preenchidas: SDR %s, HDR %s)\n",
                 out, w, h, filled[0] ? "sim" : "nao", filled[1] ? "sim" : "nao");
    g_nativo = nat;
    if (nat && ui) {   /* os viewports apontam para a constante: so depois de ela dizer 2560x1440 */
      int r2 = ui_write(pid);
      if (r2) fprintf(g_log, "%dp nativo: escrita viewports/HUD falhou (rc=%d), desfeita\n", out, r2);
      else fprintf(g_log, "%dp nativo: 12 viewports de tela -> %ux%u, HUD/menus em 3840x2160 na escala %s\n", out, w, h, out == 1080 ? "1/2" : "2/3");
    } else if (nat) fprintf(g_log, "%dp nativo: viewports/HUD como vem (ui_1440=0 ou bytes diferentes)\n", out);
  }
  if (cb) {   /* mov ecx,[rax+0x608] / mov edx,[rax+0x60c] -> mov ecx,w / mov edx,h; os 2 cmovne de "tamanho forcado" -> nop */
    uint8_t pa[6] = {0xb9, 0, 0, 0, 0, 0x90}, pb[6] = {0xba, 0, 0, 0, 0, 0x90}; memcpy(pa + 1, &w, 4); memcpy(pb + 1, &h, 4);
    int rc = write_code(pid, BASE + 0x64fe33f, pa, 6) | write_code(pid, BASE + 0x64fe352, pb, 6) |
             write_code(pid, BASE + 0x64fe368, NOP7, 7) | write_code(pid, BASE + 0x64fe375, NOP7, 7);
    fprintf(g_log, "saida %dp: callback de tamanho rc=%d\n", out, rc);
  }
  fprintf(g_log, "saida %dp: swapchain %ux%u, callback %s, %s\n", out, w, h, cb ? "do tamanho da saida" : "como vem", g_nativo ? "nativo" : "tela 4K");
  return out;
}
/* com o processo congelado: 1 = aplicado, 0 = ainda nao carregado (tentar de novo), <0 = desistir */
static int try_patch(pid_t pid) {
  uint8_t cur[10]; uint64_t created = 0;
  if (kernel_proc_copyout(pid, HEAP_IMM, cur, sizeof cur)) return 0;      /* eboot ainda nao mapeado */
  if (cur[0] == 0 && cur[5] == 0) return 0;
  if (memcmp(cur, STOCK, 10)) {
    fprintf(g_log, "bytes do heap diferentes: "); for (int i = 0; i < 10; i++) fprintf(g_log, "%02x", cur[i]);
    fprintf(g_log, "\n"); return -1;
  }
  if (kernel_proc_copyout(pid, HEAP_CREATED, &created, 8)) return 0;
  if (created) { fprintf(g_log, "tarde demais: heap ja criado (%lu paginas)\n", created); return -2; }
  /* memoria para a frame gen: tirada do POOL PRINCIPAL do jogo (streaming, 6236 MB), como o
   * unlocker faz no base_highres; o heap de render fica no tamanho original (resolucao maior). */
  { uint8_t rec[0x80]; int used = 0;   /* (v1.2.1) o registro do 3o buffer tem que estar livre: outro patch do jogo usando a area? nao mexe em nada */
    if (kernel_proc_copyout(pid, CAVE_STATE, rec, sizeof rec)) return 0;
    for (size_t i = 0; i < sizeof rec; i++) used |= rec[i];
    if (used) { fprintf(g_log, "registro do 3o buffer (%#llx) em uso por outro patch: nada aplicado\n", (unsigned long long)CAVE_STATE);
      notify_fail("LPZ：60 FPS 已停用，其他插件占用了所需内存，游戏将以 30 FPS 运行"); return -8; } }
  { const char *vc = vi_hard_conflict();   /* (0038) uma opcao ligada do VI-Patch usa a mesma memoria: nao mexe em nada */
    if (vc) { fprintf(g_log, "VI-Patch \"%s\" ligado: usa a mesma memoria do LPZ; nada aplicado (o VI-Patch tem prioridade)\n", vc);
      { char m[256]; snprintf(m, sizeof m, "LPZ：60 FPS 已停用，请先关闭 VI-Patch 中的「%s」选项", vc); notify_fail(m); } return -9; } }
  { static int eh_fails;   /* (0040) o boot3 pega o jogo no 1o milissegundo: o modulo pode ainda nao estar todo na lista */
    uint64_t ehb = eh_cave_base(pid, eh_fails ? NULL : g_log);   /* (0038) fora das cavernas de .text/bss do VI-Patch */
    if ((!ehb || eh_make_exec(pid, ehb, NULL)) && ++eh_fails < 1500) return 0;   /* (0040) tenta de novo */
    if (eh_fails) fprintf(g_log, "eh-cave: %d tentativa(s) ate a area ficar pronta\n", eh_fails);
    if (!ehb || eh_make_exec(pid, ehb, g_log)) { fprintf(g_log, "area de codigo no .eh_frame indisponivel: nada aplicado\n");
      notify_fail("LPZ：60 FPS 补帧未能启动，请重启游戏重试"); return -9; }
    g_cave_va = ehb + EH_CAVE3_OFF; }
  _Static_assert(sizeof CAVE_CODE <= EH_CAVE3_MAX, "rotina do 3o buffer grande demais");
  const uint64_t POOL_NEW = POOL_STOCK - POOL_CUT;
  for (int i = 0; i < 10; i++) {
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_STOCK) { fprintf(g_log, "pool: local %d diferente (%#lx)\n", i, v); return -7; }
  }
  int rc = 0;
  for (int i = 0; i < 10 && !rc; i++) {
    rc = write_code(pid, BASE + POOL_RVAS[i], &POOL_NEW, 8);
    uint64_t v = 0; kernel_proc_copyout(pid, BASE + POOL_RVAS[i], &v, 8);
    if (v != POOL_NEW) rc = -1;
  }
  fprintf(g_log, "pool principal: %lu -> %lu MB rc=%d (heap de render original, %u MB)\n",
          POOL_STOCK >> 20, POOL_NEW >> 20, rc, HEAP_PAGES_STOCK / 16);
  if (rc != 0) return -3;
  /* rotina do 3o buffer + troca da chamada do registro */
  uint8_t h[5]; kernel_proc_copyout(pid, CAVE_HOOK, h, 5);
  if (memcmp(h, CAVE_ORIG, 5)) { fprintf(g_log, "chamada do registro diferente: %02x%02x%02x%02x%02x\n", h[0], h[1], h[2], h[3], h[4]); return -5; }
  static const uint8_t zero[0x68];   /* (0037) ate +0x5f: entrada da 2a saida guardada pela rotina; (0039) +0x60 tipo da memoria */
  kernel_proc_copyin(pid, zero, CAVE_STATE, sizeof zero);
  /* (0036) bit 0: 3o buffer tambem em HDR. Sempre ligado: a opcao saiu do menu, mas um hdr_mode=0 gravado por versao antiga
   * deixava o LPZ de fora em HDR sem o jogador conseguir mudar (fw 12.40, menu nunca abria) */
  uint32_t opts = 1u;
  kernel_proc_copyin(pid, &opts, CAVE_STATE + 0x24, 4);
  fprintf(g_log, "HDR: 3o buffer tambem em HDR (sempre; hdr_mode do config ignorado)\n");
  /* (0038) a rotina primeiro (conferida byte a byte, a area continua executavel); o gancho so se ela ficou certa */
  int32_t crel = (int32_t)(g_cave_va - (CAVE_HOOK + 5));
  uint8_t call[5] = {0xe8}; memcpy(call + 1, &crel, 4);
  int r1 = eh_write(pid, g_cave_va, CAVE_CODE, sizeof CAVE_CODE);
  int r2 = r1 ? -1 : write_code(pid, CAVE_HOOK, call, 5);
  uint8_t c2[5]; kernel_proc_copyout(pid, CAVE_HOOK, c2, 5);
  int ok = !r1 && !memcmp(c2, call, 5);
  fprintf(g_log, "3o buffer: rotina %#llx rc=%d gancho rc=%d confere=%d\n", (unsigned long long)g_cave_va, r1, r2, ok);
  { int so = read_cfg("saida", -1);   /* (06/12) -1 (ou sem a chave) = Auto: a resolucao que o PS5 manda para a TV */
    if (ok && so == -1) { int src = 0, tv = tv_res_detect(&src); so = tv_res_to_saida(tv);
      fprintf(g_log, "saida Auto: TV em %dp (%s) -> %s\n", tv, src == 1 ? "log do sistema" : src == 2 ? "guardado" : "nao achado", so ? (so == 1440 ? "1440p" : "1080p") : "4K"); }
    if (ok && (so == 1440 || so == 1080)) g_saida = apply_saida(pid, so); }   /* (1440p) no mesmo congelamento: antes do ApplySettings */
  return ok ? 1 : -6;
}
/* Correcoes do jogo trazidas do FPS Unlocker (leomars32012-cyber) (PPSA38500 01.002.001), so as correcoes:
 *  close_fix   - CE-108255-1 ao fechar o jogo: pula a checagem sincrona SAVEDATAA00/SPACECHECK00.dat
 *  weather_fix - devolve a variacao de clima
 * Cada trecho so e escrito se estiver com os bytes originais; se ja estiver corrigido (pelo desbloqueador),
 * fica como esta. Grupo com bytes desconhecidos ou misturados: nao mexe. */
struct fix_site { uint32_t rva; uint8_t len; uint8_t orig[20], patch[20]; };
static const struct fix_site CLOSE_FIX[] = {
  {0x65742c0u, 7, {0x48,0x8d,0x9d,0x54,0xfe,0xff,0xff}, {0x31,0xdb,0xe9,0x49,0x04,0x00,0x00}},   /* lea rbx,[rbp-0x1ac] -> xor ebx,ebx; jmp */
};
static const struct fix_site WEATHER_FIX[] = {
  {0x14e749fu, 4, {0x41,0x8b,0x0c,0x90}, {0x89,0xd1,0x66,0x90}},
  {0x14e744du, 3, {0x8d,0x42,0xff}, {0x8d,0x42,0x72}},
  {0x14e7445u, 4, {0x41,0x8b,0x04,0x90}, {0x89,0xd0,0x66,0x90}},
  {0x14e7439u, 5, {0x4c,0x8b,0x44,0xfe,0x08}, {0x0f,0x1f,0x44,0x00,0x00}},
  {0x14e7435u, 4, {0x41,0x89,0x57,0x08}, {0x0f,0x1f,0x40,0x00}},
  {0x14e742cu, 6, {0x44,0x0f,0xb7,0x4c,0xfe,0x10}, {0x41,0xb9,0xb5,0x00,0x00,0x00}},
  {0x14e7421u, 9, {0x48,0x8b,0x74,0xd6,0x08,0x48,0x8d,0x3c,0xbf}, {0x6b,0xc0,0x43,0x66,0x0f,0x1f,0x44,0x00,0x00}},
};
#ifdef LPZ_SKIP_INTRO
/* (0028, so na build de teste: -DLPZ_SKIP_INTRO) pula o video do logo da Rockstar na abertura. "Skip intro logos" do
 * VI-Patch (ZiZc3, github.com/ZiZc3/VI-Patch), mesmos bytes. Originais conferidos no eboot 01.002.001: 9 bytes livres
 * (int3) e o jmp que a rotina passa a usar; se outro patch ja aplicou, fica como esta. */
static const struct fix_site INTRO_FIX[] = {
  {0x4477f43u, 9, {0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc}, {0xc7,0x47,0x08,0x01,0x00,0x00,0x00,0xeb,0x0f}},
  {0x4477f50u, 16, {0xe9,0x4b,0xe8,0xff,0xff,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc},
                   {0x81,0x7f,0x04,0xa4,0x5f,0x0e,0x05,0x75,0x02,0xeb,0xe8,0xe9,0x40,0xe8,0xff,0xff}},
};
#endif
/* graficos para a frame gen (enderecos do jogo 01.002.001; so aplica se o original bater):
 *   motion blur desligado (o borrao estraga o quadro gerado), sombras e volumetricos mais leves (folga de GPU
 *   para a frame gen manter os 30 FPS do jogo). Achados publicados pelo FPS Unlocker (leomars32012-cyber). */
static const struct fix_site MB_FIX[] = {
  {0x4067792u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur: mov al,[rax+0x528] -> xor al,al */
  {0x64bbf36u, 6, {0x8a,0x80,0x28,0x05,0x00,0x00}, {0x30,0xc0,0x90,0x90,0x90,0x90}},   /* motion blur (2o) */
};
/* vignette (bordas escurecidas ao dirigir/mirar): os 2 pontos achados pelo FPS Unlocker (leomars32012-cyber). Em HDR o escurecido fica
 * bem mais evidente. "no_vignette=0" no config do LPZ deixa como o jogo vem. */
static const struct fix_site VIG_FIX[] = {
  {0x00a722afu, 6, {0x0f,0x85,0xa3,0x00,0x00,0x00}, {0xe9,0xa4,0x00,0x00,0x00,0x90}},
  {0x00a724cdu, 6, {0x0f,0x85,0x30,0x01,0x00,0x00}, {0xe9,0x31,0x01,0x00,0x00,0x90}},
};
/* modo Performance (padrao; menu: Graphics): sombras e volumetricos mais leves. Native: como o jogo vem */
static const struct fix_site GFX_FIX[] = {
  {0x3f74417u, 6, {0x8b,0x83,0x64,0x0c,0x00,0x00}, {0xb8,0x01,0x00,0x00,0x00,0x90}},   /* sombras: mapa tier 1 (1280) */
  {0x3f741b9u, 6, {0x8b,0x83,0xa8,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetricos (raymarch) tier 0 */
  {0x3f741c5u, 6, {0x8b,0x83,0xa4,0x0d,0x00,0x00}, {0x31,0xc0,0x90,0x90,0x90,0x90}},   /* volumetricos (luz) tier 0 */
};
/* resolucao interna: TAA2U::Update() vira "escala fixa" (18 bytes): mov eax,<escala>; mov [rdi+0x90],eax;
 * mov [rdi+0x94],eax; ret. A frame gen foi feita para 60% (2304x1296 numa saida 4K). */
static struct fix_site g_res_fix = {0x62eadc0u, 18,
  {0xc4,0xe2,0x79,0x18,0x05,0x23,0x0c,0x99,0x03,0xc5,0xf8,0x13,0x87,0x90,0x00,0x00,0x00,0xc3}, {0}};
static int read_res_pct(void) {   /* "res_pct=" no config do LPZ (menu: Render resolution); padrao 60 */
  int v = 60; FILE *c = fopen("/data/lpz/config.txt", "r");
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "res_pct=", 8)) v = atoi(l + 8); fclose(c); }
  return v >= 50 && v <= 60 ? v : 60;   /* (v1.2.1) acima de 60% o jogo crasha na abertura: valor antigo (65/67%) vira 60 */
}
static int read_native_gfx(void) {   /* (30/11) padrao: graficos como o jogo vem (muita gente ja usa outros patches).
   * "gfx_leve=1" no config do LPZ liga sombras e volumetricos mais leves. (A chave antiga graficos_nativos e ignorada.) */
  int v = 1; FILE *c = fopen("/data/lpz/config.txt", "r");   /* padrao: ligado (folga de GPU para a frame gen); o menu desliga */
  if (c) { char l[128]; while (fgets(l, sizeof l, c)) if (!strncmp(l, "gfx_leve=", 9)) v = atoi(l + 9); fclose(c); }
  return v == 0;
}
static void build_res_fix(int pct) {
  float f = pct / 100.0f; uint32_t b; memcpy(&b, &f, 4);
  static const uint8_t tail[13] = {0x89,0x87,0x90,0x00,0x00,0x00, 0x89,0x87,0x94,0x00,0x00,0x00, 0xc3};
  g_res_fix.patch[0] = 0xb8; memcpy(g_res_fix.patch + 1, &b, 4); memcpy(g_res_fix.patch + 5, tail, 13);
}
static void apply_fix_group(pid_t pid, const struct fix_site *s, int n, const char *name) {
  int orig = 1, done = 1; uint8_t cur[sizeof s->orig];   /* mesmo tamanho dos bytes guardados (antes 10: o de 18 estourava) */
  for (int i = 0; i < n; i++) {
    if (s[i].len > sizeof cur) { fprintf(g_log, "%s: tamanho invalido\n", name); return; }
    if (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len)) { fprintf(g_log, "%s: leitura falhou\n", name); return; }
    if (memcmp(cur, s[i].orig, s[i].len)) orig = 0;
    if (memcmp(cur, s[i].patch, s[i].len)) done = 0;
  }
  if (done) { fprintf(g_log, "%s: ja estava aplicada\n", name); return; }
  if (!orig) { fprintf(g_log, "%s: bytes diferentes do esperado, nao aplicada\n", name); return; }
  int rc = 0;
  for (int i = 0; i < n && !rc; i++) {
    rc = write_code(pid, BASE + s[i].rva, s[i].patch, s[i].len);
    if (!rc && (kernel_proc_copyout(pid, BASE + s[i].rva, cur, s[i].len) || memcmp(cur, s[i].patch, s[i].len))) rc = -1;
  }
  fprintf(g_log, "%s: aplicada rc=%d\n", name, rc);
}
static void notify_fail(const char *msg) { FILE *w = fopen("/data/lpz/boot3_avisou", "w"); if (w) fclose(w); notify(msg); }
int main(void) {
  mkdir("/data/lpz", 0777);
  g_log = fopen("/data/lpz/LPZ_LOG.txt", "a"); if (!g_log) return 1;   /* (0036) um log so */
  setvbuf(g_log, NULL, _IONBF, 0);
  fprintf(g_log, "----- boot3 (correcoes na abertura do jogo) -----\n");
  fprintf(g_log, "lpz framegen boot3: esperando o jogo abrir\n");
  /* (0058) disparado pelo launcher (marca boot3_quieto) com o jogo ja abrindo (reabriu rapido): tenta pegar assim mesmo; a
   * conferencia do heap ("tarde demais") impede mexer num jogo ja carregado */
  if (find_game() > 0 && access("/data/lpz/boot3_quieto", F_OK)) { fprintf(g_log, "o jogo ja esta aberto: feche e rode de novo\n"); fclose(g_log); notify("LPZ：请先关闭游戏，再加载 LPZ"); return 1; }
  if (find_game() > 0) fprintf(g_log, "(0058) o jogo ja esta abrindo: tentando pegar a abertura\n");
#ifndef WAIT_FOREVER
  /* (0035) disparado de novo pelo launcher depois de o jogo fechar (ou dos 10 min): espera calado */
  if (access("/data/lpz/boot3_quieto", F_OK)) notify("LPZ：已就绪，请启动游戏");
  else { remove("/data/lpz/boot3_quieto"); fprintf(g_log, "(de novo, sem notificacao)\n"); }
#endif
  long start = ms_now(); pid_t pid = -1;
#ifdef WAIT_FOREVER
  for (;;) { pid = find_game(); if (pid > 0) break; usleep(2000); }   /* modo automatico: espera o jogo para sempre */
#else
  while (ms_now() - start < 600000) { pid = find_game(); if (pid > 0) break; usleep(1000); }
#endif
  if (pid <= 0) { fprintf(g_log, "o jogo nao abriu em 10 min (o launcher dispara de novo)\n"); fclose(g_log); return 1; }   /* (0003) sem aviso: nao e erro */
  fprintf(g_log, "pid=%d achado em %ld ms\n", pid, ms_now() - start);
  int r = 0, tries = 0;
  for (; tries < 5000; tries++) {                       /* ate ~5 s de tentativas */
    if (game_leaving(pid)) { r = 0; break; }          /* (0008) o jogo fechou no meio */
    int frozen = !kill(pid, SIGSTOP);
    r = try_patch(pid);
    if (frozen) kill(pid, SIGCONT);
    if (r != 0) break;
    usleep(1000);
  }
  fprintf(g_log, "resultado=%d tentativas=%d\n", r, tries);
  if (r != 0 && !game_leaving(pid)) { int frozen = !kill(pid, SIGSTOP);         /* correcoes do jogo (do desbloqueador) */
    apply_fix_group(pid, CLOSE_FIX, 1, "close_fix (fechar o jogo)");
#ifdef LPZ_SKIP_INTRO
    apply_fix_group(pid, INTRO_FIX, 2, "pular a intro (build de teste)");
#endif
    if (vi_on("Weather fix") || vi_on("Weather fix Classic")) fprintf(g_log, "weather_fix: o VI-Patch cuida (vipatch.txt): LPZ nao aplica\n");   /* (0038) */
    else if (read_weather_fix()) apply_fix_group(pid, WEATHER_FIX, 7, "weather_fix (clima)");
    else fprintf(g_log, "weather_fix: desligada (weather_fix=0 no config)\n");
    apply_fix_group(pid, MB_FIX, 2, "motion blur");
    if (vi_on("No Vignette")) fprintf(g_log, "vignette: o VI-Patch cuida (No Vignette): LPZ nao aplica\n");   /* (0038) */
    else if (read_no_vignette()) apply_fix_group(pid, VIG_FIX, 2, "vignette (bordas escuras)");
    else fprintf(g_log, "vignette: como o jogo vem (no_vignette=0)\n");
    if (read_native_gfx()) fprintf(g_log, "graficos: como o jogo vem (gfx_leve=1 no config liga sombras e volumetricos leves)\n");
    else apply_fix_group(pid, GFX_FIX, 3, "graficos (sombras, volumetricos)");
    int pct = read_res_pct();
    if (g_saida == 1080) {   /* (1080p, sempre nativo e so em SDR) % de 1920x1080: o mesmo tamanho de render do 4K seria Render
                              * resolution x 2 (60% = 2304x1296 > 1080p), entao fica 100% (1920x1080) salvo res_1080 */
      /* (06/12) a escala do TAA2U vale sobre o tamanho dos buffers de tela do jogo (a funcao de tamanho maximo, 0x62eade0, multiplica por ele). Medido no console: SDR nativo 1080p, 50% = alvos de 960x540 (buffers 1920x1080); HDR, onde os buffers sao sempre 4K, 90% = 3456x1944 (o HDR estourava o pool de memoria de video). Por isso o HDR nao usa o nativo (ver apply_saida); no nativo (so SDR) a conta e sobre a saida. */
      int p = read_cfg("res_1080", -1); if (p < 50 || p > 100) { p = pct * 2; if (p > 100) p = 100; }
      fprintf(g_log, "resolucao interna (1080p nativo): %d%% = %dx%d\n", p, 1920 * p / 100, 1080 * p / 100);
      build_res_fix(p); apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)");
    } else if (g_saida == 1440) {   /* (1440p) a escala da cena tambem passa pelo apply_fix_group (bytes conferidos, VI-Patch respeitado) */
      int p;
      if (g_nativo) {   /* nativo: res_1440 = % da saida 2560x1440 (50..100); sem ela, o mesmo tamanho de render do 4K:
                         * Render resolution x 1.5 (60% = 2304x1296; thegl0w p29: 1.0 + frame gen deixava o jogo em 36.7 ms) */
        p = read_cfg("res_1440", -1); if (p < 50 || p > 100) { p = pct * 3 / 2; if (p > 100) p = 100; }   /* % da saida (ver o 1080p) */
        fprintf(g_log, "resolucao interna (1440p nativo): %d%% = %dx%d\n", p, 2560 * p / 100, 1440 * p / 100);
      } else {          /* (06/12) so a swapchain 1440p (HDR ou nativo=0): a tela final do jogo e 4K e o mihawk usa os pipes de 4K,
                         * que pedem a cena de 2304x1296 no maximo. Fica a Render resolution do 4K (res_1440 abaixo de 2/3 vale) */
        p = read_cfg("res_1440", -1);
        if (p < 50 || p >= 67) p = pct;
        fprintf(g_log, "resolucao interna (saida 1440p, tela 4K): %d%% do 4K = %dx%d\n", p, 3840 * p / 100, 2160 * p / 100);
      }
      if (p) { build_res_fix(p); apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)"); }
    } else {
    /* (0046) "1080p" no VI-Patch: antes o LPZ deixava a resolucao com ele, mas o jogo seguia em 2560x1440 (o padrao, 1440p)
     * e a frame gen recusava ("texturas fora do previsto"; PS5 comum, fw 11.00). O LPZ tem prioridade (usuario, 03/12): aplica
     * a resolucao dele (60% padrao) mesmo com o 1080p ligado; se o VI-Patch ja tiver mexido no mesmo ponto, apply_fix_group
     * ve os bytes diferentes e nao escreve (fica no log). */
    if (vi_on("1080p")) fprintf(g_log, "resolucao interna: %d%% (VI-Patch com 1080p ligado: o LPZ tem prioridade)\n", pct);
    else fprintf(g_log, "resolucao interna: %d%%\n", pct);
    build_res_fix(pct);
    apply_fix_group(pid, &g_res_fix, 1, "resolucao interna (TAA2U)");
    }
    if (frozen) kill(pid, SIGCONT); }
  fclose(g_log);
  if (r == 1 && g_saida == 1080) notify("LPZ：已检测到游戏（1080p 输出），加载完成后将自动开启 60 FPS");
  else if (r == 1 && g_saida == 1440) notify(g_nativo ? "LPZ：已检测到游戏（原生 1440p），加载完成后将自动开启 60 FPS"
                                                 : "LPZ：已检测到游戏（1440p 输出），加载完成后将自动开启 60 FPS");
  else if (r == 1) notify("LPZ：已检测到游戏，加载完成后将自动开启 60 FPS");   /* (0042) */
  else if (r == -2) notify_fail("LPZ：重开游戏过快导致 60 FPS 未能挂载，请关闭游戏等待 2 秒后重开");   /* (0059) */
  else if (r != 0 && r != -8 && r != -9) notify_fail("LPZ：60 FPS 补帧未能启动，请重启游戏重试");   /* -8/-9 ja avisaram; 0 = o jogo fechou */
  return r == 1 ? 0 : 1;
}
