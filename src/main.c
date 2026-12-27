// VitaSnap: a read-only photo/video gallery served from the Vita over Wi-Fi.
//
// Security design (see SECURITY.md):
//  - Never connects out. It only answers requests on your own network.
//  - Refuses any device that is not on the Vita's own Wi-Fi network.
//  - A random 6-digit PIN shown on the Vita screen is needed to get in.
//    The PIN works once, then a new one is made.
//  - After 5 wrong tries it locks for 60 seconds, then twice as long each time
//    (up to 16 minutes); after 10 wrong tries it changes the PIN.
//  - A request must be addressed to the Vita's own address, so a website cannot
//    reach it under another name through your browser.
//  - The browser never sends a file path. Files are listed by us and
//    addressed by number (/f/3), so no other file can be asked for.
//  - Only GET is answered. Nothing can be changed or deleted.
//  - Only its own small previews are written to disk, and no log is kept.
#define _GNU_SOURCE
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/rng.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/sysmodule.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/ctrl.h>
#include <psp2/rtc.h>
#include <psp2/display.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include <strings.h>
#include "debugScreen.h"
#include "qr.h"
#include "ui.h"
#include "video.h"
#include "cache.h"
#include "thumb.h"

#define PORT 8080
#define MAX_FILES 400
#define MAX_SESSIONS 4
#define TOKEN_LEN 32
#define printf psvDebugScreenPrintf

typedef struct {
	char path[200];
	char name[64];
	unsigned long long size;
	unsigned long long when;
	int is_video;
	int seconds; // video length, -1 if unknown
} Item;

static Item *items;
static int n_items;

// ---------- security state ----------

static char pin[7];
static char sessions[MAX_SESSIONS][TOKEN_LEN + 1];
static int next_session;
static int n_logins;
static int fails;           // wrong PINs since the PIN was made
static int fails_in_row;    // wrong PINs since the last lock
static uint64_t locked_until;
static uint32_t my_ip, my_mask;
static char my_host[40];    // "address:port", what a browser must be asking for
static int locks;           // how many times in a row the page has locked

// Without good random numbers nothing here is safe, so the app stops.

static void random_bytes(void *p, int n) { if (sceKernelGetRandomNumber(p, n) < 0) sceKernelExitProcess(1); }

static void new_pin(void) {
	uint32_t r;
	do { random_bytes(&r, sizeof(r)); } while (r >= 4000000000u); // avoid bias
	snprintf(pin, sizeof(pin), "%06u", (unsigned)(r % 1000000u));
	fails = 0;
	fails_in_row = 0;
}

static void new_token(char *out) {
	unsigned char b[TOKEN_LEN / 2];
	random_bytes(b, sizeof(b));
	for (int i = 0; i < (int)sizeof(b); i++) sprintf(out + i * 2, "%02x", b[i]);
}

static int same_text(const char *a, const char *b, int n) { // does not stop early
	int diff = 0;
	for (int i = 0; i < n; i++) diff |= a[i] ^ b[i];
	return diff == 0;
}

static void lock_everything(void) { // new PIN, everyone logged out
	memset(sessions, 0, sizeof(sessions));
	n_logins = 0;
	locked_until = 0; // whoever holds the Vita can always get back in
	locks = 0;
	new_pin();
}

// ---------- finding files ----------

static const char *ext_of(const char *name) {
	const char *d = strrchr(name, '.');
	return d ? d : "";
}

static int kind_of(const char *name) { // 0 = skip, 1 = picture, 2 = video
	const char *e = ext_of(name);
	if (!strcasecmp(e, ".png") || !strcasecmp(e, ".jpg") || !strcasecmp(e, ".jpeg")) return 1;
	if (!strcasecmp(e, ".mp4")) return 2;
	return 0;
}

static unsigned long long date_number(const SceDateTime *t) {
	return ((((unsigned long long)t->year * 100 + t->month) * 100 + t->day) * 100 + t->hour) * 10000ULL
		+ t->minute * 100 + t->second;
}

// An MP4 is a list of labelled boxes: 4 bytes size, 4 bytes name, contents.
// The length of the video is written in the box "moov" > "mvhd".
static unsigned long long big_number(const unsigned char *p, int bytes) {
	unsigned long long v = 0;
	while (bytes--) v = v << 8 | *p++;
	return v;
}

static int video_seconds(const char *path) {
	SceUID f = sceIoOpen(path, SCE_O_RDONLY, 0);
	if (f < 0) return -1;
	long long at = 0, end = (long long)sceIoLseek(f, 0, SCE_SEEK_END);
	int result = -1;
	for (int boxes = 0; boxes < 64 && at + 8 <= end; boxes++) { // a damaged file cannot loop for ever
		unsigned char h[40];
		memset(h, 0, sizeof(h));
		sceIoLseek(f, at, SCE_SEEK_SET);
		if (sceIoRead(f, h, 16) < 8) break;
		unsigned long long size = big_number(h, 4);
		int head = 8;
		if (size == 1) { size = big_number(h + 8, 8); head = 16; } // large box
		if (size == 0) size = (unsigned long long)(end - at);    // runs to the end
		if (size < (unsigned)head || size > (unsigned long long)(end - at)) break;
		if (!memcmp(h + 4, "moov", 4)) { end = at + (long long)size; at += head; continue; } // look inside
		if (!memcmp(h + 4, "mvhd", 4)) {
			sceIoLseek(f, at + head, SCE_SEEK_SET);
			if (sceIoRead(f, h, 32) >= 20) {
				int wide = h[0] == 1;
				unsigned long long scale = big_number(h + (wide ? 20 : 12), 4);
				unsigned long long length = big_number(h + (wide ? 24 : 16), wide ? 8 : 4);
				if (scale && length / scale < 360000) result = (int)((length + scale / 2) / scale);
			}
			break;
		}
		at += (long long)size;
	}
	sceIoClose(f);
	return result;
}

// File times are stored in UTC; show them in the Vita's own time zone.
static SceDateTime local_time(const SceDateTime *utc) {
	SceRtcTick u, l;
	SceDateTime out;
	if (sceRtcGetTick(utc, &u) < 0 || sceRtcConvertUtcToLocalTime(&u, &l) < 0 || sceRtcSetTick(&out, &l) < 0) return *utc;
	return out;
}

static void scan_dir(const char *dir, int depth) {
	SceUID d = sceIoDopen(dir);
	if (d < 0) return;
	SceIoDirent e;
	memset(&e, 0, sizeof(e));
	int errors = 0, r;
	for (;;) {
		r = sceIoDread(d, &e);
		if (r == 0) break;                        // normal end of the folder
		if (r < 0) { if (++errors > 8) break; memset(&e, 0, sizeof(e)); continue; } // skip an entry the Vita cannot read
		// Do not trust the entry's own "is folder" flag: just try to open it as a folder.
		if (strcmp(e.d_name, ".") && strcmp(e.d_name, "..")) {
			char full[200];
			snprintf(full, sizeof(full), "%s/%s", dir, e.d_name);
			int k = kind_of(e.d_name);
			if (k) {
				SceIoStat st;
				memset(&st, 0, sizeof(st));
				sceIoGetstat(full, &st);
				SceDateTime t = local_time(&st.st_mtime);
				unsigned long long when = date_number(&t);
				// The list is full: the new file takes the oldest one's place, if it is newer.
				Item *it = NULL;
				if (n_items < MAX_FILES) it = &items[n_items++];
				else {
					Item *oldest = &items[0];
					for (int i = 1; i < n_items; i++)
						if (items[i].when < oldest->when) oldest = &items[i];
					if (when > oldest->when) it = oldest;
				}
				if (it) {
					snprintf(it->path, sizeof(it->path), "%s", full);
					snprintf(it->name, sizeof(it->name), "%s", e.d_name);
					it->size = st.st_size;
					it->when = when;
					it->is_video = (k == 2);
				}
			} else if (depth < 4) {
				scan_dir(full, depth + 1);
			}
		}
		memset(&e, 0, sizeof(e));
	}
	sceIoDclose(d);
}

static int newest_first(const void *a, const void *b) {
	const Item *x = a, *y = b;
	if (x->when == y->when) return strcmp(y->name, x->name);
	return x->when < y->when ? 1 : -1;
}

static void rescan(void) {
	n_items = 0;
	scan_dir("ux0:/picture", 0);
	qsort(items, n_items, sizeof(Item), newest_first);

	for (int i = 0; i < n_items; i++) // only for the files that are shown
		items[i].seconds = items[i].is_video ? video_seconds(items[i].path) : -1;

	// Saved previews of files that are no longer shown are removed.
	static uint64_t keys[MAX_FILES];
	for (int i = 0; i < n_items; i++) keys[i] = cache_key(items[i].path, items[i].size, items[i].when);
	cache_prune(keys, n_items);
}

// ---------- sending ----------

// One of two small scripts: it hides the top bar while you scroll down and moves the
// photo view (grow, slide, shrink). The browser is told
// to run exactly this text and nothing else, so changing it means new hash below.
#define NAV_SCRIPT "(function(){var n=document.querySelector('nav'),y=0;addEventListener('scroll',function(){var m=document.documentElement.scrollHeight-innerHeight,c=Math.max(0,Math.min(scrollY,m));if(Math.abs(c-y)<6)return;n.classList.toggle('away',c>y&&c>60);y=c},{passive:true})})();(function(){var d=document,busy=0,calm=matchMedia('(prefers-reduced-motion:reduce)').matches,ease='cubic-bezier(.2,.8,.2,1)';function view(r){return r.nextElementSibling}function media(r){return view(r).querySelector('.m')}function hush(r){var v=media(r);if(v.tagName=='VIDEO')v.pause()}function dress(r){var v=media(r);if(v.tagName=='VIDEO'&&!v.getAttribute('poster')){v.poster='/t/'+r.id.slice(1);v.style.objectFit='cover';v.onplay=function(){v.style.objectFit=''}}}function tile(r){var l=d.querySelector('.t label[for='+r.id+']');if(!l)return null;var b=l.parentNode.getBoundingClientRect();return b.width&&b.bottom>0&&b.top<innerHeight?b:null}function over(m,b){var a=m.getBoundingClientRect(),s=Math.max(b.width/a.width,b.height/a.height),x=(a.width-b.width/s)/2,y=(a.height-b.height/s)/2;return{transform:'translate('+(b.left+b.width/2-a.left-a.width/2)+'px,'+(b.top+b.height/2-a.top-a.height/2)+'px) scale('+s+')',clipPath:'inset('+y+'px '+x+'px round '+4/s+'px)'}}var full={transform:'none',clipPath:'inset(0px 0px round 8px)'},small={transform:'scale(.85)',opacity:0};function parts(o){return o.querySelectorAll('.oh,.s,.ob')}function open(r){r.checked=true;dress(r);if(calm)return;var o=view(r),m=media(r),b=tile(r),p=o.querySelector('.ph');p.classList.add('bare');setTimeout(function(){p.classList.remove('bare')},240);o.animate([{backgroundColor:'transparent'},{backgroundColor:'#000'}],320);parts(o).forEach(function(e){e.animate([{opacity:0,offset:0}],420)});m.animate(b?[over(m,b),full]:[small,{transform:'none',opacity:1}],{duration:320,easing:ease})}function step(r,side){r.checked=true;dress(r);if(calm)return;media(r).animate([{transform:'translateX('+side*55+'%)',opacity:0},{transform:'none',opacity:1}],{duration:320,easing:ease})}function mark(r){var l=d.querySelector('.t label[for='+r.id+']');if(!l)return;var t=l.parentNode;t.classList.remove('last');void t.offsetWidth;t.classList.add('last');setTimeout(function(){t.classList.remove('last')},1500)}var zm=null,zx=0,zy=0,tap=0,px=0,py=0,held=0,moved=0,Z=2.5;function place(ease2){zm.style.transition=ease2&&!calm?'transform .25s ease':'none';zm.style.transform='translate('+zx+'px,'+zy+'px) scale('+Z+')'}function unzoom(){if(!zm)return;zm.style.transition='none';zm.style.transform='';zm.parentNode.classList.remove('bare');zm=null;held=0}function lim(v,size){var m=size*(Z-1)/2;return Math.max(-m,Math.min(m,v))}function zoom(m,x,y){sm=null;var a=m.getBoundingClientRect();if(zm){var z=zm;z.style.transition=calm?'none':'transform .25s ease';z.style.transform='';z.parentNode.classList.remove('bare');zm=null;return}zm=m;zx=lim((a.left+a.width/2-x)*(Z-1),a.width);zy=lim((a.top+a.height/2-y)*(Z-1),a.height);m.parentNode.classList.add('bare');place(1)}d.addEventListener('pointerdown',function(e){moved=0;px=e.clientX;py=e.clientY;if(zm&&e.target==zm){held=1;e.preventDefault()}});d.addEventListener('pointermove',function(e){var mx=e.clientX-px,my=e.clientY-py;if(Math.abs(mx)+Math.abs(my)>8)moved=1;if(!held||!zm||!moved)return;px=e.clientX;py=e.clientY;zx=lim(zx+mx,zm.offsetWidth);zy=lim(zy+my,zm.offsetHeight);place(0)});d.addEventListener('pointerup',function(){held=0});d.addEventListener('pointercancel',function(){held=0});d.addEventListener('pointerup',function(e){var m=e.target;if(!e.isPrimary||e.button>0||m.tagName!='IMG'||!m.classList.contains('m'))return;var now=Date.now();if(moved){tap=0;return}if(now-tap<350){tap=0;zoom(m,e.clientX,e.clientY)}else tap=now});function shut(r){var x=d.getElementById('x');hush(r);unzoom();if(calm){x.checked=true;mark(r);return}var o=view(r),m=media(r),b=tile(r),p=o.querySelector('.ph'),how={duration:280,easing:ease,fill:'forwards'},run=[];busy=1;p.classList.add('bare');run.push(o.animate([{backgroundColor:'#000'},{backgroundColor:'transparent'}],how));parts(o).forEach(function(e){run.push(e.animate([{opacity:0}],{duration:180,fill:'forwards'}))});run.push(m.animate(b?[full,over(m,b)]:[{transform:'none',opacity:1},small],how));setTimeout(function(){x.checked=true;run.forEach(function(a){a.cancel()});p.classList.remove('bare');busy=0;mark(r)},290)}var sx,sy,dx=0,sm=null;function drop(){if(!sm)return;var m=sm,was=m.style.transform;sm=null;m.style.transform='';if(was&&!calm)m.animate([{transform:was},{transform:'none'}],{duration:220,easing:ease})}d.addEventListener('touchstart',function(e){drop();var o=e.target.closest('.o');dx=0;if(!o||busy||zm||e.touches.length>1||(window.visualViewport&&visualViewport.scale>1.01))return;var t=e.touches[0],m=o.querySelector('.m');if(m.tagName=='VIDEO'&&e.target==m&&t.clientY>m.getBoundingClientRect().bottom-64)return;sm=m;sx=t.clientX;sy=t.clientY},{passive:true});d.addEventListener('touchmove',function(e){if(!sm)return;if(e.touches.length>1){drop();return}var t=e.touches[0],x=t.clientX-sx,y=t.clientY-sy;dx=Math.abs(x)>Math.abs(y)?x:0;sm.style.transform=dx?'translateX('+dx+'px)':''},{passive:true});d.addEventListener('touchend',function(){if(!sm)return;var o=sm.closest('.o'),a=o.querySelectorAll('.ob .rb'),n=a[dx<0?1:0];if(Math.abs(dx)>60&&n.tagName=='LABEL'){sm.style.transform='';sm=null;n.click()}else drop()});d.addEventListener('touchcancel',drop);var gone=[];addEventListener('pageshow',function(){gone.forEach(function(a){a.cancel()});gone=[]});d.addEventListener('keydown',function(e){var cur=d.querySelector('input[name=o]:checked');if(!cur||cur.id=='x'||e.altKey||e.ctrlKey||e.metaKey)return;var k=e.key,a=view(cur).querySelectorAll('.ob .rb'),n;if(k=='Escape')n=view(cur).querySelector('.oh .rb');else if(k=='ArrowLeft')n=a[0];else if(k=='ArrowRight')n=a[1];else return;if(e.target.tagName=='VIDEO'&&k!='Escape')return;e.preventDefault();if(n.tagName=='LABEL')n.click()});d.addEventListener('click',function(e){if(e.target.closest('a.out')&&!calm){e.preventDefault();[].forEach.call(d.querySelectorAll('nav div,.out,body>:not(nav)'),function(x){gone.push(x.animate([{opacity:0}],{duration:240,fill:'forwards'}))});setTimeout(function(){location.assign('/logout')},250);return}var l=e.target.closest('label');if(!l)return;var f=l.htmlFor;if(f!='x'&&f.charAt(0)!='o')return;e.preventDefault();if(busy)return;var cur=d.querySelector('input[name=o]:checked'),next=d.getElementById(f);if(f=='x')shut(cur);else if(cur.id=='x')open(next);else{unzoom();hush(cur);step(next,+f.slice(1)>+cur.id.slice(1)?1:-1)}})})()"
#define NAV_SCRIPT_HASH "sha256-193lDqpjuavWb1eerx5ZAz749ZnkLZ8cICyMaxJHfkY="
// And on the sign-in page: shows three dots in the button, then signs in.
#define GO_SCRIPT "(function(){var f=document.forms[0];f.onsubmit=function(e){e.preventDefault();if(f.className)return;if(document.activeElement)document.activeElement.blur();f.className='busy';setTimeout(function(){f.className='busy go'},450);setTimeout(function(){f.submit()},800)};onpageshow=function(){f.className=''}})();(function(){var f=document.forms[0],i=f.getAttribute('data-i');if(!i||!f.animate||matchMedia('(prefers-reduced-motion:reduce)').matches)return;var s=f.querySelector('h1 svg'),r=s.getBoundingClientRect(),cx=innerWidth/2-r.left-r.width/2,cy=innerHeight*.42-r.top-r.height/2;f.style.animation='none';function at(x,y,w,h){return 'translate('+x+'px,'+y+'px) scale('+w+','+h+')'}function lid(h){return at(cx,cy,2.6,h)}var rest=[].slice.call(document.querySelectorAll('h1 span,form>p,form>input,form>button,.k'));function later(from,time){rest.forEach(function(e){e.animate([{opacity:0,offset:0},{opacity:0,offset:from},{opacity:1,offset:Math.min(1,from+.3)}],time)})}if(i=='w'){s.animate([{transform:lid(.3),offset:0},{transform:lid(.3),offset:.08},{transform:lid(2.6),offset:.28},{transform:lid(.3),offset:.37},{transform:lid(2.6),offset:.46},{transform:lid(2.6),offset:.58,easing:'cubic-bezier(.5,0,.2,1)'},{transform:at(0,0,1,1),offset:1}],1900);later(.66,1900);return}var p=document.createElement('div');p.style.paddingTop='env(safe-area-inset-top)';document.body.appendChild(p);var top=p.offsetHeight+25-r.top-r.height/2;p.style.cssText='position:fixed;left:0;right:0;text-align:center;color:#999;font:15px ui-monospace,Menlo,monospace;pointer-events:none;opacity:0;top:'+(innerHeight*.42+60)+'px';p.textContent='Signed out';s.animate([{transform:at(cx,top,1.15,1.15),opacity:1,offset:0,easing:'cubic-bezier(.5,0,.2,1)'},{transform:lid(2.6),offset:.26},{transform:lid(2.6),offset:.4,easing:'ease-in'},{transform:lid(.3),opacity:1,offset:.52},{transform:lid(.3),opacity:1,offset:.78},{transform:lid(.3),opacity:0,offset:.86},{transform:at(0,0,1,1),opacity:0,offset:.861},{transform:at(0,0,1,1),opacity:1,offset:1}],2600);p.animate([{opacity:0,offset:0},{opacity:0,offset:.5},{opacity:1,offset:.6},{opacity:1,offset:.78},{opacity:0,offset:.86},{opacity:0,offset:1}],2600);later(.82,2600)})()"
#define GO_SCRIPT_HASH "sha256-V0Fp6fFRNoXznC3SoL9mqmx/ItaRNkkNPII+6bqeMhs="

// Sent with every answer.
#define SAFE_HEADERS \
	"Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n" \
	"X-Frame-Options: DENY\r\nCross-Origin-Resource-Policy: same-origin\r\n" \
	"Content-Security-Policy: default-src 'none'; img-src 'self'; media-src 'self'; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'; script-src '" NAV_SCRIPT_HASH "' '" GO_SCRIPT_HASH "'\r\n"

static int send_all(int c, const void *buf, int len) {
	const char *p = buf;
	while (len > 0) {
		int n = sceNetSend(c, p, len, 0);
		if (n <= 0) return -1;
		p += n;
		len -= n;
	}
	return 0;
}

static void send_page(int c, int code, const char *status, const char *type, const char *extra, const char *body) {
	char head[1200];
	int blen = (int)strlen(body);
	int n = snprintf(head, sizeof(head),
		"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n%s%sConnection: close\r\n\r\n",
		code, status, type, blen, SAFE_HEADERS, extra ? extra : "");
	if (n < (int)sizeof(head) && send_all(c, head, n) == 0) send_all(c, body, blen);
}

static const char CSS[] =
	":root{color-scheme:dark}*{box-sizing:border-box;scrollbar-width:none}::-webkit-scrollbar{display:none}"
	"body{margin:0;background:#000;color:#f4f4f4;font-family:ui-monospace,Menlo,monospace;"
	"-webkit-text-size-adjust:100%;"
	"padding-bottom:env(safe-area-inset-bottom)}a{color:#fff;text-decoration:none}"
	".w{max-width:900px;margin:0 auto}h1{margin:0;padding:20px 16px 4px;font-size:28px}"
	".s{margin:0;padding:0 16px;color:#8a8a8a;font-size:14px}"
	"nav{position:sticky;top:0;z-index:5;display:flex;flex-wrap:wrap;justify-content:center;gap:10px;background:#000;"
	"padding:calc(env(safe-area-inset-top) + 10px) 12px 8px;transition:transform .25s ease}"
	"nav.away{transform:translateY(-100%)}.ne{display:flex;justify-content:center;width:100%;height:30px}"
	/* sign out sits quietly in the top right corner */
	".out{position:absolute;right:10px;top:calc(env(safe-area-inset-top) + 7px);display:flex;align-items:center;"
	"justify-content:center;width:36px;height:36px;color:#8a8a8a}"
	"nav div{position:relative;display:flex;width:100%;max-width:340px}"
	"nav div::before{content:'';position:absolute;top:0;bottom:0;left:0;width:calc(100%/3);"
	"border-radius:999px;background:#fff;transition:transform .28s ease}"
	/* only the chosen tab shows how many there are */
	"nav small{display:none;font-size:13px;margin-left:6px;color:#777}"
	"#a:checked~nav [for=a] small,#p:checked~nav [for=p] small,#v:checked~nav [for=v] small{display:inline}"
	"nav label{position:relative;flex:1;text-align:center;white-space:nowrap;padding:8px 0;color:#8a8a8a;"
	"font-family:ui-monospace,Menlo,monospace;font-size:13px;transition:color .28s}"
	".f{position:fixed;top:0;left:0;opacity:0;pointer-events:none;width:1px;height:1px;margin:0;padding:0;border:0}"
	"#a:checked~nav [for=a],#p:checked~nav [for=p],#v:checked~nav [for=v]{color:#000}"
	"#p:checked~nav div::before{transform:translateX(100%)}#v:checked~nav div::before{transform:translateX(200%)}"
	/* a new animation name on each filter makes the grid fade in again */
	"#a:checked~.d{animation:fa .3s ease}#p:checked~.d{animation:fp .3s ease}#v:checked~.d{animation:fv .3s ease}"
	"@keyframes fa{from{opacity:0}}@keyframes fp{from{opacity:0}}@keyframes fv{from{opacity:0}}"
	"@media(prefers-reduced-motion:reduce){*{transition:none!important;animation:none!important}}"
	".list{min-height:100vh;padding-bottom:24px}"
	"#p:checked~.d:not(.hp),#p:checked~.d .iv,#v:checked~.d:not(.hv),#v:checked~.d .ip{display:none}"
	"h2{margin:18px 16px 8px;font-size:14px;font-weight:600}"
	".g{display:grid;grid-template-columns:repeat(auto-fill,minmax(112px,1fr));gap:3px;padding:0 3px}"
	".t{position:relative;aspect-ratio:1;background:#141414;overflow:hidden;border-radius:4px}"
	".o{display:none}.c{position:fixed;top:0;left:0}"
	".t>label{position:absolute;inset:0;z-index:1}"
	".t img{width:100%;height:100%;object-fit:cover;display:block}"
	".t i{position:absolute;left:6px;bottom:6px;display:flex;align-items:center;gap:5px;padding:2px 6px;"
	"border-radius:4px;background:rgba(0,0,0,.65);color:#fff;font-style:normal;font-size:11px;line-height:16px}"
	".t i::before{content:'';border-left:7px solid #fff;border-top:4px solid transparent;border-bottom:4px solid transparent}"
	"@media(min-width:700px){.g{grid-template-columns:repeat(auto-fill,minmax(180px,1fr))}}"
	".t{transition:transform .12s ease}.t:active{transform:scale(.95)}"
	/* photos "develop" one after another; only the first few of each day, to stay light */
	".t:nth-child(-n+12) img{animation:dev .8s ease both;animation-delay:calc(var(--d,0s) + var(--n,0s))}"
	"@keyframes dev{from{opacity:0;filter:brightness(2.4) saturate(0)}}"
	".t:nth-child(2){--n:.07s}.t:nth-child(3){--n:.14s}.t:nth-child(4){--n:.21s}.t:nth-child(5){--n:.28s}.t:nth-child(6){--n:.35s}"
	".t:nth-child(n+7){--n:.42s}"
	/* the photo you just closed gets the lens corners for a moment */
	".t.last::after{content:'';position:absolute;inset:5px;pointer-events:none;filter:drop-shadow(0 0 2px #000);animation:last 1.4s ease both;"
	"--w:linear-gradient(#fff,#fff);background:var(--w) 0 0/16px 2px,var(--w) 0 0/2px 16px,var(--w) 100% 0/16px 2px,"
	"var(--w) 100% 0/2px 16px,var(--w) 0 100%/16px 2px,var(--w) 0 100%/2px 16px,var(--w) 100% 100%/16px 2px,"
	"var(--w) 100% 100%/2px 16px;background-repeat:no-repeat}"
	"@keyframes last{0%{transform:scale(1.15);opacity:0}20%,70%{transform:none;opacity:1}100%{opacity:0}}"
	".btn{display:block;margin:16px;padding:15px;border-radius:12px;background:#fff;color:#000;"
	"text-align:center;font-family:inherit;font-size:17px;font-weight:600;border:0}"
	"form{max-width:340px;margin:0 auto;padding:16vh 16px 0;text-align:center}form h1,form .s{padding:0}"
	"input{display:block;width:100%;margin:20px 0 0;padding:14px;font-size:30px;text-align:center;"
	"letter-spacing:8px;background:#141414;color:#fff;border:1px solid #2c2c2c;border-radius:12px}"
	"form .btn{width:100%;margin:12px 0}.e{color:#fff;font-size:15px}input:focus{outline:2px solid #fff;outline-offset:2px}"
	/* the sign-in page fades in, and fades away before the gallery loads (the brackets stay) */
	"form>*{transition:opacity .35s ease}form.go>*{opacity:0}form{animation:in .4s ease}@keyframes in{from{opacity:0}}"
	/* the Open button: three dots while signing in */
	"form .btn{height:54px}.btn i{display:none;width:8px;height:8px;margin:0 3px;border-radius:50%;background:#000}"
	".busy .btn span{display:none}.busy .btn i{display:inline-block;animation:dot .9s ease-in-out infinite}"
	".busy .btn i:nth-of-type(2){animation-delay:.15s}.busy .btn i:nth-of-type(3){animation-delay:.3s}"
	"@keyframes dot{0%,60%,100%{opacity:.25;transform:translateY(0)}30%{opacity:1;transform:translateY(-5px)}}"
	/* sign-in page: lens, name and the four corner brackets; the lens blinks */
	".eye{transform-box:fill-box;transform-origin:center;animation:blink 3.5s infinite}"
	"@keyframes blink{0%,89%{transform:scaleY(1);animation-timing-function:ease-in}"
	"92%,93%{transform:scaleY(.08);animation-timing-function:ease-out}98.5%,100%{transform:scaleY(1)}}"
	"form h1{display:flex;align-items:center;justify-content:center;gap:10px;margin-bottom:12px;"
	"font-family:ui-monospace,Menlo,monospace;font-weight:400;font-size:26px;letter-spacing:2px}"
	".k{position:fixed;width:30px;height:30px;border:0 solid #fff;pointer-events:none}"
	".k1,.k2{top:calc(env(safe-area-inset-top) + 18px)}.k3,.k4{bottom:calc(env(safe-area-inset-bottom) + 18px)}"
	".k1,.k3{left:18px;border-left-width:3px}.k2,.k4{right:18px;border-right-width:3px}"
	".k1,.k2{border-top-width:3px}.k3,.k4{border-bottom-width:3px}";

#define PAGE_TOP \
	"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1,viewport-fit=cover'>" \
	"<meta name=theme-color content=#000000><title>VitaSnap</title><style>%s</style>"

// intro: "w" the lens wakes up (arriving), "s" it goes to sleep (just signed out), "" none
static void send_login(int c, const char *message, const char *intro) {
	static char html[16384];
	// Fails the build if the styles ever grow too big for this page again.
	_Static_assert(sizeof(CSS) + sizeof(GO_SCRIPT) + 2048 < sizeof(html), "sign-in page buffer too small");
	snprintf(html, sizeof(html),
		PAGE_TOP "<i class='k k1'></i><i class='k k2'></i><i class='k k3'></i><i class='k k4'></i>"
		"<form action=/login method=get autocomplete=off data-i='%s'>"
		"<h1><svg width=26 height=26 viewBox='0 0 26 26'><g class=eye><circle cx=13 cy=13 r=11 fill=none stroke=#fff stroke-width=3 />"
		"<circle cx=13 cy=13 r=4 fill=#fff /></g></svg><span>VitaSnap</span></h1><p class=s>Type the PIN shown on your Vita</p>"
		"<input name=pin inputmode=numeric pattern='[0-9]*' maxlength=6 aria-label=PIN autofocus>"
		"<button class=btn><span>Open</span><i></i><i></i><i></i></button><p class=e>%s</p></form><script>" GO_SCRIPT "</script>", CSS, intro, message);
	send_page(c, 200, "OK", "text/html; charset=utf-8", "", html);
}

static const char *const MONTHS[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};

static void date_text(char *out, int cap, unsigned long long when) {
	int day = (int)((when / 1000000ULL) % 100), month = (int)((when / 100000000ULL) % 100);
	int year = (int)(when / 10000000000ULL);
	if (month < 1 || month > 12) snprintf(out, cap, "Unknown date");
	else snprintf(out, cap, "%d %s %d", day, MONTHS[month - 1], year);
}

static void time_text(char *out, int cap, unsigned long long when) {
	snprintf(out, cap, "%02d:%02d", (int)((when / 10000ULL) % 100), (int)((when / 100ULL) % 100));
}

static void length_text(char *out, int cap, int seconds) {
	if (seconds < 0) snprintf(out, cap, "video");
	else snprintf(out, cap, "%d:%02d", seconds / 60, seconds % 60);
}

// The photo view: corner brackets, big buttons, swiping.
static const char VIEWER[] =
	"<style>.o{position:fixed;inset:0;z-index:10;overflow:hidden;background:#000;flex-direction:column;"
	"padding:calc(env(safe-area-inset-top) + 8px) 0 calc(env(safe-area-inset-bottom) + 14px);font-family:ui-monospace,Menlo,monospace}"
	".c:checked+.o{display:flex;touch-action:pinch-zoom}.o>*{position:relative}"
	".oh{display:flex;align-items:center;justify-content:space-between;padding:0 14px}.oh i{width:46px}"
	".oh p{margin:0;text-align:center;font-size:14px}.oh small{display:block;margin-top:3px;color:#999;font-size:11px}"
	".rb{display:flex;align-items:center;justify-content:center;flex:none;width:46px;height:46px;border-radius:50%;"
	"background:rgba(255,255,255,.13);color:#fff;font-size:26px}span.rb{opacity:.3}"
	".o>.oh,.o>.ob{z-index:1}img.m{cursor:zoom-in}"
	".mid{flex:1;min-height:0;display:flex;flex-direction:column;justify-content:center}"
	".ph{position:relative;width:calc(100% - 16px);max-width:calc(62vh * 16 / 9);margin:0 auto;padding:11px}"
	/* four corner brackets drawn as eight short lines */
	".ph::after{content:'';position:absolute;inset:0;pointer-events:none;transition:opacity .15s;"
	"--w:linear-gradient(#fff,#fff);background:var(--w) 0 0/24px 2px,var(--w) 0 0/2px 24px,var(--w) 100% 0/24px 2px,"
	"var(--w) 100% 0/2px 24px,var(--w) 0 100%/24px 2px,var(--w) 0 100%/2px 24px,var(--w) 100% 100%/24px 2px,"
	"var(--w) 100% 100%/2px 24px;background-repeat:no-repeat}.ph.bare::after{opacity:0}"
	".m{display:block;width:100%;aspect-ratio:16/9;max-height:62vh;object-fit:contain;border-radius:8px}"
	".o .s{margin:14px 0 0;text-align:center;color:#888;font-size:11px}"
	".ob{display:flex;align-items:center;justify-content:center;gap:18px}"
	".sv{display:flex;align-items:center;gap:8px;height:50px;padding:0 30px;border-radius:25px;background:#fff;color:#000;font-size:15px}"
	"</style>";

// "Focus": played once, right after signing in. The brackets close in on the lens,
// it blinks, then they fly off and the gallery shows. Styles only, no script.
static const char HELLO[] =
	"<style>:root{--d:1.4s}.hi{position:fixed;inset:0;z-index:20;overflow:hidden;pointer-events:none;animation:hend 2.3s forwards}"
	"@keyframes hend{0%,99%{visibility:visible}100%{visibility:hidden}}"
	".hb{position:absolute;inset:0;background:#000;animation:hbg 1.8s ease-in .15s both}"
	"@keyframes hbg{0%,62%{opacity:1}100%{opacity:0}}"
	/* each bracket sits on a full-screen layer, so moving the layer by a percentage moves it across the screen */
	".hi i{position:absolute;inset:0;will-change:transform;animation:1.8s cubic-bezier(.45,0,.55,1) .15s both}"
	".hi i:before{content:'';position:absolute;width:30px;height:30px;border:0 solid #fff}"
	".hi .h1:before,.hi .h2:before{top:calc(env(safe-area-inset-top) + 18px)}.hi .h3:before,.hi .h4:before{bottom:calc(env(safe-area-inset-bottom) + 18px)}"
	".hi .h1:before{left:18px;border-width:3px 0 0 3px}.hi .h2:before{right:18px;border-width:3px 3px 0 0}"
	".hi .h3:before{left:18px;border-width:0 0 3px 3px}.hi .h4:before{right:18px;border-width:0 3px 3px 0}"
	".hi .h1{animation-name:h1}.hi .h2{animation-name:h2}.hi .h3{animation-name:h3}.hi .h4{animation-name:h4}"
	"@keyframes h1{38%,62%{transform:translate(calc(50% - 74px),calc(50% - 74px))}100%{transform:translate(-58px,-58px)}}"
	"@keyframes h2{38%,62%{transform:translate(calc(74px - 50%),calc(50% - 74px))}100%{transform:translate(58px,-58px)}}"
	"@keyframes h3{38%,62%{transform:translate(calc(50% - 74px),calc(74px - 50%))}100%{transform:translate(-58px,58px)}}"
	"@keyframes h4{38%,62%{transform:translate(calc(74px - 50%),calc(74px - 50%))}100%{transform:translate(58px,58px)}}"
	".hi svg{position:absolute;left:50%;top:50%;margin:-32px;transform-origin:center;will-change:transform,opacity;animation:hl 1.8s ease-in-out .15s both}"
	"@keyframes hl{0%{transform:scale(.7);opacity:0}24%,40%{transform:scale(1);opacity:1}48%{transform:scaleY(.08)}56%,64%{transform:scale(1)}100%{transform:scale(.47)}}"
	".hm{position:absolute;inset:0;will-change:transform;animation:hm 1.8s ease-in-out .15s both}"
	"@keyframes hm{0%,64%{transform:none}100%{transform:translateY(calc(25px - 50% + env(safe-area-inset-top)))}}"
	/* the real header lens appears as the big one lands on it */
	".ne{animation:ne .1s linear 1.9s both}@keyframes ne{from{opacity:0}}"
	"@media(prefers-reduced-motion:reduce){.hi{display:none}}</style>"
	"<div class=hi aria-hidden=true><div class=hb></div><i class=h1></i><i class=h2></i><i class=h3></i><i class=h4></i>"
	"<div class=hm><svg width=64 height=64 viewBox='0 0 26 26'><circle cx=13 cy=13 r=11 fill=none stroke=#fff stroke-width=3 />"
	"<circle cx=13 cy=13 r=4 fill=#fff /></svg></div></div>";

static void send_gallery(int c, int hello) {
	rescan();
	static char html[MAX_FILES * 1400 + 24576];
	const int cap = (int)sizeof(html);
	int videos = 0;
	for (int i = 0; i < n_items; i++) videos += items[i].is_video;
	int o = snprintf(html, cap,
		PAGE_TOP "<div class='w list'>"
		"<input class=f type=radio name=f id=a checked><input class=f type=radio name=f id=p>"
		"<input class=f type=radio name=f id=v>"
		"<nav><span class=ne><svg width=30 height=30 viewBox='0 0 26 26' aria-label=VitaSnap><g class=eye>"
		"<circle cx=13 cy=13 r=11 fill=none stroke=#fff stroke-width=3 /><circle cx=13 cy=13 r=4 fill=#fff /></g></svg></span>"
		"<div><label for=a>All <small>%d</small></label><label for=p>Photos <small>%d</small></label>"
		"<label for=v>Videos <small>%d</small></label></div>"
		"<a class=out href=/logout aria-label='Sign out'><svg width=19 height=19 viewBox='0 0 24 24' fill=none stroke=currentColor "
		"stroke-width=2 stroke-linecap=round stroke-linejoin=round><path d='M9 4H5v16h4M15 8l4 4-4 4M19 12H9'/></svg></a></nav>",
		CSS, n_items, n_items - videos, videos);
	o += snprintf(html + o, cap - o, "%s%s", VIEWER, hello ? HELLO : "");
	int i = 0;
	while (i < n_items && o < cap - MAX_FILES * 900 - 1200) {
		unsigned long long day = items[i].when / 1000000ULL;
		int end = i, has_photo = 0, has_video = 0;
		for (; end < n_items && items[end].when / 1000000ULL == day; end++) {
			if (items[end].is_video) has_video = 1;
			else has_photo = 1;
		}
		char d[32];
		date_text(d, sizeof(d), items[i].when);
		o += snprintf(html + o, cap - o, "<section class='d%s%s'><h2>%s</h2><div class=g>",
			has_photo ? " hp" : "", has_video ? " hv" : "", d);
		for (; i < end && o < cap - 700; i++) {
			char t[12];
			if (items[i].is_video) length_text(t, sizeof(t), items[i].seconds);
			else time_text(t, sizeof(t), items[i].when);
			if (items[i].is_video) {
				o += snprintf(html + o, cap - o, "<div class='t iv'><img src=/t/%d loading=lazy alt=''><i>%s</i>"
					"<label for=o%d aria-label='Video %s'></label></div>", i, t, i, t);
			}
			else
				o += snprintf(html + o, cap - o, "<div class='t ip'><img src=/t/%d loading=lazy alt=''>"
					"<label for=o%d aria-label='Photo %s'></label></div>", i, i, t);
		}
		o += snprintf(html + o, cap - o, "</div></section>");
		i = end;
	}
	if (!n_items) o += snprintf(html + o, cap - o, "<h2>Nothing here yet.</h2>");
	// Full photos and videos, hidden until tapped (hidden ones are not downloaded).
	// Closing one just hides it, so the grid does not load again.
	// A video has no "playsinline": an iPhone plays it full screen and pauses it on leaving.
	o += snprintf(html + o, cap - o, "<input class='f c' type=radio name=o id=x checked>");
	int seen[2] = {0, 0}; // how far along among photos and among videos
	for (int k = 0; k < i && o < cap - 1100; k++) {
		int video = items[k].is_video;
		int newer = k - 1, older = k + 1;
		while (newer >= 0 && items[newer].is_video != video) newer--;
		while (older < i && items[older].is_video != video) older++;
		char left[96] = "<span class=rb>&lsaquo;</span>", right[96] = "<span class=rb>&rsaquo;</span>";
		char media[128], d[32], t[8], len[24] = "";
		if (newer >= 0) snprintf(left, sizeof(left), "<label class=rb for=o%d aria-label=Newer>&lsaquo;</label>", newer);
		if (older < i) snprintf(right, sizeof(right), "<label class=rb for=o%d aria-label=Older>&rsaquo;</label>", older);
		if (video) snprintf(media, sizeof(media), "<video class=m src=/f/%d controls preload=none></video>", k);
		else snprintf(media, sizeof(media), "<img class=m src=/m/%d loading=lazy alt=Photo>", k);
		if (video && items[k].seconds >= 0)
			snprintf(len, sizeof(len), " &middot; %d:%02d long", items[k].seconds / 60, items[k].seconds % 60);
		date_text(d, sizeof(d), items[k].when);
		time_text(t, sizeof(t), items[k].when);
		o += snprintf(html + o, cap - o,
			"<input class='f c' type=radio name=o id=o%d><div class=o>"
			"<div class=oh><label class=rb for=x aria-label=Close>&times;</label><p>%s<small>%s</small></p><i></i></div>"
			"<div class=mid><div class=ph>%s</div><p class=s>%d of %d%s &middot; %llu KB</p></div>"
			"<div class=ob>%s<a class=sv href=/f/%d?dl=1>&darr; Save</a>%s</div></div>",
			k, d, t, media, ++seen[video], video ? videos : n_items - videos, len, items[k].size / 1024,
			left, k, right);
	}
	snprintf(html + o, cap - o, "</div><script>%s</script>", NAV_SCRIPT);
	send_page(c, 200, "OK", "text/html; charset=utf-8", "", html);
}

static const char *mime_of(const char *name) {
	const char *e = ext_of(name);
	if (!strcasecmp(e, ".png")) return "image/png";
	if (!strcasecmp(e, ".mp4")) return "video/mp4";
	return "image/jpeg";
}

static void send_file(int c, int idx, long long range_from, long long range_to, int has_range, int download) {
	if (idx < 0 || idx >= n_items) { send_page(c, 404, "Not Found", "text/plain", "", "No such file"); return; }
	Item *it = &items[idx];
	SceUID f = sceIoOpen(it->path, SCE_O_RDONLY, 0);
	if (f < 0) { send_page(c, 404, "Not Found", "text/plain", "", "Cannot open"); return; }
	long long size = (long long)sceIoLseek(f, 0, SCE_SEEK_END);
	if (size < 0) size = (long long)it->size;
	long long from = 0, to = size - 1;
	if (has_range) {
		from = range_from;
		if (range_to >= 0 && range_to < size) to = range_to;
		if (from < 0 || from >= size || from > to) {
			sceIoClose(f);
			send_page(c, 416, "Range Not Satisfiable", "text/plain", "", "Bad range");
			return;
		}
	}
	if (has_range && to - from + 1 > 1536 * 1024) to = from + 1536 * 1024 - 1; // players just ask again for the next piece
	long long len = to - from + 1;
	char head[1300], range_line[96] = "", name_line[120] = "";
	if (has_range)
		snprintf(range_line, sizeof(range_line), "Content-Range: bytes %lld-%lld/%lld\r\n", from, to, size);
	if (download) { // plain letters only in the saved name
		char safe[64];
		int i = 0;
		for (; it->name[i] && i < (int)sizeof(safe) - 1; i++) {
			char ch = it->name[i];
			int ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '_';
			safe[i] = ok ? ch : '_';
		}
		safe[i] = 0;
		snprintf(name_line, sizeof(name_line), "Content-Disposition: attachment; filename=\"%s\"\r\n", safe);
	}
	int n = snprintf(head, sizeof(head),
		"HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %lld\r\nAccept-Ranges: bytes\r\n%s%s%sConnection: close\r\n\r\n",
		has_range ? "206 Partial Content" : "200 OK", mime_of(it->name), len, SAFE_HEADERS, range_line, name_line);
	if (n < (int)sizeof(head) && send_all(c, head, n) == 0) {
		static char buf[64 * 1024];
		sceIoLseek(f, from, SCE_SEEK_SET);
		while (len > 0) {
			int want = len > (long long)sizeof(buf) ? (int)sizeof(buf) : (int)len;
			int got = sceIoRead(f, buf, want);
			if (got <= 0 || send_all(c, buf, got) != 0) break;
			len -= got;
		}
	}
	sceIoClose(f);
}

// ---------- small previews ----------
// Kept in memory only, so nothing is written to the Vita's storage.

typedef struct {
	char path[200];
	unsigned long long size, when;
	unsigned char *jpg; // NULL = this picture could not be shrunk
	size_t len;
	unsigned char *view; // lighter full-size copy of a screenshot, or NULL
	size_t view_len;
} Thumb;

#define VIEW_MEMORY (12 * 1024 * 1024) // most memory the viewing copies may use
static size_t view_bytes;


static Thumb *thumbs;
static int next_thumb;

static Thumb *find_thumb(const Item *it) {
	for (int i = 0; i < MAX_FILES; i++)
		if (thumbs[i].size == it->size && thumbs[i].when == it->when && !strcmp(thumbs[i].path, it->path))
			return &thumbs[i];
	return NULL;
}

static int from_cache; // the last preview was read back, not made

// Keeps the lighter viewing copy in memory only while there is room.
static void count_view(Thumb *t) {
	if (view_bytes + t->view_len > VIEW_MEMORY) { // full: this one is sent as the original
		free(t->view);
		t->view = NULL;
		t->view_len = 0;
	}
	view_bytes += t->view_len;
}

static Thumb *make_thumb(const Item *it) {
	Thumb *t = &thumbs[next_thumb];
	next_thumb = (next_thumb + 1) % MAX_FILES;
	free(t->jpg);
	free(t->view);
	view_bytes -= t->view_len;
	memset(t, 0, sizeof(*t));
	snprintf(t->path, sizeof(t->path), "%s", it->path);
	t->size = it->size;
	t->when = it->when;

	uint64_t key = cache_key(t->path, t->size, t->when);
	from_cache = cache_load(key, &t->jpg, &t->len, &t->view, &t->view_len);
	if (from_cache) {
		count_view(t);
		return t;
	}

	if (it->is_video) {
		if (video_thumb(t->path, &t->jpg, &t->len)) t->jpg = NULL; // not tried again
		else cache_save(key, t->jpg, t->len, NULL, 0);
		return t;
	}
	if (it->size == 0 || it->size > 8 * 1024 * 1024) return t;
	unsigned char *data = malloc((size_t)it->size);
	SceUID f = sceIoOpen(it->path, SCE_O_RDONLY, 0);
	if (data && f >= 0) {
		size_t got = 0;
		while (got < (size_t)it->size) {
			int n = sceIoRead(f, data + got, (size_t)it->size - got);
			if (n <= 0) break;
			got += (size_t)n;
		}
		if (got == (size_t)it->size) {
			thumb_make(data, got, &t->jpg, &t->len, &t->view, &t->view_len);
			if (t->jpg) cache_save(key, t->jpg, t->len, t->view, t->view_len);
			count_view(t);
		}
	}
	if (f >= 0) sceIoClose(f);
	free(data);
	return t;
}

// Makes one missing preview. Called while nobody is asking for anything.
static int n_waiting; // connections that have not asked for anything yet

static int prepare_one_thumb(void) {
	uint64_t start = sceKernelGetSystemTimeWide();
	int done = 0;
	for (int video = 0; video <= 1; video++) { // photos first: they are quick
		if (video && n_waiting) break;      // a video takes a second: not while a phone waits
		for (int i = 0; i < n_items; i++)
			if (items[i].is_video == video && !find_thumb(&items[i])) {
				make_thumb(&items[i]);
				done = 1;
				// saved ones are quick to read, so take several before updating the screen
				if (!from_cache || sceKernelGetSystemTimeWide() - start > 100 * 1000) return 1;
			}
	}
	return done;
}

static void send_memory_jpeg(int c, const unsigned char *jpg, size_t len) {
	char head[1200];
	int n = snprintf(head, sizeof(head),
		"HTTP/1.1 200 OK\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n%sConnection: close\r\n\r\n",
		(unsigned)len, SAFE_HEADERS);
	if (n < (int)sizeof(head) && send_all(c, head, n) == 0) send_all(c, jpg, (int)len);
}

// view = 1: the picture for looking at; 0: the small square for the grid
static void send_picture(int c, int idx, int view) {
	if (idx < 0 || idx >= n_items || (items[idx].is_video && view)) { send_page(c, 404, "Not Found", "text/plain", "", "No such picture"); return; }
	Thumb *t = find_thumb(&items[idx]);
	if (!t) t = make_thumb(&items[idx]);
	if (!t->jpg && items[idx].is_video) { // an empty picture: the tile stays plain, no question mark
		send_page(c, 200, "OK", "image/svg+xml", "", "<svg xmlns='http://www.w3.org/2000/svg' width='1' height='1'/>");
		return;
	}
	if (!t->jpg) { send_file(c, idx, 0, -1, 0, 0); return; } // fall back to the full picture
	if (!view) { send_memory_jpeg(c, t->jpg, t->len); return; }
	if (t->view) send_memory_jpeg(c, t->view, t->view_len);
	else send_file(c, idx, 0, -1, 0, 0);
}

// ---------- one request ----------

// Which signed-in phone is asking? -1 = none.
static int session_of(const char *headers) {
	const char *ck = strcasestr(headers, "\r\nCookie:");
	if (!ck) return -1;
	const char *end = strstr(ck + 2, "\r\n");
	const char *p = ck;
	while ((p = strstr(p + 1, "vs=")) && (!end || p < end)) {
		for (int i = 0; i < MAX_SESSIONS; i++)
			if (sessions[i][0] && strnlen(p + 3, TOKEN_LEN) == TOKEN_LEN && same_text(p + 3, sessions[i], TOKEN_LEN))
				return i;
	}
	return -1;
}

static void count_sessions(void) {
	n_logins = 0;
	for (int i = 0; i < MAX_SESSIONS; i++) n_logins += sessions[i][0] != 0;
}

static void sign_out(int c, int who) {
	memset(sessions[who], 0, sizeof(sessions[who])); // the phone's key stops working
	count_sessions();
	send_page(c, 303, "See Other", "text/plain",
		"Set-Cookie: vs=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict\r\nLocation: /?bye\r\n", "OK");
}

static void handle_login(int c, const char *path) {
	uint64_t now = sceKernelGetSystemTimeWide();
	if (now < locked_until) { send_login(c, "Too many wrong tries. Wait a minute.", ""); return; }
	const char *q = strstr(path, "pin=");
	int ok = 0;
	if (q) {
		char given[7];
		int i = 0;
		for (; i < 6 && q[4 + i] >= '0' && q[4 + i] <= '9'; i++) given[i] = q[4 + i];
		given[i] = 0;
		ok = (i == 6 && !(q[4 + i] >= '0' && q[4 + i] <= '9') && same_text(given, pin, 6));
	}
	if (!ok) {
		fails++;
		if (++fails_in_row >= 5) {
			locked_until = now + ((60ULL * 1000 * 1000) << (locks < 4 ? locks++ : 4));
			fails_in_row = 0;
		}
		if (fails >= 10) new_pin(); // a guesser loses the PIN they were guessing
		send_login(c, "Wrong PIN.", "");
		return;
	}
	locks = 0;
	char token[TOKEN_LEN + 1];
	new_token(token);
	memcpy(sessions[next_session], token, TOKEN_LEN + 1);
	next_session = (next_session + 1) % MAX_SESSIONS;
	count_sessions();
	new_pin(); // the PIN works once
	char extra[200];
	snprintf(extra, sizeof(extra), "Set-Cookie: vs=%s; Path=/; HttpOnly; SameSite=Strict\r\nLocation: /?hi\r\n", token);
	send_page(c, 303, "See Other", "text/plain", extra, "OK");
}

static int read_headers(int c, char *req, int cap) {
	int got = 0;
	uint64_t until = sceKernelGetSystemTimeWide() + 4 * 1000 * 1000;
	while (got < cap - 1 && sceKernelGetSystemTimeWide() < until) {
		int n = sceNetRecv(c, req + got, cap - 1 - got, 0);
		if (n <= 0) return -1;
		got += n;
		req[got] = 0;
		if (strstr(req, "\r\n\r\n")) return got;
	}
	return -1; // too big or too slow: refuse
}

static void serve_client(int c) {
	static char req[3072];
	int tmo = 5 * 1000 * 1000, wait = 2 * 1000 * 1000;
	sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_RCVTIMEO, &wait, sizeof(wait));
	sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_SNDTIMEO, &tmo, sizeof(tmo));
	memset(req, 0, sizeof(req)); // nothing left over from the request before
	if (read_headers(c, req, sizeof(req)) < 0) { sceNetSocketClose(c); return; }

	if (strncmp(req, "GET ", 4) != 0) { // read-only: refuse everything else
		send_page(c, 405, "Method Not Allowed", "text/plain", "", "Read-only");
		sceNetSocketClose(c);
		return;
	}
	char *path = req + 4;
	char *sp = strchr(path, ' ');
	if (!sp) { sceNetSocketClose(c); return; }
	*sp = 0;
	const char *headers = sp + 1;
	const char *host = strcasestr(headers, "\r\nHost:");
	if (host) for (host += 7; *host == ' '; host++);
	if (!host || strncmp(host, my_host, strlen(my_host)) || host[strlen(my_host)] != '\r') {
		send_page(c, 421, "Misdirected Request", "text/plain", "", "Use the address shown on the Vita");
		sceNetSocketClose(c);
		return;
	}

	if (!strncmp(path, "/login", 6)) { handle_login(c, path); sceNetSocketClose(c); return; }
	int who = session_of(headers);
	if (who < 0) { int bye = !strcmp(path, "/?bye");
		send_login(c, bye ? "Signed out." : "", bye ? "s" : !strcmp(path, "/") ? "w" : "");
		sceNetSocketClose(c); return; }
	if (!strcmp(path, "/logout")) { sign_out(c, who); sceNetSocketClose(c); return; }

	int download = strstr(path, "dl=1") != NULL;
	long long rf = 0, rt = -1;
	int has_range = 0;
	const char *rh = strcasestr(headers, "\r\nRange: bytes=");
	if (rh) {
		rh += strlen("\r\nRange: bytes=");
		if (*rh != '-') {
			rf = atoll(rh);
			const char *dash = strchr(rh, '-');
			if (dash && dash[1] >= '0' && dash[1] <= '9') rt = atoll(dash + 1);
			has_range = 1;
		}
	}

	if (!strcmp(path, "/") || !strncmp(path, "/?", 2)) send_gallery(c, !strcmp(path, "/?hi"));
	else if (!strncmp(path, "/t/", 3) && path[3] >= '0' && path[3] <= '9') send_picture(c, atoi(path + 3), 0);
	else if (!strncmp(path, "/m/", 3) && path[3] >= '0' && path[3] <= '9') send_picture(c, atoi(path + 3), 1);
	else if (!strncmp(path, "/f/", 3) && path[3] >= '0' && path[3] <= '9')
		send_file(c, atoi(path + 3), rf, rt, has_range, download);
	else send_page(c, 404, "Not Found", "text/plain", "", "Not found");
	sceNetSocketClose(c);
}

// Browsers open spare connections and leave them silent for a while. They wait
// here, so one silent connection cannot hold up every other request.
#define WAITING_MAX 8
#define WAITING_US (10 * 1000 * 1000)
static struct { int fd; uint64_t since; } waiting[WAITING_MAX];

static void stop_waiting(int i) {
	n_waiting--;
	memmove(&waiting[i], &waiting[i + 1], (n_waiting - i) * sizeof(waiting[0]));
}

static int on_my_network(const SceNetSockaddrIn *peer) {
	return (peer->sin_addr.s_addr & my_mask) == (my_ip & my_mask);
}

#define VERSION_TEXT "0.9.22"

// Two screen buffers: draw into the hidden one, then show it, so nothing flickers.
static uint32_t *screens[2];
static int hidden;

static void screens_init(void) {
	for (int i = 0; i < 2; i++) {
		SceUID block = sceKernelAllocMemBlock("vitasnap_screen", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
			2 * 1024 * 1024, NULL);
		if (block < 0 || sceKernelGetMemBlockBase(block, (void **)&screens[i]) < 0) screens[i] = NULL;
	}
}

// The lens is an eye: open while the app runs, with a soft blink every 3.5 s.
// Only its little box is redrawn, so serving pictures is not slowed.
// Every step of the blink is drawn once at startup, then only copied to the screen.
#define EYE_STEPS 24
static uint32_t eye_frames[EYE_STEPS + 1][UI_EYE_H * UI_EYE_W];
static int eye_drawn = -1; // the step on screen

static void make_eye_frames(void) {
	uint32_t *scratch = malloc(UI_WIDTH * (UI_EYE_Y + UI_EYE_H) * 4);
	if (!scratch) return;
	for (int step = 0; step <= EYE_STEPS; step++) {
		ui_eye(scratch, UI_WIDTH, step / (float)EYE_STEPS);
		for (int y = 0; y < UI_EYE_H; y++)
			memcpy(eye_frames[step] + y * UI_EYE_W, scratch + (UI_EYE_Y + y) * UI_WIDTH + UI_EYE_X, UI_EYE_W * 4);
	}
	free(scratch);
}

static float eye_now(void) {
	static uint64_t last, next_blink;
	static unsigned t; // microseconds into the blink
	static int blinking;
	uint64_t now = sceKernelGetSystemTimeWide();
	uint64_t passed = now - last;
	last = now;
	if (!next_blink) next_blink = now + 3500000;
	if (blinking) t += passed < 40000 ? (unsigned)passed : 40000; // a busy moment cannot skip the blink
	else if (now >= next_blink) { blinking = 1; t = 0; }

	float open = 1;
	if (!blinking) return open;
	if (t < 105000) { float f = t / 105000.0f; open = 1 - f * f; }                        // lid drops
	else if (t < 140000) open = 0;                                                        // shut
	else if (t < 380000) { float f = (t - 140000) / 240000.0f; open = f * f * (3 - 2 * f); } // lifts: slow, faster, slow
	else { blinking = 0; next_blink = now + 3120000; }
	return open;
}

static int eye_step(void) { return (int)(eye_now() * EYE_STEPS + 0.5f); }

static void animate_eye(void) {
	int step = eye_step();
	if (step == eye_drawn || eye_drawn < 0 || !screens[0] || !screens[1]) return;
	for (int y = 0; y < UI_EYE_H; y++)
		memcpy(screens[!hidden] + (UI_EYE_Y + y) * UI_WIDTH + UI_EYE_X, eye_frames[step] + y * UI_EYE_W, UI_EYE_W * 4);
	eye_drawn = step;
}

// The eye has its own thread, so it stays smooth while the app prepares photos or
// sends files. The lock keeps it from drawing while the whole screen is redrawn.
static SceUID draw_lock;

static int eye_thread(SceSize args, void *argp) {
	(void)args;
	(void)argp;
	for (;;) {
		sceDisplayWaitVblankStart(); // in step with the screen: every frame lasts equally long
		sceKernelLockMutex(draw_lock, 1, NULL);
		animate_eye();
		sceKernelUnlockMutex(draw_lock, 1);
	}
	return 0;
}

static void start_eye(void) {
	draw_lock = sceKernelCreateMutex("vitasnap_draw", 0, 0, NULL);
	// A little ahead of the main thread (0x10000100), and asleep almost all the time.
	SceUID thread = sceKernelCreateThread("vitasnap_eye", eye_thread, 0x10000100 - 8, 0x4000, 0, 0, NULL);
	if (draw_lock >= 0 && thread >= 0) sceKernelStartThread(thread, 0, NULL);
}

// The QR code holds only the address. The PIN still has to be typed.
static void draw_status(const char *ip) {
	int ready = 0;
	for (int i = 0; i < n_items; i++) ready += find_thumb(&items[i]) != NULL;
	char status[64];
	if (fails) snprintf(status, sizeof(status), "Wrong PINs: %d", fails);
	else if (ready < n_items) snprintf(status, sizeof(status), "Preparing %d of %d", ready, n_items);
	else if (n_logins) snprintf(status, sizeof(status), "Ready, %d signed in", n_logins);
	else snprintf(status, sizeof(status), "Ready");

	static char shown[128];
	char now[128];
	snprintf(now, sizeof(now), "%s|%s", pin, status);
	if (!strcmp(now, shown) || !screens[0] || !screens[1]) return; // nothing changed
	// While preparing, the count is redrawn twice a second at most.
	static uint64_t drawn_at;
	uint64_t time = sceKernelGetSystemTimeWide();
	if (ready < n_items && !strncmp(now, shown, 7) && time - drawn_at < 500 * 1000) return;
	drawn_at = time;

	static unsigned char m[QR_SIZE][QR_SIZE];
	char link[64], address[64];
	snprintf(link, sizeof(link), "http://%s:%d/", ip, PORT);
	snprintf(address, sizeof(address), "%s:%d", ip, PORT);
	// Drawing the whole screen is slow, so the eye is not held up meanwhile: it
	// keeps blinking on the screen that is showing while the hidden one is drawn.
	UiScreen screen = { pin, address, status, VERSION_TEXT, qr_make(link, m) ? (const unsigned char (*)[QR_SIZE])m : NULL, 0 };
	ui_render(screens[hidden], UI_WIDTH, &screen);

	sceKernelLockMutex(draw_lock, 1, NULL); // only for the swap
	eye_drawn = eye_step();
	for (int y = 0; y < UI_EYE_H; y++) // the eye as it looks right now
		memcpy(screens[hidden] + (UI_EYE_Y + y) * UI_WIDTH + UI_EYE_X, eye_frames[eye_drawn] + y * UI_EYE_W, UI_EYE_W * 4);
	SceDisplayFrameBuf fb;
	memset(&fb, 0, sizeof(fb));
	fb.size = sizeof(fb);
	fb.base = screens[hidden];
	fb.pitch = UI_WIDTH;
	fb.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
	fb.width = UI_WIDTH;
	fb.height = UI_HEIGHT;
	sceDisplaySetFrameBuf(&fb, SCE_DISPLAY_SETBUF_NEXTFRAME);
	hidden = !hidden;
	sceKernelUnlockMutex(draw_lock, 1);
	sceDisplayWaitVblankStart(); // the old screen is off before it is drawn on again
	snprintf(shown, sizeof(shown), "%s", now);
}

int main(void) {
	psvDebugScreenInit();
	psvDebugScreenSetFont(psvDebugScreenScaleFont2x(psvDebugScreenGetFont())); // text twice as big
	printf("VitaSnap " VERSION_TEXT "\n");
	items = calloc(MAX_FILES, sizeof(Item));
	thumbs = calloc(MAX_FILES, sizeof(Thumb));
	new_pin();
	screens_init();
	make_eye_frames();
	start_eye();

	sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
	SceNetInitParam np;
	np.memory = malloc(1024 * 1024);
	np.size = 1024 * 1024;
	np.flags = 0;
	sceNetInit(&np);
	sceNetCtlInit();

	SceNetCtlInfo info, mask;
	if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &info) < 0 ||
	    sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_NETMASK, &mask) < 0) {
		printf("\nNo Wi-Fi address. Connect the Vita to Wi-Fi and try again.\n");
		sceKernelDelayThread(5 * 1000 * 1000);
		sceKernelExitProcess(0);
	}
	sceNetInetPton(SCE_NET_AF_INET, info.ip_address, &my_ip);
	sceNetInetPton(SCE_NET_AF_INET, mask.netmask, &my_mask);
	snprintf(my_host, sizeof(my_host), "%s:%d", info.ip_address, PORT);
	uint64_t checked = 0;

	int s = sceNetSocket("vitasnap", SCE_NET_AF_INET, SCE_NET_SOCK_STREAM, 0);
	int one = 1;
	sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_REUSEADDR, &one, sizeof(one));
	sceNetSetsockopt(s, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &one, sizeof(one));
	SceNetSockaddrIn addr;
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = SCE_NET_AF_INET;
	addr.sin_port = sceNetHtons(PORT);
	if (sceNetBind(s, (SceNetSockaddr *)&addr, sizeof(addr)) < 0 || sceNetListen(s, 16) < 0) {
		printf("\nCould not open port %d.\n", PORT);
		sceKernelDelayThread(5 * 1000 * 1000);
		sceKernelExitProcess(0);
	}

	rescan();
	int served = 0, last_pin_state = -1;
	char last_pin[7] = "";
	for (;;) {
		sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND); // no standby while open
		SceCtrlData pad;
		sceCtrlPeekBufferPositive(0, &pad, 1);
		if (pad.buttons & SCE_CTRL_CIRCLE) break;
		if (pad.buttons & SCE_CTRL_TRIANGLE) { lock_everything(); sceKernelDelayThread(300 * 1000); }

		if (sceKernelGetSystemTimeWide() - checked > 3 * 1000 * 1000) { // still the same network?
			checked = sceKernelGetSystemTimeWide();
			SceNetCtlInfo now_ip, now_mask;
			if (sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_IP_ADDRESS, &now_ip) >= 0 &&
			    sceNetCtlInetGetInfo(SCE_NETCTL_INFO_GET_NETMASK, &now_mask) >= 0 &&
			    (strcmp(now_ip.ip_address, info.ip_address) || strcmp(now_mask.netmask, mask.netmask))) {
				info = now_ip;
				mask = now_mask;
				sceNetInetPton(SCE_NET_AF_INET, info.ip_address, &my_ip);
				sceNetInetPton(SCE_NET_AF_INET, mask.netmask, &my_mask);
				snprintf(my_host, sizeof(my_host), "%s:%d", info.ip_address, PORT);
				lock_everything();
			}
		}

		int state = n_logins * 1000 + fails;
		if (state != last_pin_state || strcmp(last_pin, pin)) { // redraw only when something changed
			draw_status(info.ip_address);
			last_pin_state = state;
			memcpy(last_pin, pin, sizeof(pin));
		}

		for (;;) { // take every new connection
			SceNetSockaddrIn peer;
			unsigned int plen = sizeof(peer);
			int c = sceNetAccept(s, (SceNetSockaddr *)&peer, &plen);
			if (c < 0) break;
			if (!on_my_network(&peer)) { // not on your Wi-Fi: hang up without a word
				sceNetSocketClose(c);
				continue;
			}
			int zero = 0;
			sceNetSetsockopt(c, SCE_NET_SOL_SOCKET, SCE_NET_SO_NBIO, &zero, sizeof(zero));
			if (n_waiting == WAITING_MAX) { sceNetSocketClose(waiting[0].fd); stop_waiting(0); }
			waiting[n_waiting].fd = c;
			waiting[n_waiting++].since = sceKernelGetSystemTimeWide();
		}

		int answered = 0;
		for (int i = 0; i < n_waiting; i++) { // answer the first one that has asked for something
			char first;
			int c = waiting[i].fd;
			int r = sceNetRecv(c, &first, 1, SCE_NET_MSG_PEEK | SCE_NET_MSG_DONTWAIT);
			if (r > 0) {
				stop_waiting(i);
				serve_client(c);
				served++;
				draw_status(info.ip_address);
				last_pin_state = n_logins * 1000 + fails;
				memcpy(last_pin, pin, sizeof(pin));
				answered = 1;
				break;
			}
			if (r == 0 || sceKernelGetSystemTimeWide() - waiting[i].since > WAITING_US) {
				sceNetSocketClose(c); // hung up, or silent for too long
				stop_waiting(i--);
			}
		}

		if (!answered) {
			if (prepare_one_thumb()) draw_status(info.ip_address); // show the progress
			else sceKernelDelayThread((n_waiting ? 5 : 20) * 1000);
		}
	}
	sceNetSocketClose(s);
	sceNetCtlTerm();
	sceNetTerm();
	sceKernelExitProcess(0);
	return 0;
}
