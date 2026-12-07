/* LPZ Framegen - o menu do jogo no navegador: http://<IP do PS5>:7979 (v1.2.1).
 * A pagina mostra as mesmas linhas do painel do jogo (menu_view) e cada toque chama a mesma menu_change do controle.
 * Com o jogo rodando quem atende e o injetor (muda na hora); com o jogo fechado, o launcher (grava no config).
 * Quem inclui define web_before() (antes de cada pedido) e web_after() (depois de uma mudanca). Sem threads: web_poll()
 * e chamada no laco de quem inclui e so atende se houver conexao esperando. */
#pragma once
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#define WEB_PORT 7979
static int g_web = -1;
static void web_before(void);
static void web_after(void);

static int web_open(void) {
  if (!g_network) return 0;   /* (0012) network=0: sem pagina */
  if (g_web >= 0) return 1;
  int s = socket(AF_INET, SOCK_STREAM, 0); if (s < 0) return 0;
  int one = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(WEB_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) { close(s); return 0; }
  g_web = s; return 1;
}
static void web_close(void) { if (g_web >= 0) { close(g_web); g_web = -1; } }
/* IP do console na rede local (UDP "conectado" nao manda nada; so escolhe a interface) */
static int web_ip(char *out, size_t n) {
  if (!g_network) return 0;   /* (0012) sem pagina: os avisos nao mostram o endereco */
  int s = socket(AF_INET, SOCK_DGRAM, 0); if (s < 0) return 0;
  struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(53); a.sin_addr.s_addr = inet_addr("1.1.1.1");
  int ok = 0;
  if (!connect(s, (struct sockaddr *)&a, sizeof a)) {
    struct sockaddr_in me; socklen_t l = sizeof me;
    if (!getsockname(s, (struct sockaddr *)&me, &l) && me.sin_addr.s_addr) { uint32_t v = ntohl(me.sin_addr.s_addr);
      snprintf(out, n, "%u.%u.%u.%u", v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255); ok = 1; }
  }
  close(s); return ok;
}

static void w_send(int s, const char *p, size_t n) { while (n) { ssize_t w = send(s, p, n, 0); if (w <= 0) return; p += w; n -= (size_t)w; } }
static size_t w_js(char *o, size_t n, const char *t) {   /* texto JSON entre aspas */
  size_t L = 0; if (n < 3) return 0; o[L++] = '"';
  for (const char *p = t ? t : ""; *p && L < n - 8; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\') { o[L++] = '\\'; o[L++] = (char)c; } else if (c < 32) o[L++] = ' '; else o[L++] = (char)c;
  }
  o[L++] = '"'; o[L] = 0; return L;
}
/* estado da pagina 'page' com o item 'sel' marcado: as linhas do painel do jogo + o item de cada linha */
static size_t web_state(char *o, size_t n, int page, int sel) {
  int gp = g_page, gs = g_sel, od = g_ov_dirty, hw = g_hwarn; char h1[sizeof g_h1], h2[sizeof g_h2]; memcpy(h1, g_h1, sizeof g_h1); memcpy(h2, g_h2, sizeof g_h2);
  static uint8_t ui_keep[MH_UI_BYTES]; memcpy(ui_keep, g_ui, sizeof g_ui);
  int nit = page ? NADV : NMAIN; static int map[24]; for (int i = 0; i < 24; i++) map[i] = -1;
  static struct md_view v;
  g_page = page;
  for (int i = 0; i < nit; i++) { g_sel = i; menu_view(&v); for (int r = 0; r < v.n; r++) if (v.r[r].sel && map[r] < 0) map[r] = i; }
  g_sel = sel; ui_build(); menu_view(&v);
  char upd[24] = ""; { FILE *u = fopen("/data/lpz/update.txt", "r"); if (u) { if (fgets(upd, sizeof upd, u)) upd[strcspn(upd, "\r\n\"\\")] = 0; fclose(u); } }   /* versao nova (o launcher grava) */
  size_t L = (size_t)snprintf(o, n, "{\"page\":%d,\"sel\":%d,\"open\":%d,\"game\":%d,\"upd\":\"%s\",\"rows\":[", page, sel, g_menu_open, WEB_IN_GAME, upd);
  for (int r = 0; r < v.n && L < n - 400; r++) {
    const struct md_row *w = &v.r[r];
    L += (size_t)snprintf(o + L, n - L, "%s{\"k\":%d,\"s\":%d,\"on\":%d,\"n\":%d,\"b\":%d,\"dim\":%d,\"w\":%d,\"it\":%d,\"l\":", r ? "," : "",
                          w->kind, w->sel, w->on, w->bar_n, w->bar_k, w->dim_value, w->warn, map[r]);
    L += w_js(o + L, n - L, w->label); L += (size_t)snprintf(o + L, n - L, ",\"v\":"); L += w_js(o + L, n - L, w->value);
    L += (size_t)snprintf(o + L, n - L, "}");
  }
  L += (size_t)snprintf(o + L, n - L, "]}");
  g_page = gp; g_sel = gs; g_ov_dirty = od; g_hwarn = hw; memcpy(g_h1, h1, sizeof g_h1); memcpy(g_h2, h2, sizeof g_h2); memcpy(g_ui, ui_keep, sizeof g_ui);
  return L;
}
static int w_arg(const char *q, const char *key) { const char *p = strstr(q, key); return p ? atoi(p + strlen(key)) : -1; }

static const char WEB_HTML[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'><title>LPZ 补帧控制台</title><style>"
"body{margin:0;background:#05070c;color:#dee2ea;font:17px/1.3 'Segoe UI',system-ui,sans-serif;display:flex;justify-content:center}"
".p{width:100%;max-width:480px;margin:16px;padding:22px 24px 18px;border-radius:26px;background:linear-gradient(#141c2e,#0c0f18 160px);border:1px solid #ffffff22;box-sizing:border-box}"
".hd{display:flex;align-items:center;justify-content:space-between}.t{font-size:30px;font-weight:800}.t b{color:#48a0ff}"
".ver{font-size:13px;padding:4px 12px;border-radius:20px;background:#48a0ff47;border:1px solid #48a0ffbf}.sub{color:#8a94a6;margin:6px 0 14px}"
".r{display:flex;align-items:center;justify-content:space-between;padding:13px 14px;margin:2px -14px;border-radius:15px;cursor:pointer;user-select:none}"
".r.s{background:#48a0ff38;box-shadow:inset 0 0 0 2px #ffffffeb}.lb{color:#f4f6fa}.v{display:flex;align-items:center;gap:10px;color:#dee2ea}"
".v .w{color:#ffb34d}.v .d{color:#8a94a6}.ar{color:#fff;font-size:20px;padding:0 6px;opacity:.9}.sg{display:flex;gap:6px}.sg i{width:22px;height:8px;border-radius:4px;background:#42485a}.sg i.a{background:#48a0ff}"
".tg{width:52px;height:28px;border-radius:14px;background:#42485a;position:relative}.tg:after{content:'';position:absolute;top:3px;left:3px;width:22px;height:22px;border-radius:50%;background:#fff;transition:.15s}"
".tg.on{background:#40d678}.tg.on:after{left:27px}.ps{margin:10px 0 4px;background:#285caa;border-radius:17px;padding:16px;display:flex;justify-content:space-between;align-items:center;font-size:24px;font-weight:700;cursor:pointer}"
".ps.s{box-shadow:0 0 0 3px #05070c,0 0 0 6px #ffffffeb}.dots{text-align:center;margin:8px 0}.dots i{display:inline-block;width:12px;height:12px;border-radius:50%;background:#596170;margin:0 6px}.dots i.a{background:#48a0ff;width:16px;height:16px;vertical-align:-2px}"
".ds{color:#8a94a6;font-size:15px;margin:3px 0}.hp{color:#8a94a6;font-size:15px;min-height:20px;margin:4px 0}.hp.w{color:#ffb34d}.gap{height:10px}"
".ft{display:flex;justify-content:space-between;color:#8a94a6;font-size:14px;margin-top:14px;border-top:1px solid #ffffff14;padding-top:12px}.ft a{color:#48a0ff;cursor:pointer}"
".up{display:block;background:#40d678;color:#06140c;font-weight:700;text-decoration:none;padding:11px 14px;border-radius:12px;margin:0 0 14px}"
".note{color:#606878;font-size:13px;text-align:center;margin-top:10px}</style></head><body><div class=p id=m>正在加载...</div><script>"
"var P=0,S=0,busy=0;function q(u,o){return fetch(u,o).then(function(r){return r.json()})}"
"function load(){if(busy)return;q('/state?p='+P+'&s='+S).then(draw).catch(function(){})}"
"function act(i,k){busy=1;S=i;q('/act?p='+P+'&s='+i+'&k='+k,{method:'POST'}).then(function(j){busy=0;draw(j)}).catch(function(){busy=0})}"
"function go(p,s){P=p;S=s;load()}function e(t){return String(t||'').replace(/[&<>]/g,function(c){return{'&':'&amp;','<':'&lt;','>':'&gt;'}[c]})}"
"function draw(j){var h='',R=j.rows;for(var n=0;n<R.length;n++){var r=R[n],c=r.s?' s':'',on=\"onclick='\";"
"if(r.k==0){h+=\"<div class=hd><div class=t><b>LPZ</b> 补帧</div>\"+(r.v?\"<span class=ver>\"+e(r.v)+'</span>':'')+'</div><div class=sub>'+e(j.page?r.l:(j.game?'游戏运行中：修改即时生效':'游戏未运行：修改将在启动游戏后生效'))+'</div>'}"
"else if(r.k==1)h+=\"<div class='r\"+c+\"' \"+on+\"act(\"+r.it+\",\\\"r\\\")'><span class=lb>\"+e(r.l)+\"</span><span class='tg\"+(r.on?' on':'')+\"'></span></div>\";"
"else if(r.k==2){var sg='';if(r.n>0){sg='<span class=sg>';for(var x=0;x<r.n;x++)sg+='<i'+(x<=r.b?' class=a':'')+'></i>';sg+='</span>'}"
"h+=\"<div class='r\"+c+\"' \"+on+\"sel(\"+r.it+\")'><span class=lb>\"+e(r.l)+\"</span><span class=v>\"+sg+\"<span class=ar onclick='event.stopPropagation();act(\"+r.it+\",\\\"l\\\")'>&#8249;</span><span class='\"+(r.w?'w':r.dim?'d':'')+\"'>\"+e(r.v)+\"</span><span class=ar onclick='event.stopPropagation();act(\"+r.it+\",\\\"r\\\")'>&#8250;</span></span></div>\"}"
"else if(r.k==3)h+=\"<div class='r\"+c+\"' \"+on+\"if(confirm(\\\"确定要发送 LPZ 日志给开发者吗？\\\"))act(\"+r.it+\",\\\"x\\\")'><span class=lb>\"+e(r.l)+'</span></div>';"
"else if(r.k==4)h+=\"<div class='r\"+c+\"' \"+on+\"go(1,0)'><span class=lb>\"+e(r.l)+\"</span><span class=ar>&#8250;</span></div>\";"
"else if(r.k==6){var d='';for(var x=0;x<r.n;x++)d+='<i'+(x==r.b?' class=a':'')+'></i>';h+=\"<div class='ps\"+c+\"' \"+on+\"sel(\"+r.it+\")'><span onclick='event.stopPropagation();act(\"+r.it+\",\\\"l\\\")'>&#8249;</span>\"+e(r.l)+\"<span onclick='event.stopPropagation();act(\"+r.it+\",\\\"r\\\")'>&#8250;</span></div><div class=dots>\"+d+'</div>'}"
"else if(r.k==7)h+='<div class=ds>'+e(r.l)+'</div>';else if(r.k==8)h+=\"<div class='hp\"+(r.w?' w':'')+\"'>\"+e(r.l)+'</div>';else if(r.k==10)h+='<div class=gap></div>';"
"else if(r.k==9)h+='<div class=ft>'+(j.page?\"<a onclick='go(0,3)'>&#8249; 返回</a>\":'<span>游戏内菜单：'+e(r.v)+'</span>')+'<span>自动保存</span></div>'}"
"if(j.upd)h=\"<a class=up href='https://github.com/Lilpez/LPZ-Framegen/releases/latest' target=_blank>LPZ 补帧 \"+e(j.upd)+\" 已发布，前往 GitHub 查看 &#8250;</a>\"+h;"
"document.getElementById('m').innerHTML=h+'<div class=note>'+(j.game?'游戏运行中：大部分修改即时生效。':'')+'</div>'}"
"function sel(i){S=i;load()}load();setInterval(load,1500)</script></body></html>";

static void web_serve(int s) {
  static char req[4096]; size_t n = 0; struct timeval tv = {0, 300000}; setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  while (n < sizeof req - 1) { ssize_t r = recv(s, req + n, sizeof req - 1 - n, 0); if (r <= 0) break; n += (size_t)r; req[n] = 0; if (strstr(req, "\r\n\r\n")) break; }
  req[n] = 0;
  static char body[16384]; size_t bl = 0; const char *ct = "application/json";
  if (!strncmp(req, "GET / ", 6) || !strncmp(req, "GET /? ", 7)) { ct = "text/html; charset=utf-8"; bl = sizeof WEB_HTML - 1; memcpy(body, WEB_HTML, bl); }
  else if (!strncmp(req, "GET /state?", 11) || !strncmp(req, "POST /act?", 10)) {
    web_before();
    int p = w_arg(req, "p=") == 1 ? 1 : 0, sl = w_arg(req, "s="); if (sl < 0 || sl >= (p ? NADV : NMAIN)) sl = 0;
    if (req[0] == 'P') {
      const char *k = strstr(req, "k="); char kc = k ? k[2] : 0;
      uint32_t bt = kc == 'r' ? BT_RIGHT : kc == 'l' ? BT_LEFT : kc == 'x' ? BT_CROSS : 0;
      int skip = (!p && (sl == IT_ADV || sl == IT_CLOSE)) || (p && sl == AV_BACK) || (p && sl == AV_REPORT && bt != BT_CROSS);   /* paginas: na propria pagina */
      if (bt && !skip) { int gp = g_page, gs = g_sel; menu_change(p, sl, bt); g_page = gp; g_sel = gs;
        if (!p && sl == IT_GEN && !g_menu_open && lossless_ready()) snprintf(g_msg, sizeof g_msg, "  正在切换补帧引擎...");
        web_after(); }
    }
    bl = web_state(body, sizeof body, p, sl);
  } else { w_send(s, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", 66); close(s); return; }
  char hd[200]; int hl = snprintf(hd, sizeof hd, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nCache-Control: no-store\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", ct, bl);
  w_send(s, hd, (size_t)hl); w_send(s, body, bl); close(s);
}
/* atende o que estiver esperando; espera ate 'ms' por uma conexao */
static void web_poll(int ms) {
  if (g_web < 0) return;
  fd_set r; FD_ZERO(&r); FD_SET(g_web, &r); struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
  int n = select(g_web + 1, &r, NULL, NULL, &tv);
  if (n > 0) { int c = accept(g_web, NULL, NULL); if (c >= 0) { web_serve(c); return; } }
  /* (0043) depois do repouso a porta fica sempre "pronta" e o accept falha: fecha (quem chama reabre) e espera */
  if (n != 0) { web_close(); usleep(ms * 1000); }
}
