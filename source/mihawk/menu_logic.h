/* Menoli - menu de configuracao da frame gen (logica no injetor; desenho no menu.comp).
 * O injetor le o controle (gancho no scePadReadState do jogo), cuida das combinacoes de 3 botoes,
 * monta o texto do menu em mh_state.ui e grava as escolhas em /data/lpz/config.txt.
 * Incluido em main.c (usa kernel_proc_copyin/out, MH_STATE_ADDR e a struct mh_state). */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* botoes do scePadReadState */
#define BT_UP 0x10u
#define BT_RIGHT 0x20u
#define BT_DOWN 0x40u
#define BT_LEFT 0x80u
#define BT_L1 0x400u
#define BT_R1 0x800u
#define BT_TRI 0x1000u
#define BT_CIRCLE 0x2000u
#define BT_CROSS 0x4000u
#define BT_SQUARE 0x8000u
#define BT_OPTIONS 0x8u
#define BT_L3 0x2u
#define BT_R3 0x4u
#define BT_TOUCH 0x100000u

struct combo { uint32_t mask; const char *name; };
static const struct combo COMBOS[] = {
  {BT_L1 | BT_R1 | BT_RIGHT, "L1+R1+右"},
  {BT_L1 | BT_R1 | BT_LEFT, "L1+R1+左"},
  {BT_L1 | BT_R1 | BT_UP, "L1+R1+上"},
  {BT_L1 | BT_R1 | BT_DOWN, "L1+R1+下"},
  {BT_L1 | BT_R1 | BT_SQUARE, "L1+R1+方块"},
  {BT_L1 | BT_R1 | BT_TOUCH, "L1+R1+触摸板"},
  {BT_L1 | BT_R1 | BT_OPTIONS, "L1+R1+Options"},
  {BT_L3 | BT_R3 | BT_RIGHT, "L3+R3+右"},   /* (v1.2.1) sem L1+R1: nao briga com atalhos de cheats que usam L1+R1 */
  {BT_L3 | BT_R3 | BT_LEFT, "L3+R3+左"},
};
#define NCOMBOS ((int)(sizeof COMBOS / sizeof COMBOS[0]))

static const char *SHARP_NAME[] = {"关闭", "1 (柔和)", "2", "3", "4 (默认)", "5", "6 (锐利)"};
static const float SHARP_VAL[] = {-1.0f, 2.0f, 1.5f, 1.1f, 0.7f, 0.45f, 0.2f};   /* RCAS: escala = 2^-valor */
#define NSHARP 7
static const int RES_VAL[] = {50, 55, 60, 65, 67};
#define NRES 5

struct settings {
  int fg, modo, res, sharp, fila, fps, c_menu, c_fg, fluxo, preset, gfx, fx, blur;   /* fx: chaves do Guard (1 legenda, 2 borda, 4 textos, 16 zona do carro sem conferencia, 32 sem conferencia geral) */   /* res, sharp, c_menu, c_fg, fluxo: indices; gfx: 0 Performance, 1 Native */
};
static struct settings g_set = {1, 7, 2, 4, 2, 0, 0, 1, 0, 1, 0, 49, 0};   /* (30/11) padrao: MihawkGen, preset Performance (gerador + personagem + legenda), fila 2, sem FPS na tela */
static const int FLUXO_PCT[] = {50, 65, 75};
static const char *const MODO_CFG[] = {"mihawk", "lossless", "qualidade", "vetores", "captura", "hibrido", "guard", "mihawkguard"};
static const char *const MODO_NAME[] = {"MihawkGen (无防护)", "Lossless", "Lossless 画质", "游戏运动矢量", "画面捕获 (测试)", "Lossless + 矢量", "Lossless + 防护", "MihawkGen + 防护"};
/* ordem no menu (Qualidade e Captura so pelo config) */
static const int MODO_CICLO[] = {6, 7, 1, 0};
#define NCICLO 4
#define NMODO 4   /* o 5o (captura) so pelo config */
#define NFLUXO 3
/* PRESETS: o que a maioria precisa escolher. Mudar algo nas avancadas vira "Personalizado". */
struct preset { const char *name, *d1, *d2; int fx, blur; };
/* O preset so escolhe as correcoes de imagem (chaves do Guard, fx) e o motion blur; o gerador e escolhido a parte. */
static const struct preset PRESETS[] = {
  {"均衡",    "最佳画质：启用全部画面修复。",        "负载略高，需要 SDR 显示。",          23, 0},   /* (06/12) sem motion blur */
  {"性能",    "最轻负载：角色与字幕防闪烁修复。",       "推荐大多数玩家使用。",               49, 0},
  {"自定义",  "在“更多设置”中自由组合：",              "画面修复与锐化强度。",               -1, 0},   /* (0026) */
};
#define NPRESET 3
#define PRESET_CUSTOM 2
#define PRESET_PADRAO 1   /* Performance */
#ifdef NO_LSFG
static int g_has_lsfg = 0;   /* versao de distribuicao: Lossless so com o pacote do jogador (/data/lpz/lossless.pack) */
#else
static int g_has_lsfg = 1;   /* Lossless disponivel (shaders do Lossless.dll do jogador) */
#endif
static void preset_apply(int i) { if (i != PRESET_CUSTOM) { g_set.fx = PRESETS[i].fx; g_set.blur = PRESETS[i].blur; } g_set.preset = i; }
/* O Lossless pode ser escolhido? Hoje: a build traz os shaders do Lossless. (E aqui que entra a conferencia do
 * Lossless.dll do proprio jogador quando o carregamento pelo DLL existir.) */
static char g_pack_msg[96] = "built in";   /* resultado da carga do pacote (vai para o log) */
static int lossless_ready(void) { return g_has_lsfg; }
static int preset_guess(void) {   /* config antigo, sem preset: acha o que bate */
  for (int i = 0; i < PRESET_CUSTOM; i++) if (PRESETS[i].fx == g_set.fx) return i;
  return PRESET_CUSTOM;
}
static int g_res_boot = 2, g_gfx_boot;                             /* resolucao com que o jogo abriu */
static int g_vg_stage = 2;   /* vetores do jogo: 1 = so medir/projetar/preencher (gerado = copia do atual), 2 = completo */
static int g_vg_hold = 0;    /* vetores do jogo: frame gen segurada ate achar as texturas definitivas */
static int g_ib = 0;  /* desligado: no PS5 o INDIRECT_BUFFER vindo da lista do jogo travou a abertura */                                   /* lista por INDIRECT_BUFFER (lista_ib=0 desliga) */
static int g_hdr_opt = 1, g_hdr_boot = 1;   /* "hdr=1": frame gen tambem com o jogo em HDR (experimental; o boot3 le ao abrir o jogo) */
static int g_vig_boot = 1;   /* o que valia quando o jogo abriu (o boot3 aplica na abertura) */
static int g_hdr_guard = 1, g_no_vig = 1, g_weather = 1, g_weather_boot = 1, g_network = 1;   /* (0012) g_network: 0 = sem pagina e sem report */   /* (0004) g_weather: correcao de clima embutida */
static int g_hdr_guard_dummy_0004;   /* em HDR fica o gerador puro (30/11: a textura de vetores do jogo chega com LIXO em HDR; "hdr_guard=1" so para teste); "no_vignette=0": vignette do jogo (o boot3 le) */
static int g_hdr_now = 0;                   /* o jogo esta em HDR nesta sessao (o injetor preenche) */
/* (0041) em HDR o jogo entrega os mesmos vetores/profundidade do SDR (2304x1296, achados depois da 2a busca); a "textura com lixo"
 * de 30/11 era a 2304x1312 da abertura. Presets, Image fixes e motion blur valem em HDR como em SDR. /data/lpz/hdr_sem_vetores
 * (lido ao vivo) volta ao modo antigo: so Performance, Guard sem vetores, sem blur */
static int g_hdr_novec = 0;
#define HDR_LIM (g_hdr_now && g_hdr_novec)
static int g_modo_saved = 0, g_fluxo_saved = 0;        /* modo/fluxo gravados: so depois de 10 s rodando sem problema */
/* (1440p nativo, do thegl0w) o boot3 le estas chaves na abertura do jogo; o injetor so as mantem no arquivo, segue a escala
 * e mostra o item "Native 1440p" (desligado por padrao). saida=1440 liga a swapchain 2560x1440; nativo (padrao 1 com
 * saida=1440) tambem troca a tabela de modos de video (o jogo ve uma tela 1440p); res_1440: escala da cena em 1440p
 * (nativo: % de 2560x1440, 50..100; sem nativo: % do 4K, 50..66). -1 = nao estava no arquivo */
static int g_tv_res;   /* (06/12) Auto: a resolucao da TV que o boot3 achou (/data/lpz/tv_res.txt), so para mostrar */
static int g_saida = -1, g_saida_boot = -1, g_nativo = -1, g_res1440 = -1, g_res1080 = -1, g_saida_cb = -1, g_ui1440 = -1;   /* (1080p) saida=1080, res_1080 */
static int g_out_res;   /* (1440p/1080p) 1440 ou 1080: saida menor que 4K nesta sessao (0 = 4K). Antes g_out1440: (1440p) saida 2560x1440 nesta sessao: o motion blur fica desligado (rastros e chuviscos no carro, captura 06/12) */
static int g_native;       /* o injetor achou o 1440p nativo ligado nesta sessao (tabela de modos em 2560x1440) */
static int g_rb_hold;      /* 1440p: tabelas/listas sendo refeitas ou refazer falhou: frame gen em pausa ate um completo */
/* (06/12) a escala do TAA2U vale sobre o tamanho dos buffers de tela do jogo (a funcao de tamanho maximo, 0x62eade0, multiplica por ele). Medido no console: SDR nativo 1080p, 50% = alvos de 960x540 (buffers 1920x1080); HDR, onde os buffers sao sempre 4K, 90% = 3456x1944 (o HDR estourava o pool de memoria de video). Por isso o HDR nao usa o nativo (ver apply_saida); no nativo (so SDR) a conta e sobre a saida. */
static int res_native_of(int pct) { int p = pct * 3 / 2; return p > 100 ? 100 : p; }   /* o mesmo tamanho de render de pct% do 4K */
/* escala que o boot3 usou: nativo = res_1440 do config, senao a Render resolution da abertura x 1.5; sem nativo = 67 (2/3 do jogo) */
__attribute__((unused)) static int res1440n_pct(void) { return g_res1440 >= 50 && g_res1440 <= 100 ? g_res1440 : res_native_of(RES_VAL[g_res_boot]); }
/* (1080p) a mesma conta do boot3: res_1080 do config (50..100), senao Render resolution x 2 ate 100% (1920x1080) */
__attribute__((unused)) static int res1080n_pct(void) { int p = RES_VAL[g_res_boot] * 2; return g_res1080 >= 50 && g_res1080 <= 100 ? g_res1080 : p > 100 ? 100 : p; }
/* (06/12, usuario) motion blur so com o Lossless em 4K: com o MihawkGen e nas saidas 1440p/1080p a mistura do blur deixava
 * rastros e chuviscos (o vg_blur le vizinhos da imagem que ele mesmo escreve). NULL = disponivel; senao o texto do valor */
static const char *blur_off_why(void) {
  if (g_out_res == 1080) return "Off (1080p)";
  if (g_out_res) return "Off (1440p)";
  if (g_set.modo == 0 || g_set.modo == 7) return "Off (MihawkGen)";
  return 0;
}
__attribute__((unused)) static int res1440_pct(void) { return g_res1440 >= 50 && g_res1440 < 67 ? g_res1440 : 67; }

#define CFG_PATH "/data/lpz/config.txt"

static int cfg_int(const char *l, const char *key, int *out) {
  size_t n = strlen(key);
  if (strncmp(l, key, n) || l[n] != '=') return 0;
  *out = atoi(l + n + 1); return 1;
}
static void settings_load(void) {
  { FILE *t = fopen("/data/lpz/tv_res.txt", "r"); if (t) { if (fscanf(t, "%d", &g_tv_res) != 1) g_tv_res = 0; fclose(t); } }   /* (06/12) Auto */
  FILE *c = fopen(CFG_PATH, "r"); int have_preset = 0, have_blur = 0;
  if (c) {
    char l[128]; int v;
    while (fgets(l, sizeof l, c)) {
      if (cfg_int(l, "frame_gen", &v)) g_set.fg = v != 0;
      if (!strncmp(l, "modo=", 5)) g_set.modo = !strncmp(l + 5, "mihawkguard", 11) ? 7 : !strncmp(l + 5, "guard", 5) ? 6 : !strncmp(l + 5, "hibrido", 7) ? 5 : !strncmp(l + 5, "captura", 7) ? 4 : !strncmp(l + 5, "vetores", 7) ? 3 : !strncmp(l + 5, "qualidade", 9) ? 2 : !strncmp(l + 5, "lossless", 8) ? 1 : 0;
      if (cfg_int(l, "fluxo", &v) && v >= 0 && v < NFLUXO) g_set.fluxo = v;
      if (cfg_int(l, "res_pct", &v)) { if (v > 60) v = 60;   /* (v1.2.1) 65/67% da v1.1 crashavam o jogo */ int best = 0; for (int i = 0; i < NRES; i++) if (abs(RES_VAL[i] - v) < abs(RES_VAL[best] - v)) best = i; g_set.res = best; }
      if (cfg_int(l, "lista_ib", &v)) g_ib = v != 0;
      if (cfg_int(l, "hdr_mode", &v)) g_hdr_opt = 1;   /* (0036) sempre experimental: hdr_mode=0 antigo ignorado (e regravado 1) */
      if (cfg_int(l, "hdr_guard", &v)) g_hdr_guard = v != 0;
      if (cfg_int(l, "no_vignette", &v)) g_no_vig = v != 0;
      if (cfg_int(l, "network", &v)) g_network = v != 0;   /* (0012, ideia da danidomi) */
      if (cfg_int(l, "weather_fix", &v)) g_weather = v != 0;   /* (0004, danidomi) 0 = correcao de clima embutida desligada */
      if (cfg_int(l, "gfx_leve", &v)) g_set.gfx = v == 0;   /* gfx: 1 = como o jogo vem (padrao), 0 = sombras/volumetricos leves */
      if (cfg_int(l, "vg_etapa", &v)) g_vg_stage = v;
      if (cfg_int(l, "nitidez", &v) && v >= 0 && v < NSHARP) g_set.sharp = v;
      if (cfg_int(l, "fila_max", &v)) g_set.fila = v >= 3 ? 3 : v > 0 ? 2 : 0;
      if (cfg_int(l, "fps_na_tela", &v)) g_set.fps = v != 0;
      if (cfg_int(l, "atalho_menu", &v) && v >= 0 && v < NCOMBOS) g_set.c_menu = v;
      if (cfg_int(l, "atalho_fg", &v) && v >= 0 && v < NCOMBOS) g_set.c_fg = v;
      if (cfg_int(l, "guard_fx", &v) && v >= 0 && v < 64) g_set.fx = v;
      if (cfg_int(l, "motion_blur", &v) && v >= 0 && v < 4) { g_set.blur = v; have_blur = 1; }
      if (cfg_int(l, "preset_v3", &v) && v >= 0 && v < NPRESET) { g_set.preset = v; have_preset = 1; }   /* (a chave antiga "preset" tinha outra numeracao: ignorada) */
      if (cfg_int(l, "saida", &v)) g_saida = v == 1440 || v == 1080 || v == -1 ? v : 0;   /* (1440p/1080p) -1 = Auto (o padrao, sem a chave) */
      if (cfg_int(l, "res_1080", &v)) g_res1080 = v;
      if (cfg_int(l, "nativo", &v)) g_nativo = v != 0;
      if (cfg_int(l, "res_1440", &v)) g_res1440 = v;
      if (cfg_int(l, "saida_cb", &v)) g_saida_cb = v != 0;
      if (cfg_int(l, "ui_1440", &v)) g_ui1440 = v != 0;
    }
    fclose(c);
  }
  if (g_set.modo == 0) g_set.modo = 7;   /* (v1.2.1) "MihawkGen sem Guard" nao e mais oferecido: quem ficou preso nele (protecao da v1.2) volta ao padrao */
  if (!g_has_lsfg && g_set.modo != 0 && g_set.modo != 7) g_set.modo = 7;   /* sem Lossless: MihawkGen + Guard */
#ifdef NO_LSFG
  if (g_set.modo != 0 && g_set.modo != 7 && !(g_set.modo == 6 && g_has_lsfg)) g_set.modo = 7;
#endif
  if (!have_preset) g_set.preset = preset_guess();
  if (g_set.preset != PRESET_CUSTOM) { int bl = g_set.blur, hb = have_blur; preset_apply(g_set.preset); if (hb) g_set.blur = bl; }
  g_weather_boot = g_weather; g_vig_boot = g_no_vig; g_hdr_boot = g_hdr_opt; g_res_boot = g_set.res; g_gfx_boot = g_set.gfx; g_modo_saved = g_set.modo; g_fluxo_saved = g_set.fluxo; g_saida_boot = g_saida;
  if (g_set.c_fg == g_set.c_menu) g_set.c_fg = (g_set.c_menu + 1) % NCOMBOS;
}
static void settings_save(void) {
  /* (0061) crash do console logo depois de fechar o menu deixou o config.txt cheio de zeros (gravado mas nao no disco):
   * grava num .tmp, forca para o disco e so entao troca (rename e atomico) */
  FILE *c = fopen(CFG_PATH ".tmp", "w");
  if (c) {
    fprintf(c, "frame_gen=%d\npreset_v3=%d\nguard_fx=%d\nmotion_blur=%d\nmodo=%s\nres_pct=%d\ngfx_leve=%d\nnitidez=%d\nfila_max=%d\nfps_na_tela=%d\natalho_menu=%d\natalho_fg=%d\nfluxo=%d\nlista_ib=%d\nvg_etapa=%d\nhdr_mode=%d\nhdr_guard=%d\nno_vignette=%d\nweather_fix=%d\nnetwork=%d\n",
            g_set.fg, g_set.preset, g_set.fx, g_set.blur, MODO_CFG[g_modo_saved], RES_VAL[g_set.res], !g_set.gfx, g_set.sharp, g_set.fila, g_set.fps, g_set.c_menu, g_set.c_fg, g_fluxo_saved, g_ib, g_vg_stage, g_hdr_opt, g_hdr_guard, g_no_vig, g_weather, g_network);
    /* (1440p) o arquivo e reescrito inteiro: as chaves do 1440p voltam como estavam (saida so se ligada) */
    fprintf(c, "saida=%d\n", g_saida);   /* (06/12) sempre: -1 Auto, 0 4K, 1440, 1080 */
    if (g_nativo >= 0) fprintf(c, "nativo=%d\n", g_nativo);
    if (g_res1440 >= 0) fprintf(c, "res_1440=%d\n", g_res1440);
    if (g_res1080 >= 0) fprintf(c, "res_1080=%d\n", g_res1080);
    if (g_saida_cb >= 0) fprintf(c, "saida_cb=%d\n", g_saida_cb);
    if (g_ui1440 >= 0) fprintf(c, "ui_1440=%d\n", g_ui1440);
    fflush(c); fsync(fileno(c)); fclose(c);
    rename(CFG_PATH ".tmp", CFG_PATH);
  }
}

/* ---- texto do menu (UTF-8 no codigo, Latin-1 na tela) */
static uint8_t g_ui[MH_UI_BYTES];
static void ui_line(int row, int style, const char *utf8) {
  uint8_t *t = g_ui + 64 + row * MH_UI_COLS; int c = 0;
  memset(t, ' ', MH_UI_COLS);
  for (const uint8_t *s = (const uint8_t *)utf8; *s && c < MH_UI_COLS; s++) {
    uint32_t ch = *s;
    if ((ch & 0xe0) == 0xc0 && s[1]) { ch = ((ch & 0x1f) << 6) | (s[1] & 0x3f); s++; }
    else if (ch >= 0x80) continue;
    t[c++] = ch < 256 ? (uint8_t)ch : '?';
  }
  g_ui[64 + MH_UI_ROWS * MH_UI_COLS + row] = (uint8_t)style;
}
/* item: rotulo a esquerda, valor a direita; o selecionado ganha setas < valor > */
static void ui_item(int row, int sel, const char *label, const char *value) {
  char l[128]; int n = snprintf(l, sizeof l, "   %s", label);
  int vis = 0; for (const char *p = l; *p; p++) if ((*p & 0xc0) != 0x80) vis++;
  int vv = 0; for (const char *p = value; *p; p++) if ((*p & 0xc0) != 0x80) vv++;
  int col = MH_UI_COLS - 3 - vv - (sel ? 4 : 2);
  while (vis < col && n < (int)sizeof l - 1) { l[n++] = ' '; vis++; }
  snprintf(l + n, sizeof l - n, sel ? "< %s >" : "  %s", value);
  ui_line(row, sel ? 2 : 0, l);
}
static void ui_action(int row, int sel, const char *label) {
  char l[96]; snprintf(l, sizeof l, "   %s", label); ui_line(row, sel ? 2 : 0, l);
}

/* duas paginas: 0 = principal, 1 = mais ajustes. Cada item tem 2 linhas de explicacao no rodape (linhas 12 e 13). */
enum { IT_FG, IT_GEN, IT_PRESET, IT_ADV, IT_CLOSE, NMAIN };   /* (0025) Report e (0026) Motion blur foram para More settings */
/* (0026) More settings: primeiro o que o Custom usa, depois o resto */
enum { AV_FIX, AV_BLUR, AV_SHARP, AV_RES, AV_NAT, AV_FILA, AV_FPS, AV_GFX, AV_VIG, AV_WEATHER, AV_HDR, AV_CMENU, AV_REPORT, AV_BACK, NADV };   /* (1440p) AV_NAT: Native 1440p */
static const char *gen_name(void) { return g_set.modo == 7 ? "MihawkGen" : g_set.modo == 6 ? "Lossless" : MODO_NAME[g_set.modo]; }
/* no menu: so 50% (com aviso de glitches) e 60% */
static const char *BLUR_NAME[] = {"关闭", "低", "中", "高"};
#define FX_PERF 49u   /* legenda + zona + sem conferencia geral */
#define FX_FULL 23u   /* (0026) Image fixes "Full" = as do Balanced */
#define FXWORD() (g_hdr_now && (g_hdr_novec || !g_hdr_guard) ? (g_hdr_guard ? (0x40000000u | FX_PERF) : 0x80000000u) : ((uint32_t)g_set.fx))   /* (06/12, usuario) motion blur removido: bits 8-9 sempre 0 */   /* HDR: so Performance, sem vetores, sem blur; hdr_guard=0: gerador puro */
static int g_menu_open, g_sel, g_page;
static char g_player_id[12] = "------";   /* ID fixo deste console (aparece no menu e vai no report) */
static int g_report_req;   /* "Report a problem" pedido no menu (o laco principal envia) */
static int g_ovmenu, g_ov_ready, g_ov_dirty;   /* menu bonito (modos com Guard): ativo / imagem enviada / redesenhar */
static char g_h1[128], g_h2[128]; static int g_hwarn;   /* explicacao do item selecionado (2 linhas) */
static int item_hidden(int page, int i) { return (page && i == AV_BLUR) || (g_ovmenu && (page ? i == AV_BACK : i == IT_CLOSE)) || (page && (i == AV_BLUR || i == AV_FIX) && HDR_LIM) || (page && i == AV_HDR) || (page && i == AV_NAT && !g_ovmenu); }   /* (1440p) o item so existe no painel (o menu de texto nao tem linha livre) */   /* HDR: funciona sozinho (so avisa); sem opcao no menu */   /* no painel, o rodape ja diz Close/Back */
static char g_msg[128];

static void ui_build(void) {
  memset(g_ui, 0, sizeof g_ui);
  *(uint32_t *)g_ui = g_menu_open ? 1u : 0u;
  ((uint32_t *)g_ui)[3] = (uint32_t)g_hdr_now;   /* HDR: o painel do menu sai com o brilho reduzido */
  ((uint32_t *)g_ui)[2] = (g_ov_ready && g_menu_open) ? 1u : 0u;   /* menu bonito: a imagem do painel ja esta na GPU */
  ((uint32_t *)g_ui)[12] = FXWORD();   /* chaves do Guard + motion blur (os shaders leem a palavra 12) */
  g_ov_dirty = 1;
  char v[128]; const char *h1 = "", *h2 = "";
  ui_line(0, 5, g_page ? "  LPZ FRAMEGEN  >  More settings" : "  LPZ FRAMEGEN");
  ui_line(1, 3, "  60 FPS keeps running behind this menu");
  if (!g_page) {
    const struct preset *pr = &PRESETS[g_set.preset];
    ui_item(3, g_sel == IT_FG, "Frame generation", g_set.fg ? "On" : "Off");
    ui_item(4, g_sel == IT_GEN, "Generator", gen_name());
    ui_item(5, g_sel == IT_PRESET, "Preset", HDR_LIM ? "Performance (HDR)" : pr->name);
    char d[128];
    snprintf(d, sizeof d, "     %s", pr->d1); ui_line(6, 6, d);
    snprintf(d, sizeof d, "     %s", pr->d2); ui_line(7, 6, d);
    ui_action(9, g_sel == IT_ADV, "More settings  >");
    ui_action(10, g_sel == IT_CLOSE, "Save and close");
    switch (g_sel) {
    case IT_FG: h1 = "将游戏 30 FPS 补帧至 60 FPS。"; snprintf(v, sizeof v, "快捷开关：按住 %s", COMBOS[g_set.c_fg].name); h2 = v; break;
    case IT_GEN: h1 = "MihawkGen：内置引擎，开箱即用。";
      h2 = lossless_ready() ? "Lossless：占用更低，动态画面更流畅。" : "Lossless：需自行构建 lossless.pack 文件。"; break;
    case IT_PRESET: h1 = "均衡：画质最佳。  性能：负载更轻。"; h2 = "自定义：在“更多设置”中单独微调。"; break;
    case IT_ADV: h1 = "画面修复、分辨率、输入延迟、帧率显示、"; h2 = "游戏画质微调与快捷键设置。"; break;
    case IT_CLOSE: h1 = "保存当前设置并关闭菜单。"; break;
    }
  } else {
    snprintf(v, sizeof v, "%d%%%s", RES_VAL[g_set.res], g_set.res != g_res_boot ? " (需重启)" : "");
    ui_item(1, g_sel == AV_FIX, "Image fixes", HDR_LIM ? "Light (HDR)" : g_set.fx == (int)FX_FULL ? "Full" : g_set.fx == (int)FX_PERF ? "Light" : "Custom");
    ui_item(3, g_sel == AV_SHARP, "Sharpness", SHARP_NAME[g_set.sharp]);
    ui_item(4, g_sel == AV_RES, "Render resolution", v);
    ui_item(5, g_sel == AV_FILA, "Input lag", g_set.fila == 3 ? "Smoother" : g_set.fila ? "Lower lag" : "Unlimited");
    ui_item(6, g_sel == AV_FPS, "FPS counter", g_set.fps ? "On" : "Off");
    if (0) ui_item(7, g_sel == AV_HDR, "HDR mode", g_hdr_opt ? (g_hdr_opt != g_hdr_boot ? "Experimental (restart)" : "Experimental") : (g_hdr_opt != g_hdr_boot ? "Off (restart)" : "Off"));
    ui_item(9, g_sel == AV_WEATHER, "Built-in weather fix", g_weather ? (g_weather != g_weather_boot ? "On (restart)" : "On") : (g_weather != g_weather_boot ? "Off (restart)" : "Off"));
    ui_item(8, g_sel == AV_VIG, "Vignette", g_no_vig ? (g_no_vig != g_vig_boot ? "Off (restart)" : "Off") : (g_no_vig != g_vig_boot ? "On (restart)" : "On"));
    ui_item(7, g_sel == AV_GFX, "Lighter graphics", g_set.gfx ? (g_set.gfx != g_gfx_boot ? "Off (restart)" : "Off") : (g_set.gfx != g_gfx_boot ? "On (restart)" : "On"));
    ui_item(10, g_sel == AV_CMENU, "Menu shortcut", COMBOS[g_set.c_menu].name);
    ui_action(11, g_sel == AV_REPORT, "Report a problem");   /* (Back: botao O) */
    switch (g_sel) {
    case AV_RES: h1 = "越低越省性能，需重启游戏生效。";
      h2 = RES_VAL[g_set.res] <= 50 ? "警告：50% 可能导致画面异常或不稳定。" : "推荐保持 60% 渲染分辨率。"; break;
    case AV_FIX: h1 = "完整：全部修复(负载略高)。轻度：仅角色"; h2 = "与字幕修复。更改将切换为自定义预设。"; break;
    case AV_BLUR: h1 = "为移动背景添加柔化模糊，观感更顺滑。"; h2 = "仅支持 4K 输出下的 Lossless 引擎。"; break;
    case AV_SHARP: h1 = "调整画面锐化强度，默认值为 4。"; break;
    case AV_FILA: h1 = "更低延迟：操控响应更快（默认）。"; h2 = "更平顺：帧节奏更稳，延迟略微增加。"; break;
    case AV_FPS: h1 = "在屏幕角落显示实时帧率计数。"; break;
    case AV_WEATHER: h1 = "恢复雨雾、雷暴与天气变化（经典修复）。"; h2 = "关闭后可改用 VI-Patch 天气补丁，需重启。"; break;
    case AV_VIG: h1 = "驾驶或瞄准时的屏幕四周暗角效果。"; h2 = "关闭即可去除暗角，需重启游戏生效。"; break;
    case AV_HDR: h1 = "开启 PS5 HDR 时使用性能模式补帧。"; h2 = "关闭 HDR 可获得更多画质修复选项。"; break;
    case AV_CMENU: h1 = "按住该组合键呼出或关闭 LPZ 菜单。"; h2 = "L3+R3 组合可避开 L1+R1 修改器快捷键。"; break;
    case AV_GFX: h1 = "降低阴影与体积雾负载，让 60 FPS 更稳。"; h2 = "若同时使用其他画质补丁请关闭此项。"; break;
    case AV_NAT: h1 = "自动：跟随 PS5 输出给电视的分辨率。"; h2 = "更低分辨率更省性能，需重启游戏生效。"; break;
    case AV_REPORT: h1 = "仅遇异常时使用，发送 LPZ 日志给开发者。"; { static char idl[96]; snprintf(idl, sizeof idl, "本机 ID：%s（反馈问题时请提供）", g_player_id); h2 = idl; } break;
    case AV_BACK: h1 = "返回主菜单页面。"; break;
    }
  }
  { char d[128]; snprintf(d, sizeof d, "  %s", h1); ui_line(12, 6, d); snprintf(d, sizeof d, "  %s", h2); ui_line(13, 6, d); }
  snprintf(g_h1, sizeof g_h1, "%s", h1); snprintf(g_h2, sizeof g_h2, "%s", h2);
  g_hwarn = g_page && ((g_sel == AV_RES && RES_VAL[g_set.res] <= 50) || g_sel == AV_HDR);
  ui_line(14, 3, "  D-pad: select and change  ·  O: close");
  ui_line(15, 4, g_msg[0] ? g_msg : "");
}

/* ---- menu bonito: a vista (linhas do painel) a partir do estado do menu */
#ifndef LPZ_VERSION
#define LPZ_VERSION "v1.2.1"
#endif
#include "menu_draw.h"
static const char *combo_pretty(int i) {   /* "L1+R1+Right" -> "L1 + R1 + Right" */
  static char b[2][64]; static int k; char *o = b[k ^= 1]; const char *p = COMBOS[i].name; int n = 0;
  for (; *p && n < 56; p++) { if (*p == '+') { o[n++] = ' '; o[n++] = '+'; o[n++] = ' '; } else o[n++] = *p; }
  o[n] = 0; return o;
}
static void menu_view(struct md_view *v) {
  int n = 0; static char val[4][64];
  #define ROW(...) v->r[n++] = (struct md_row){__VA_ARGS__}
  const char *msg = g_msg; while (*msg == ' ') msg++;
  if (!g_page) {
    const struct preset *pr = &PRESETS[g_set.preset];
    int nvis = 0, kvis = -1;   /* pontos: os presets que aparecem (sem Custom; os do Lossless so com ele) */
    for (int i = 0; i < NPRESET; i++) { if (i == g_set.preset) kvis = nvis; nvis++; }   /* (0026) Custom entra nos pontos */
    ROW(MD_HEADER, 0, 0, 0, 0, 0, 0, "打开菜单时 60 FPS 补帧仍在后台运行", LPZ_VERSION);
    ROW(MD_TOGGLE, g_sel == IT_FG, (uint8_t)g_set.fg, 0, 0, 0, 0, "帧生成开关", 0);
    ROW(MD_VALUE, g_sel == IT_GEN, 0, 0, 0, (uint8_t)!lossless_ready(), 0, "补帧引擎", gen_name());   /* cinza: Lossless indisponivel */
    if (HDR_LIM) {   /* HDR: so o Performance existe (as outras correcoes e o blur precisam dos vetores do jogo) */
      ROW(MD_PRESET, g_sel == IT_PRESET, 0, 1, 0, 0, 0, "性能模式", 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, "HDR 模式：启用角色与字幕防闪烁修复。", 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, "均衡预设仅支持 SDR 显示。", 0);
      ROW(MD_GAP, 0, 0, 40, 0, 0, 0, 0, 0);
    } else {
      ROW(MD_PRESET, g_sel == IT_PRESET, 0, (int8_t)nvis, (int8_t)kvis, 0, 0, pr->name, 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, pr->d1, 0);
      ROW(MD_DESC, 0, 0, 0, 0, 0, 0, pr->d2, 0);
      ROW(MD_GAP, 0, 0, 24, 0, 0, 0, 0, 0);
    }
    ROW(MD_LINK, g_sel == IT_ADV, 0, 0, 0, 0, 0, "更多设置", 0);
    if (*msg) { ROW(MD_HELP, 0, 0, 0, 0, 0, 1, msg, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, "", 0); }
    else { ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h1, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h2, 0); }
    ROW(MD_FOOTER, 0, 0, 0, 0, 0, 0, "关闭", combo_pretty(g_set.c_menu));
  } else {
    ROW(MD_HEADER, 0, 1, 0, 0, 0, 0, "更多设置", LPZ_VERSION);   /* (0026) cabecalho baixo (on = 1) */
    if (!HDR_LIM) {
      ROW(MD_VALUE, g_sel == AV_FIX, 0, 0, 0, 0, 0, "画面修复", g_set.fx == (int)FX_FULL ? "完整" : g_set.fx == (int)FX_PERF ? "轻度" : "自定义");
    }
    snprintf(val[1], sizeof val[1], "%s", g_set.sharp ? (char[2]){(char)('0' + g_set.sharp), 0} : "关闭");
    ROW(MD_VALUE, g_sel == AV_SHARP, 0, NSHARP - 1, (int8_t)(g_set.sharp - 1), 0, 0, "画面锐化", val[1]);
    snprintf(val[0], sizeof val[0], "%d%%", RES_VAL[g_set.res]);
    if (g_native && g_out_res == 1080) { int nr = RES_VAL[g_set.res] * 2; if (nr > 100) nr = 100; if (g_res1080 >= 50 && g_res1080 <= 100) nr = g_res1080;   /* (1080p) */
      snprintf(val[0], sizeof val[0], "%dx%d", 1920 * nr / 100, 1080 * nr / 100); }
    else if (g_native) { int nr = g_res1440 >= 50 && g_res1440 <= 100 ? g_res1440 : res_native_of(RES_VAL[g_set.res]);   /* (928b7ba) nativo: o tamanho de render */
      snprintf(val[0], sizeof val[0], "%dx%d", 2560 * nr / 100, 1440 * nr / 100); }
    ROW(MD_VALUE, g_sel == AV_RES, 0, 2, (int8_t)(RES_VAL[g_set.res] > 50 ? 1 : 0), 0, (uint8_t)(g_set.res != g_res_boot || RES_VAL[g_set.res] <= 50), "渲染分辨率", val[0]);
    /* (1440p/1080p) Output resolution: 4K (padrao), 1440p, 1080p; vale depois de reiniciar o jogo (laranja ate la) */
    { const char *tv = g_tv_res == 1440 ? "自动 (1440p)" : g_tv_res == 1080 || g_tv_res == 720 ? "自动 (1080p)" : g_tv_res == 2160 ? "自动 (4K)" : "自动";
      snprintf(val[2], sizeof val[2], "%s%s", g_saida == -1 ? tv : g_saida == 1080 ? "1080p" : g_saida == 1440 ? "1440p" : "4K", g_saida != g_saida_boot ? " (需重启)" : ""); }
    ROW(MD_VALUE, g_sel == AV_NAT, 0, 0, 0, 0, (uint8_t)(g_saida != g_saida_boot), "输出分辨率", val[2]);
    ROW(MD_GAP, 0, 0, 24, 0, 0, 0, 0, 0);
    ROW(MD_VALUE, g_sel == AV_FILA, 0, 0, 0, 0, 0, "输入延迟", g_set.fila == 3 ? "更平顺" : g_set.fila ? "更低延迟" : "无限制");
    ROW(MD_TOGGLE, g_sel == AV_FPS, (uint8_t)g_set.fps, 0, 0, 0, 0, "帧率显示", 0);
    ROW(MD_TOGGLE, g_sel == AV_GFX, (uint8_t)!g_set.gfx, 0, 0, 0, 0, "轻量化画质", 0);
    ROW(MD_TOGGLE, g_sel == AV_VIG, (uint8_t)!g_no_vig, 0, 0, 0, 0, "边缘暗角", 0);
    ROW(MD_TOGGLE, g_sel == AV_WEATHER, (uint8_t)g_weather, 0, 0, 0, 0, "内置天气修复", 0);
    ROW(MD_VALUE, g_sel == AV_CMENU, 0, 0, 0, 1, 0, "菜单快捷键", combo_pretty(g_set.c_menu));
    ROW(MD_ACTION, g_sel == AV_REPORT, 0, 0, 0, 0, 0, "反馈问题", 0);   /* (0025) */
    if (*msg) { ROW(MD_HELP, 0, 0, 0, 0, 0, 1, msg, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, 0, "", 0); }
    else { ROW(MD_HELP, 0, 0, 0, 0, 0, 0, g_h1, 0); ROW(MD_HELP, 0, 0, 0, 0, 0, (uint8_t)g_hwarn, g_h2, 0); }
    ROW(MD_FOOTER, 0, 0, 0, 0, 0, 0, "返回", 0);
  }
  #undef ROW
  v->n = n;
}

/* aplica no jogo o que vale na hora */
static void apply_live(pid_t pid) {
  /* menu aberto: frame gen em pausa (o quadro anterior nao e mexido -> o menu nao pisca); volta ao fechar */
  int32_t fg = g_set.fg && !g_vg_hold && !g_rb_hold; uint32_t c1 = COMBOS[g_set.c_menu].mask, c2 = COMBOS[g_set.c_fg].mask;
  kernel_proc_copyin(pid, &fg, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fg_on), 4);
  kernel_proc_copyin(pid, &c1, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, mask_c1), 4);
  kernel_proc_copyin(pid, &c2, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, mask_c2), 4);
  int32_t fila = g_set.fila;
  kernel_proc_copyin(pid, &fila, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, fila_max), 4);
  float sc = SHARP_VAL[g_set.sharp] < 0 ? 0.0f : exp2f(-SHARP_VAL[g_set.sharp]);
  kernel_proc_copyin(pid, &sc, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, rc_scale), 4);
  uint32_t fxw = FXWORD();   /* chaves do Guard: valem desde o comeco, mesmo sem abrir o menu */
  kernel_proc_copyin(pid, &fxw, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ui) + 48, 4);
  uint32_t mo = (uint32_t)g_menu_open;
  kernel_proc_copyin(pid, &mo, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, menu_open), 4);
}
static void ui_push(pid_t pid) {
  ui_build();
  kernel_proc_copyin(pid, g_ui, MH_STATE_ADDR + __builtin_offsetof(struct mh_state, ui), sizeof g_ui);
}

/* muda o item 'sel' da pagina 'page' (botao: BT_RIGHT, BT_LEFT ou BT_CROSS). Usado pelo controle e pela pagina web. */
static void menu_change(int page, int sel, uint32_t pressed) {
  int d = (pressed & BT_RIGHT) ? 1 : (pressed & BT_LEFT) ? -1 : (pressed & BT_CROSS) ? 1 : 0;
  if (!d) return;
  g_msg[0] = 0;
  if (!page) switch (sel) {
  case IT_FG: g_set.fg = !g_set.fg; break;
  case IT_GEN:
    if (!lossless_ready() && g_out_res && access("/data/lpz/lossless.pack", R_OK) == 0) snprintf(g_msg, sizeof g_msg, "  %dp 下的 Lossless 需重新生成 lossless.pack", g_out_res);
    else if (!lossless_ready()) snprintf(g_msg, sizeof g_msg, "  需要先导入 lossless.pack 文件");
    else { g_set.modo = g_set.modo == 6 ? 7 : 6; snprintf(g_msg, sizeof g_msg, "  关闭菜单后自动切换补帧引擎"); }
    break;
  case IT_PRESET: if (HDR_LIM) snprintf(g_msg, sizeof g_msg, "  HDR 模式下仅支持性能预设");
    else preset_apply((g_set.preset + NPRESET + d) % NPRESET); break;   /* (0026) Custom no ciclo: fica com o que esta em More settings */
  case IT_ADV: if (pressed & (BT_CROSS | BT_RIGHT)) { g_page = 1; g_sel = HDR_LIM ? AV_SHARP : 0; } break;   /* (0026) HDR: os 2 primeiros ficam escondidos */
  case IT_CLOSE: if (pressed & BT_CROSS) { g_menu_open = 0; settings_save(); } break;
  } else switch (sel) {
  case AV_FIX: if (HDR_LIM) snprintf(g_msg, sizeof g_msg, "  HDR 模式下仅支持轻度修复"); else g_set.fx = g_set.fx == (int)FX_FULL ? (int)FX_PERF : (int)FX_FULL; break;
  case AV_BLUR: if (g_out_res) snprintf(g_msg, sizeof g_msg, "  %dp 输出下动态模糊仅支持 4K", g_out_res);
    else if (blur_off_why() && !HDR_LIM) snprintf(g_msg, sizeof g_msg, "  动态模糊仅支持 Lossless 引擎"); else if (HDR_LIM) snprintf(g_msg, sizeof g_msg, "  HDR 模式下不支持动态模糊"); else g_set.blur = (g_set.blur + 4 + d) % 4; break;
  case AV_RES: g_set.res = RES_VAL[g_set.res] == 50 ? 2 : 0;   /* 60% <-> 50% */
    if (g_set.res != g_res_boot) snprintf(g_msg, sizeof g_msg, "  分辨率修改将在重启游戏后生效");
    break;
  case AV_SHARP: g_set.sharp = (g_set.sharp + NSHARP + d) % NSHARP; break;
  case AV_FILA: g_set.fila = g_set.fila == 2 ? 3 : 2; break;
  case AV_FPS: g_set.fps = !g_set.fps; break;
  case AV_WEATHER: g_weather = !g_weather; if (g_weather != g_weather_boot) snprintf(g_msg, sizeof g_msg, "  天气修复修改将在重启游戏后生效"); break;
  case AV_VIG: g_no_vig = !g_no_vig; if (g_no_vig != g_vig_boot) snprintf(g_msg, sizeof g_msg, "  暗角设置将在重启游戏后生效"); break;
  case AV_NAT: { static const int OUTS[4] = {-1, 0, 1440, 1080}; int k = g_saida == -1 ? 0 : g_saida == 1080 ? 3 : g_saida == 1440 ? 2 : 1;   /* (06/12) Auto -> 4K -> 1440p -> 1080p */
    g_saida = OUTS[(k + 4 + d) % 4]; if (g_saida == 1440) g_nativo = 1; }   /* (1440p) liga com a tabela de modos (nativo); 1080p e sempre nativo */
    if (g_saida != g_saida_boot) snprintf(g_msg, sizeof g_msg, "  输出分辨率修改将在重启游戏后生效"); break;
  case AV_HDR: g_hdr_opt = !g_hdr_opt; snprintf(g_msg, sizeof g_msg, "  HDR 选项将在重启游戏后生效"); break;
  case AV_CMENU: g_set.c_menu = (g_set.c_menu + NCOMBOS + d) % NCOMBOS;
    /* (v1.2.1) o atalho de liga/desliga acompanha a familia do atalho do menu: com L3+R3 no menu, nenhum dos dois usa L1+R1 */
    if (COMBOS[g_set.c_menu].mask & BT_L3) g_set.c_fg = (COMBOS[g_set.c_menu].mask & BT_RIGHT) ? 8 : 7;
    else if (COMBOS[g_set.c_fg].mask & BT_L3 || g_set.c_fg == g_set.c_menu) g_set.c_fg = g_set.c_menu == 1 ? 0 : 1;
    break;
  case AV_GFX: g_set.gfx = !g_set.gfx; if (g_set.gfx != g_gfx_boot) snprintf(g_msg, sizeof g_msg, "  画质设置将在重启游戏后生效"); break;
  case AV_REPORT: if ((pressed & BT_CROSS) && !g_report_req) { g_report_req = 1; snprintf(g_msg, sizeof g_msg, "  正在发送日志..."); } break;   /* (0025) */
  case AV_BACK: if (pressed & (BT_CROSS | BT_LEFT)) { g_page = 0; g_sel = IT_ADV; } break;
  }
  if (g_set.preset != PRESET_CUSTOM && (g_set.fx != PRESETS[g_set.preset].fx || (page && sel == AV_BLUR && g_set.blur != PRESETS[g_set.preset].blur))) g_set.preset = PRESET_CUSTOM;   /* (0026) */
}

/* ---- maquina do controle: chamada a cada ~10 ms com os botoes crus (antes da mascara) */
static uint32_t g_prev_b;
static uint64_t g_hold_menu_ms, g_hold_fg_ms, g_repeat_ms;
static int g_combo_fired;
static void notify(const char *);
static uint32_t g_taps;   /* (0020) botoes vistos pelo gancho do controle desde a ultima leitura (toque rapido) */
static void menu_tick(pid_t pid, uint32_t b, uint64_t now_ms, FILE *log) {
  uint32_t cm = COMBOS[g_set.c_menu].mask, cf = COMBOS[g_set.c_fg].mask;
  uint32_t cm2 = (cm & BT_L1) ? (BT_L3 | BT_R3 | BT_RIGHT) : 0;   /* (v1.2.1) segundo atalho do menu, sem L1+R1 */
  static int seen; if (!seen && b && log) { seen = 1; fprintf(log, "controle: botoes chegando (%#x)\n", b); }   /* diagnostico: menu que nao abre */
  uint32_t pressed = (b | g_taps) & ~g_prev_b;
  int changed = 0, live = 0;
  /* combinacoes: segurar 400 ms */
  if ((b & cm) == cm || (cm2 && (b & cm2) == cm2)) { if (!g_hold_menu_ms) g_hold_menu_ms = now_ms; }
  else g_hold_menu_ms = 0;
  if ((b & cf) == cf) { if (!g_hold_fg_ms) g_hold_fg_ms = now_ms; }
  else g_hold_fg_ms = 0;
  if (!(b & (cm | cf | cm2))) g_combo_fired = 0;
  if (!g_combo_fired && g_hold_menu_ms && now_ms - g_hold_menu_ms >= 400) {
    g_combo_fired = 1; g_menu_open = !g_menu_open; g_msg[0] = 0; g_page = 0; g_sel = 0;
    if (!g_menu_open) settings_save();
    changed = live = 1;
    if (log) fprintf(log, "menu %s\n", g_menu_open ? "aberto" : "fechado");
  } else if (!g_combo_fired && g_hold_fg_ms && now_ms - g_hold_fg_ms >= 400) {
    g_combo_fired = 1; g_set.fg = !g_set.fg; settings_save();
    changed = live = 1;
    notify(g_set.fg ? "LPZ：60 FPS 补帧已开启" : "LPZ：60 FPS 补帧已关闭 (原生 30 FPS)");
    if (log) fprintf(log, "atalho: frame gen %d\n", g_set.fg);
  } else if (g_menu_open && !(b & (BT_L1 | BT_R1 | BT_L3 | BT_R3))) {   /* (com os botoes do atalho apertados, nao navega) */
    /* navegacao (com repeticao ao segurar cima/baixo) */
    uint32_t nav = pressed;
    if (b & (BT_UP | BT_DOWN)) {
      if (pressed & (BT_UP | BT_DOWN)) g_repeat_ms = now_ms + 350;
      else if (now_ms >= g_repeat_ms) { nav |= b & (BT_UP | BT_DOWN); g_repeat_ms = now_ms + 120; }
    }
    int nit = g_page ? NADV : NMAIN;
    if (nav & BT_UP) { do g_sel = (g_sel + nit - 1) % nit; while (item_hidden(g_page, g_sel)); changed = 1; }
    if (nav & BT_DOWN) { do g_sel = (g_sel + 1) % nit; while (item_hidden(g_page, g_sel)); changed = 1; }
    int d = (pressed & BT_RIGHT) ? 1 : (pressed & BT_LEFT) ? -1 : (pressed & BT_CROSS) ? 1 : 0;
    if (d) { changed = live = 1; menu_change(g_page, g_sel, pressed); }
    if (pressed & BT_CIRCLE) {                         /* O: na pagina avancada volta; na principal salva e fecha */
      if (g_page) { g_page = 0; g_sel = IT_ADV; changed = 1; }
      else { g_menu_open = 0; settings_save(); changed = live = 1; }
    }
    if (!g_menu_open && log) fprintf(log, "menu fechado (salvo)\n");
  }
  g_prev_b = b;
  if (live) apply_live(pid);
  if (changed) ui_push(pid);
}
