// Web Sharing: a small web server on the Wi-Fi network and the hotspot. It serves a page with the
// live readings and charts of the ones the visitor ticks, the microSD card's files (browse and
// download; adding new files only when the Tab5 allows uploads, never changing or deleting any),
// and JSON for scripts: /api/metrics (every channel's latest reading and the system's state) and
// /api/history (a channel's recent samples). Off until the Web Sharing app starts it.
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_http_server.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "t5desk/plat.h"
#include "t5desk/tsdb.h"

static httpd_handle_t s_srv;
static bool s_files, s_metrics, s_upload;
static volatile uint32_t s_requests;

/* ---- helpers ------------------------------------------------------------------------------ */
static void html_esc(httpd_req_t *r, const char *s)
{
    char b[64];
    int n = 0;
    for (; *s; s++) {
        const char *e = *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '&' ? "&amp;" : *s == '"' ? "&quot;" : NULL;
        if (n > (int)sizeof b - 8) { httpd_resp_send_chunk(r, b, n); n = 0; }
        if (e) { size_t k = strlen(e); memcpy(b + n, e, k); n += (int)k; }
        else b[n++] = *s;
    }
    if (n) httpd_resp_send_chunk(r, b, n);
}
static void url_esc(char *out, size_t n, const char *s)
{
    size_t k = 0;
    for (; *s && k + 4 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("-_.~/", c)) out[k++] = (char)c;
        else k += (size_t)snprintf(out + k, n - k, "%%%02X", c);
    }
    out[k] = 0;
}
static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static bool url_dec(char *s)
{
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) { *o++ = (char)(hexv(s[1]) * 16 + hexv(s[2])); s += 2; }
        else if (*s == '?') break;
        else *o++ = *s;
    }
    *o = 0;
    return true;
}
static void json_str(char *out, size_t n, const char *s)
{
    size_t k = 0;
    out[k++] = '"';
    for (; *s && k + 8 < n; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { out[k++] = '\\'; out[k++] = (char)c; }
        else if (c < 0x20) k += (size_t)snprintf(out + k, n - k, "\\u%04x", c);
        else out[k++] = (char)c;
    }
    out[k++] = '"';
    out[k] = 0;
}
static const char *mime(const char *path)
{
    const char *x = strrchr(path, '.');
    if (!x) return "application/octet-stream";
    static const char *const M[][2] = {
        { ".csv", "text/csv" }, { ".txt", "text/plain; charset=utf-8" }, { ".lua", "text/plain; charset=utf-8" },
        { ".json", "application/json" }, { ".html", "text/html" }, { ".gif", "image/gif" }, { ".bmp", "image/bmp" },
        { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".wav", "audio/wav" },
        { ".mp3", "audio/mpeg" }, { ".avi", "video/x-msvideo" },
    };
    for (size_t i = 0; i < sizeof M / sizeof M[0]; i++) if (!strcasecmp(x, M[i][0])) return M[i][1];
    return "application/octet-stream";
}

static const char STYLE[] =
    "<meta name=viewport content='width=device-width,initial-scale=1'><style>"
    "body{font:15px/1.4 system-ui,sans-serif;margin:0;background:#dcdcdc;color:#111}"
    "header{background:#eee;border-bottom:1px solid #888;padding:10px 16px;font-weight:700}"
    "main{padding:12px 16px;max-width:900px}table{border-collapse:collapse;width:100%;background:#fff;border:1px solid #888}"
    "td,th{padding:5px 8px;border-bottom:1px solid #ddd;text-align:left}th{background:#eee}"
    "td.v{font-variant-numeric:tabular-nums;text-align:right}a{color:#1f3fd6}.dim{color:#666}"
    ".card{background:#fff;border:1px solid #888;padding:8px 10px;margin:0 0 10px}.card svg{width:100%;height:auto;display:block;margin-top:4px}"
    ".big{float:right;font-weight:700;font-variant-numeric:tabular-nums}.ax{font:11px system-ui,sans-serif;fill:#666}"
    "form{margin:12px 0;padding:10px;background:#fff;border:1px solid #888}.card svg{touch-action:pan-y}"
    ".lg{font-size:13px;color:#333;margin:2px 0;font-variant-numeric:tabular-nums;white-space:pre-wrap}"
    ".lg i,#tip i{display:inline-block;width:10px;height:10px;margin-right:6px;vertical-align:-1px}"
    "#tip{position:fixed;display:none;z-index:9;pointer-events:none;background:#ffffe1;border:1px solid #333;padding:6px 9px;font-size:13px;box-shadow:2px 2px 0 rgba(0,0,0,.25);font-variant-numeric:tabular-nums}</style>";

/* the folder page's upload form: each file in turn, with its progress; a name that's taken is refused */
static const char UPLOAD_FORM[] =
    "<form id=up><b>Upload to this folder</b><br><input type=file id=fi multiple> <button>Upload</button> <span id=st class=dim></span></form>"
    "<script>document.getElementById('up').onsubmit=async ev=>{ev.preventDefault();"
    "const fs=[...document.getElementById('fi').files],st=document.getElementById('st');if(!fs.length)return;"
    "for(const f of fs){st.textContent='Sending '+f.name+'...';"
    "const err=await new Promise(res=>{const x=new XMLHttpRequest();"
    "x.open('POST','/upload'+location.pathname.slice(6)+encodeURIComponent(f.name));"
    "x.upload.onprogress=p=>{if(p.lengthComputable)st.textContent='Sending '+f.name+': '+Math.round(100*p.loaded/p.total)+'%'};"
    "x.onload=()=>res(x.status==200?'':(x.responseText||('error '+x.status)));x.onerror=()=>res('the connection dropped');x.send(f)});"
    "if(err){st.textContent=f.name+': '+err;return}}location.reload()}</script>";

/* the readings page: a table (tick a reading to chart it; the choice stays in the browser) and a
 * chart per ticked reading from /api/history: the average as a line, the min-max as a band */
static const char READINGS[] =
    "<div id=charts></div><div id=tip></div>"
    "<p class=dim>Tick a reading to chart it. Charts show the last <select id=span><option value=600>10 minutes<option value=3600>hour"
    "<option value=21600>6 hours<option value=86400>24 hours</select>. Point at or touch a chart to read every chart at that moment.</p>"
    "<p class=dim id=sys></p><table><thead><tr><th>Chart<th>Reading<th>Value<th>Unit<th>Source</tr></thead><tbody id=t></tbody></table>"
    "<p class=dim>For scripts: <a href='/api/metrics'>/api/metrics</a> and /api/history?ch=ID&amp;s=SECONDS</p>"
    "<script>const C=['#1f3fd6','#7b3fa8','#b07d00','#0b7a5c','#c42d16','#6e695f'],$=i=>document.getElementById(i),W=600,H=150,T=16,B=18;"
    "function e(s){return String(s).replace(/[&<>\\x22']/g,c=>'&#'+c.charCodeAt(0)+';')}"
    "let sel=[],span=600,ids='',M={channels:[]},busy=false,again=false,hov=null;"
    "try{sel=JSON.parse(localStorage.getItem('bo.charts')||'[]');span=+(localStorage.getItem('bo.span')||600)}catch(x){}"
    "$('span').value=span;"
    "function save(){try{localStorage.setItem('bo.charts',JSON.stringify(sel));localStorage.setItem('bo.span',span)}catch(x){}}"
    "function fmt(c){return c.value===null?'--':Number(c.value).toFixed(c.decimals)}"
    "function ch(d){return M.channels.find(c=>c.id===d.dataset.id)}"
    /* the table: built when the channels change, its values updated in place so ticks aren't lost */
    "function rows(){const k=M.channels.map(c=>c.id).join();"
    "if(k!==ids){ids=k;$('t').innerHTML=M.channels.map((c,i)=>`<tr><td><input type=checkbox data-id='${e(c.id)}' ${sel.includes(c.id)?'checked':''}>"
    "<td>${e(c.name)} <span class=dim>${e(c.id)}</span><td class=v id='v${i}'><td>${e(c.unit)}<td class=dim>${e(c.source)}<span id='g${i}'></span>`).join('')}"
    "M.channels.forEach((c,i)=>{$('v'+i).textContent=fmt(c);$('g'+i).textContent=c.live?'':' (off)'})}"
    /* a card per ticked reading: title, a legend (now, and min, max and average over the span), the chart */
    "function cards(){const box=$('charts'),want=sel.filter(id=>M.channels.some(c=>c.id===id));"
    "[...box.children].forEach(d=>{if(!want.includes(d.dataset.id))d.remove()});"
    "want.forEach((id,i)=>{let d=[...box.children].find(x=>x.dataset.id===id);const c=M.channels.find(c=>c.id===id);"
    "if(!d){d=document.createElement('div');d.className='card';d.dataset.id=id;"
    "d.innerHTML=`<b></b> <span class=dim></span><div class=lg><i></i>Now <b class=now></b><span class=st></span></div><svg viewBox='0 0 600 150'></svg>`;"
    "const s=d.querySelector('svg');s.addEventListener('pointermove',ev=>point(ev,s));s.addEventListener('pointerdown',ev=>point(ev,s));"
    "s.addEventListener('pointerleave',()=>{hov=null;mark()});box.appendChild(d);setTimeout(hist,50)}"
    "d.dataset.col=C[i%C.length];d.querySelector('b').textContent=c.name;d.querySelector('.dim').textContent=c.source;"
    "d.querySelector('.lg i').style.background=d.dataset.col;d.querySelector('.now').textContent=fmt(c)+' '+c.unit})}"
    "function lbl(s){return s>=3600?s/3600+' h':s/60+' min'}"
    "function draw(d,p){const svg=d.querySelector('svg'),col=d.dataset.col,c=ch(d),dec=c?c.decimals:2,u=c&&c.unit?' '+c.unit:'';d._p=p;"
    "if(!p.length){d.querySelector('.st').textContent='';svg.innerHTML=`<text x=300 y=80 text-anchor=middle class=ax>No readings in this span yet</text>`;return}"
    "const mn=Math.min(...p.map(q=>q[1])),mx=Math.max(...p.map(q=>q[3])),av=p.reduce((a,q)=>a+q[2],0)/p.length;"
    "d.querySelector('.st').textContent=`   Min ${mn.toFixed(dec)}${u}   Max ${mx.toFixed(dec)}${u}   Avg ${av.toFixed(dec)}${u}`;"
    "let lo=mn,hi=mx;if(hi-lo<1e-6){hi+=1;lo-=1}const pd=(hi-lo)*.08;lo-=pd;hi+=pd;"
    "const X=ms=>(W*(1+ms/(span*1000))).toFixed(1),Y=v=>(T+(H-T-B)*(1-(v-lo)/(hi-lo))).toFixed(1);d._X=X;d._Y=Y;let g='';"
    "for(let k=0;k<=3;k++){const v=lo+(hi-lo)*k/3,y=Y(v);g+=`<line x1=0 x2=${W} y1=${y} y2=${y} stroke='#ddd'/><text x=4 y=${y-3} class=ax>${+v.toPrecision(4)}</text>`}"
    "const band=p.map(q=>X(q[0])+','+Y(q[3])).join(' ')+' '+p.slice().reverse().map(q=>X(q[0])+','+Y(q[1])).join(' ');"
    "const line=p.map(q=>X(q[0])+','+Y(q[2])).join(' ');"
    "svg.innerHTML=g+`<polygon points='${band}' fill='${col}' opacity=.15 /><polyline points='${line}' fill=none stroke='${col}' stroke-width=2 />"
    "<text x=4 y=${H-4} class=ax>${lbl(span)} ago</text><text x=${W-4} y=${H-4} class=ax text-anchor=end>now</text>"
    "<g class=xh style='display:none'><line y1=${T} y2=${H-B} stroke='#333' stroke-dasharray='3 3'/><circle r=4 fill='${col}' stroke='#fff' stroke-width=1.5 /></g>`}"
    /* the shared tooltip: one moment, read on every chart */
    "function point(ev,s){const r=s.getBoundingClientRect();hov={ms:Math.min(0,((ev.clientX-r.left)/r.width-1)*span*1000),x:ev.clientX,y:ev.clientY};mark()}"
    "function near(p,ms){let b=null,bd=1e18;for(const q of p){const k=Math.abs(q[0]-ms);if(k<bd){bd=k;b=q}}return bd<=span*25?b:null}"
    "function mark(){const tip=$('tip');if(!hov){tip.style.display='none';document.querySelectorAll('.xh').forEach(g=>g.style.display='none');return}"
    "let out='';for(const d of $('charts').children){const g=d.querySelector('.xh');if(!d._p||!d._X||!g)continue;"
    "const c=ch(d),dec=c?c.decimals:2,u=c&&c.unit?' '+e(c.unit):'',q=near(d._p,hov.ms),x=d._X(hov.ms),ln=g.querySelector('line'),dot=g.querySelector('circle');"
    "g.style.display='';ln.setAttribute('x1',x);ln.setAttribute('x2',x);"
    "if(q){dot.setAttribute('cx',x);dot.setAttribute('cy',d._Y(q[2]));dot.style.display=''}else dot.style.display='none';"
    "out+=`<div><i style='background:${d.dataset.col}'></i>${e(c?c.name:d.dataset.id)} <b>${q?q[2].toFixed(dec)+u:'--'}</b>`+"
    "(q&&q[3]-q[1]>Math.pow(10,-dec)?` <span class=dim>(${q[1].toFixed(dec)} to ${q[3].toFixed(dec)})</span>`:'')+'</div>'}"
    "if(!out){tip.style.display='none';return}"
    "tip.innerHTML=`<div class=dim>${new Date(Date.now()+hov.ms).toLocaleTimeString()}</div>`+out;tip.style.display='block';"
    "const tw=tip.offsetWidth,th=tip.offsetHeight;let l=hov.x+16,t=hov.y+16;if(l+tw>innerWidth-8)l=hov.x-16-tw;if(t+th>innerHeight-8)t=hov.y-16-th;"
    "tip.style.left=Math.max(8,l)+'px';tip.style.top=Math.max(8,t)+'px'}"
    "async function hist(){if(busy){again=true;return}busy=true;try{for(const d of [...$('charts').children]){"
    "const h=await(await fetch('/api/history?ch='+encodeURIComponent(d.dataset.id)+'&s='+span)).json();draw(d,h.points)}}catch(x){}"
    "busy=false;mark();if(again){again=false;hist()}}"
    "$('t').addEventListener('change',ev=>{const id=ev.target.dataset.id;if(!id)return;sel=sel.filter(x=>x!==id);"
    "if(ev.target.checked)sel.push(id);save();cards()});"
    "$('span').addEventListener('change',ev=>{span=+ev.target.value;save();hist()});"
    "async function f(){try{M=await(await fetch('/api/metrics')).json();"
    "$('sys').textContent='Up '+Math.floor(M.uptime_s/60)+' min \\u00b7 CPU '+M.cpu.join('% / ')+'% \\u00b7 PSRAM free '+(M.psram_free/1048576).toFixed(1)+' MB';"
    "rows();cards()}catch(x){}}"
    "f();setInterval(f,2000);setInterval(hist,5000)</script>";

/* ---- / : the readings, refreshed every two seconds ------------------------------------------ */
static esp_err_t h_index(httpd_req_t *r)
{
    s_requests++;
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, "<!doctype html><html><head><meta charset=utf-8><title>Bench OS</title>");
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header>Bench OS &middot; Web Sharing</header><main>");
    if (s_files) httpd_resp_sendstr_chunk(r, s_upload ? "<p><a href='/files/'>Browse the microSD card, or add files to it</a></p>"
                                                      : "<p><a href='/files/'>Browse the microSD card</a></p>");
    if (s_metrics) httpd_resp_sendstr_chunk(r, READINGS);
    if (!s_files && !s_metrics) httpd_resp_sendstr_chunk(r, "<p>Nothing is shared.</p>");
    httpd_resp_sendstr_chunk(r, "</main></body></html>");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /api/metrics, /api/history -------------------------------------------------------------- */
static esp_err_t h_metrics(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    plat_usage_t u;
    plat_usage(&u);
    char b[480], s1[80], s2[80], s3[40], s4[40];
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    snprintf(b, sizeof b, "{\"device\":\"Bench OS\",\"uptime_s\":%lu,\"cpu\":[%d,%d],\"internal_free\":%u,\"psram_free\":%u,\"channels\":[",
             (unsigned long)u.uptime_s, u.cpu[0], u.cpu[1], (unsigned)u.int_free, (unsigned)u.ps_free);
    httpd_resp_sendstr_chunk(r, b);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    int n = tsdb_count();
    bool first = true;
    for (int i = 0; i < n; i++) {
        tsdb_info_t in;
        if (!tsdb_info(i, &in)) continue;
        float v;
        uint32_t t;
        bool have = tsdb_last(i, &v, &t);
        json_str(s1, sizeof s1, in.id); json_str(s2, sizeof s2, in.name); json_str(s3, sizeof s3, in.unit); json_str(s4, sizeof s4, in.source);
        char val[32] = "null", age[16] = "null";
        if (have && v == v) { snprintf(val, sizeof val, "%.*f", in.decimals + 1, (double)v); snprintf(age, sizeof age, "%lu", (unsigned long)(now - t)); }
        snprintf(b, sizeof b, "%s{\"id\":%s,\"name\":%s,\"unit\":%s,\"source\":%s,\"decimals\":%d,\"live\":%s,\"value\":%s,\"age_ms\":%s}",
                 first ? "" : ",", s1, s2, s3, s4, in.decimals, in.live ? "true" : "false", val, age);
        httpd_resp_sendstr_chunk(r, b);
        first = false;
    }
    httpd_resp_sendstr_chunk(r, "]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}
static esp_err_t h_history(httpd_req_t *r)
{
    s_requests++;
    if (!s_metrics) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Readings aren't shared");
    char q[96], id[40] = "", sv[12] = "600";
    if (httpd_req_get_url_query_str(r, q, sizeof q) == ESP_OK) {
        httpd_query_key_value(q, "ch", id, sizeof id);
        httpd_query_key_value(q, "s", sv, sizeof sv);
    }
    int ch = tsdb_find(id);
    if (ch < 0) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No such channel (see /api/metrics for ids)");
    int secs = atoi(sv);
    if (secs < 1) secs = 600;
    if (secs > 86400) secs = 86400;
    enum { MAXP = 400 };
    tsdb_pt_t *pts = heap_caps_malloc(MAXP * sizeof *pts, MALLOC_CAP_SPIRAM);
    if (!pts) return httpd_resp_send_500(r);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000), from = now > (uint32_t)secs * 1000 ? now - (uint32_t)secs * 1000 : 0;
    int n = tsdb_query(ch, from, now, MAXP, pts);
    httpd_resp_set_type(r, "application/json; charset=utf-8");
    httpd_resp_set_hdr(r, "Access-Control-Allow-Origin", "*");
    char b[128], js[48];
    json_str(js, sizeof js, id);
    snprintf(b, sizeof b, "{\"id\":%s,\"seconds\":%d,\"points\":[", js, secs);
    httpd_resp_sendstr_chunk(r, b);
    for (int i = 0; i < n; i++) {
        snprintf(b, sizeof b, "%s[%ld,%.4g,%.4g,%.4g]", i ? "," : "", -(long)(now - pts[i].t), (double)pts[i].min, (double)pts[i].avg, (double)pts[i].max);
        httpd_resp_sendstr_chunk(r, b);
    }
    heap_caps_free(pts);
    httpd_resp_sendstr_chunk(r, "],\"columns\":[\"ms_ago\",\"min\",\"avg\",\"max\"]}");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- /files/... : the card, read only --------------------------------------------------------- */
static esp_err_t h_files(httpd_req_t *r)
{
    s_requests++;
    if (!s_files) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "The card isn't shared");
    if (!plat_volume_present("/sd")) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "No card in the Tab5");
    char rel[200];
    snprintf(rel, sizeof rel, "%s", r->uri + strlen("/files"));
    url_dec(rel);
    if (!rel[0]) strcpy(rel, "/");
    if (strstr(rel, "/..") || strstr(rel, "\\")) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Bad path");
    char path[220];
    snprintf(path, sizeof path, "/sd%s", rel);
    size_t pl = strlen(path);
    if (pl > 4 && path[pl - 1] == '/') path[pl - 1] = 0;          /* /sd/logs/ -> /sd/logs (but keep /sd/) */
    struct stat st;
    if (stat(path, &st) != 0) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Not found");
    if (S_ISREG(st.st_mode)) {
        FILE *f = fopen(path, "rb");
        if (!f) return httpd_resp_send_500(r);
        httpd_resp_set_type(r, mime(path));
        enum { CH = 16 * 1024 };
        char *buf = heap_caps_malloc(CH, MALLOC_CAP_SPIRAM);
        if (!buf) { fclose(f); return httpd_resp_send_500(r); }
        size_t k;
        esp_err_t e = ESP_OK;
        while ((k = fread(buf, 1, CH, f)) > 0) if ((e = httpd_resp_send_chunk(r, buf, (ssize_t)k)) != ESP_OK) break;
        fclose(f);
        heap_caps_free(buf);
        return e == ESP_OK ? httpd_resp_send_chunk(r, NULL, 0) : e;
    }
    DIR *d = opendir(path);
    if (!d) return httpd_resp_send_500(r);
    if (rel[strlen(rel) - 1] != '/') {                             /* a folder: its links need the slash */
        char loc[240];
        url_esc(loc, sizeof loc, rel);
        strlcat(loc, "/", sizeof loc);
        char full[260];
        snprintf(full, sizeof full, "/files%s", loc);
        closedir(d);
        httpd_resp_set_status(r, "301 Moved Permanently");
        httpd_resp_set_hdr(r, "Location", full);
        return httpd_resp_send(r, NULL, 0);
    }
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, "<!doctype html><html><head><meta charset=utf-8><title>microSD</title>");
    httpd_resp_sendstr_chunk(r, STYLE);
    httpd_resp_sendstr_chunk(r, "</head><body><header><a href='/'>Bench OS</a> &middot; microSD");
    html_esc(r, rel);
    httpd_resp_sendstr_chunk(r, "</header><main><table><thead><tr><th>Name<th>Size</tr></thead><tbody>");
    if (strcmp(rel, "/")) httpd_resp_sendstr_chunk(r, "<tr><td><a href='../'>Up one folder</a><td></tr>");
    struct dirent *de;
    char line[512], href[300], child[480];
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        snprintf(child, sizeof child, "%s/%s", path, de->d_name);
        struct stat cs;
        bool dir = stat(child, &cs) == 0 && S_ISDIR(cs.st_mode);
        url_esc(href, sizeof href, de->d_name);
        snprintf(line, sizeof line, "<tr><td><a href='%s%s'>", href, dir ? "/" : "");
        httpd_resp_sendstr_chunk(r, line);
        html_esc(r, de->d_name);
        if (dir) snprintf(line, sizeof line, "/</a><td class=dim>folder</tr>");
        else if (cs.st_size >= 1048576) snprintf(line, sizeof line, "</a><td class=v>%.1f MB</tr>", cs.st_size / 1048576.0);
        else snprintf(line, sizeof line, "</a><td class=v>%ld K</tr>", (long)((cs.st_size + 1023) / 1024));
        httpd_resp_sendstr_chunk(r, line);
    }
    closedir(d);
    httpd_resp_sendstr_chunk(r, "</tbody></table>");
    if (s_upload) httpd_resp_sendstr_chunk(r, UPLOAD_FORM);
    httpd_resp_sendstr_chunk(r, "</main></body></html>");
    return httpd_resp_sendstr_chunk(r, NULL);
}

/* ---- POST /upload/PATH : a new file on the card, when the Tab5 allows it ------------------------- */
static esp_err_t refuse(httpd_req_t *r, const char *status, const char *msg)
{
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(r, msg);
}
static esp_err_t h_upload(httpd_req_t *r)
{
    s_requests++;
    if (!s_files || !s_upload) return refuse(r, "403 Forbidden", "Uploads are turned off (Web Sharing, on the Tab5).");
    if (!plat_volume_present("/sd")) return refuse(r, "404 Not Found", "No card in the Tab5.");
    char rel[200];
    snprintf(rel, sizeof rel, "%s", r->uri + strlen("/upload"));
    url_dec(rel);
    const char *name = strrchr(rel, '/');
    if (rel[0] != '/' || !name || !name[1] || name[1] == '.' || strstr(rel, "/..") || strchr(rel, '\\') || strchr(rel, ':'))
        return refuse(r, "400 Bad Request", "That name can't be used.");
    char path[220], dir[220];
    snprintf(path, sizeof path, "/sd%s", rel);
    snprintf(dir, sizeof dir, "%.*s", (int)(strrchr(path, '/') - path), path);
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return refuse(r, "404 Not Found", "That folder isn't on the card.");
    if (stat(path, &st) == 0) return refuse(r, "409 Conflict", "A file with that name is already there.");
    uint64_t total, free_b;
    if (plat_volume_space("/sd", &total, &free_b) && (uint64_t)r->content_len + 262144 > free_b) return refuse(r, "507 Insufficient Storage", "The card is too full.");
    char part[232];
    snprintf(part, sizeof part, "%s.part", path);                  /* renamed once it's all there */
    FILE *f = fopen(part, "wb");
    enum { CH = 16 * 1024 };
    char *buf = heap_caps_malloc(CH, MALLOC_CAP_SPIRAM);
    if (!f || !buf) { if (f) { fclose(f); remove(part); } heap_caps_free(buf); return refuse(r, "500 Internal Server Error", "The file couldn't be made."); }
    size_t left = r->content_len;
    int timeouts = 0;
    bool ok = true;
    while (left > 0) {
        int k = httpd_req_recv(r, buf, left < CH ? left : CH);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
        if (k <= 0 || fwrite(buf, 1, (size_t)k, f) != (size_t)k) { ok = false; break; }
        timeouts = 0;
        left -= (size_t)k;
    }
    heap_caps_free(buf);
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(part, path) != 0) { remove(part); return refuse(r, "500 Internal Server Error", "The upload didn't finish."); }
    return httpd_resp_sendstr(r, "OK");
}

/* ---- control --------------------------------------------------------------------------------- */
bool plat_web_start(bool files, bool metrics, char *err, size_t n)
{
    s_files = files;
    s_metrics = metrics;
    if (s_srv) return true;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    memset(hs.pass, 0, sizeof hs.pass);
    if (ws.state != PW_CONNECTED && !hs.on) { snprintf(err, n, "Join a Wi-Fi network (the Network control panel), or share on the Tab5's own network."); return false; }
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();       /* every interface: the joined network and the hotspot */
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.max_open_sockets = 4;
    c.lru_purge_enable = true;
    c.stack_size = 6144;
    c.core_id = 0;
    c.task_priority = 3;
    if (httpd_start(&s_srv, &c) != ESP_OK) { s_srv = NULL; snprintf(err, n, "The web server couldn't start."); return false; }
    static const httpd_uri_t U[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_index },
        { .uri = "/api/metrics", .method = HTTP_GET, .handler = h_metrics },
        { .uri = "/api/history", .method = HTTP_GET, .handler = h_history },
        { .uri = "/files*", .method = HTTP_GET, .handler = h_files },
        { .uri = "/upload*", .method = HTTP_POST, .handler = h_upload },
    };
    for (size_t i = 0; i < sizeof U / sizeof U[0]; i++) httpd_register_uri_handler(s_srv, &U[i]);
    return true;
}
void plat_web_allow_upload(bool on) { s_upload = on; }
void plat_web_stop(void)
{
    if (s_srv) httpd_stop(s_srv);
    s_srv = NULL;
}
void plat_web_status(plat_web_status_t *s)
{
    memset(s, 0, sizeof *s);
    s->running = s_srv != NULL;
    s->files = s_files;
    s->metrics = s_metrics;
    s->requests = s_requests;
    plat_wifi_status_t ws;
    plat_wifi_status(&ws);
    if (ws.state == PW_CONNECTED) snprintf(s->ip, sizeof s->ip, "%s", ws.ip);
    plat_hotspot_t hs;
    plat_hotspot_status(&hs);
    memset(hs.pass, 0, sizeof hs.pass);
    snprintf(s->hotspot_ip, sizeof s->hotspot_ip, "%s", hs.ip);
}
