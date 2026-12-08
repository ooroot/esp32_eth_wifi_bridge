/* Index page template - WT32-ETH01 GeekOps Dual-Mode Bridge */

#define INDEX_TITLE "WT32-ETH01 GeekOps"

/* Index Page - Chunked for streaming */
#define INDEX_CHUNK_HEAD "<!DOCTYPE html><html lang='zh-CN'>\
<head>\
<meta name='viewport' content='width=device-width, initial-scale=1, maximum-scale=1, user-scalable=0'>\
<meta charset='UTF-8'>\
<title>" INDEX_TITLE "</title>\
<link rel='icon' href='favicon.png'>\
</head>\
<style>\
* { box-sizing: border-box; margin: 0; padding: 0; }\
body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'Helvetica Neue', Arial, sans-serif; background: linear-gradient(135deg, #1a1510 0%, #1e1a12 100%); color: #e0e0e0; padding: 0.5rem; min-height: 100vh; line-height: 1.4; }\
#container { max-width: 560px; margin: 0 auto; padding: 0.85rem; background: rgba(36, 30, 20, 0.92); border-radius: 14px; box-shadow: 0 6px 24px rgba(0, 0, 0, 0.45); }\
.topbar { display: flex; justify-content: space-between; align-items: center; gap: 0.5rem; margin-bottom: 0.6rem; padding-bottom: 0.5rem; border-bottom: 1px solid rgba(255, 179, 0, 0.18); }\
.brand { display: flex; align-items: center; gap: 0.55rem; min-width: 0; }\
.brand img { width: 34px; height: 34px; border: none; flex-shrink: 0; }\
h1 { font-size: 1.08rem; font-weight: 600; color: #ffb300; white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }\
.top-acts { display: flex; align-items: center; gap: 0.4rem; flex-shrink: 0; }\
.pill-btn { padding: 0.28rem 0.6rem; background: rgba(255, 179, 0, 0.14); color: #ffb300; border: 1px solid rgba(255, 179, 0, 0.35); border-radius: 6px; font-size: 0.78rem; font-weight: 600; cursor: pointer; text-decoration: none; }\
.pill-red { background: rgba(255, 82, 82, 0.14); color: #ff5252; border-color: rgba(255, 82, 82, 0.45); }\
h2 { font-size: 0.92rem; font-weight: 600; color: #ffb300; margin: 0.7rem 0 0.35rem 0; display: flex; align-items: center; justify-content: space-between; }\
.card { background: rgba(40, 30, 15, 0.6); border-radius: 10px; padding: 0.45rem 0.7rem; border: 1px solid rgba(255, 179, 0, 0.12); }\
.card table { width: 100%; border-collapse: collapse; }\
.card td { padding: 0.34rem 0.2rem; font-size: 0.84rem; border-bottom: 1px solid rgba(255, 255, 255, 0.05); vertical-align: top; }\
.card tr:last-child td { border-bottom: none; }\
.card td:first-child { color: #999; text-align: left; width: 34%; font-size: 0.8rem; padding-right: 0.45rem; white-space: nowrap; }\
.card td:last-child { color: #e8e8e8; font-weight: 500; word-break: break-word; }\
.mono { font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; font-size: 0.8rem; }\
.btn-row { display: grid; grid-template-columns: repeat(auto-fit, minmax(140px, 1fr)); gap: 0.5rem; margin: 0.75rem 0 0.25rem 0; }\
.nav-button { background: linear-gradient(135deg, #f7971e 0%, #ffd200 100%); color: #1a1510; border: none; border-radius: 9px; padding: 0.68rem 0.75rem; font-size: 0.88rem; font-weight: 600; text-decoration: none; display: flex; align-items: center; justify-content: center; cursor: pointer; text-align: center; }\
.nav-blue { background: linear-gradient(135deg, #1976d2 0%, #1565c0 100%); color: #fff; }\
.nav-green { background: linear-gradient(135deg, #388e3c 0%, #2e7d32 100%); color: #fff; }\
details.adv-box { margin-top: 0.7rem; border: 1px solid rgba(255, 179, 0, 0.18); border-radius: 10px; padding: 0.55rem 0.75rem; background: rgba(25, 20, 12, 0.55); }\
details.adv-box > summary { cursor: pointer; font-size: 0.86rem; font-weight: 500; color: #ffb300; list-style: none; display: flex; justify-content: space-between; align-items: center; }\
details.adv-box > summary::-webkit-details-marker { display: none; }\
details.adv-box > summary::after { content: '+'; font-size: 1rem; color: #ffb300; }\
details.adv-box[open] > summary::after { content: '-'; }\
</style>\
<body>\
<div id='container'>\
<div class='topbar'>\
<div class='brand'>\
<a href='/'><img src='/favicon.png' alt='Home'></a>\
<h1>" INDEX_TITLE "</h1>\
</div>\
<div class='top-acts'>\
<button type='button' id='langBtn' class='pill-btn' onclick='toggleLang()'>EN</button>"
/* Logout button streamed here */

#define INDEX_CHUNK_STATUS_OPEN "\
</div></div>\
<h2 data-i18n='bridge_status'>Bridge Status</h2>\
<div class='card'>\
<table>"
/* Status rows streamed here */

#define INDEX_CHUNK_STATUS_CLOSE "\
</table>\
</div>"

#define INDEX_CHUNK_FIELD_LIVE "\
<h2><span data-i18n='field_diag'>Field Diagnostics</span><span style='font-size:0.74rem;color:#4caf50;font-weight:500;' data-i18n='live_badge'>Live</span></h2>\
<div id='stormBanner' style='display:none;background:rgba(211,47,47,0.22);border:1px solid #ff5252;color:#ff8a80;border-radius:8px;padding:0.5rem 0.7rem;margin-bottom:0.45rem;font-size:0.82rem;font-weight:600;'></div>\
<div class='card'>\
<table>\
<tr><td data-i18n='link_speed'>Link Speed</td><td id='f_link'>-</td></tr>\
<tr><td data-i18n='wired_pps'>Wired Traffic</td><td id='f_pps'>-</td></tr>\
<tr><td data-i18n='top_talker'>Top Talker</td><td id='f_top' class='mono'>-</td></tr>\
<tr><td data-i18n='active_sub'>Active Subnets</td><td id='f_sub' class='mono'>-</td></tr>\
<tr><td data-i18n='vlan_tags'>VLAN Tags</td><td id='f_vlan'>-</td></tr>\
<tr><td data-i18n='switch_nb'>Switch (LLDP/CDP)</td><td id='f_nb'>-</td></tr>\
<tr><td data-i18n='pcap_port'>PCAP (:19000)</td><td id='f_pcap'>-</td></tr>\
</table>\
</div>"

#define INDEX_CHUNK_BUTTONS_OPEN "\
<div class='btn-row'>\
<a href='/config' class='nav-button' data-i18n='btn_config'>Configuration</a>"

#define INDEX_CHUNK_BUTTONS_CLOSE "</div>"

/* Footer with build info + compact bilingual i18n & live /api/field poller */
#define INDEX_CHUNK_FOOTER "\
<div style='margin-top: 0.9rem; padding-top: 0.55rem; border-top: 1px solid rgba(255, 179, 0, 0.14); text-align: center; color: #777; font-size: 0.74rem;'>\
%s (%s %s) &middot; ESP-IDF " IDF_VER "\
</div>\
</div>"

#define INDEX_CHUNK_SCRIPT "\
<script>\
var I18N={\
zh:{bridge_status:'网桥状态',field_diag:'外勤实时诊断',live_badge:'实时',link_speed:'网口速率',wired_pps:'有线流量',top_talker:'广播源头',active_sub:'活跃网段',vlan_tags:'VLAN 标签',switch_nb:'交换机邻居',pcap_port:'抓包 (:19000)',btn_config:'系统配置',btn_to_a:'切回模式 A (网桥)',btn_to_b:'切到模式 B (热点)',eth_link:'有线网口',mgmt_ip:'管理 IP',wifi_ap:'Wi-Fi 热点',clients:'无线终端',traffic:'转发流量',pcap_st:'抓包统计',uptime:'运行时间',free_heap:'剩余内存',work_mode:'工作模式',dhcp_mode:'DHCP 状态',eth_clients:'有线终端',logout:'退出',pwd_box:'网页访问密码 (可选)',pwd_login:'需要登录',pwd_btn_login:'登录',pwd_set:'保存密码',pwd_hint:'留空提交可取消密码保护',mode_a:'模式 A: L2 透明网桥',mode_b:'模式 B: 热点共享 (STA->ETH)',conn:'已连接',disc:'未连接',idle:'空闲',listening:'监听中...',waiting:'等待中 (30-60s)...',nolink:'未插网线',untagged:'无 VLAN',standby:'待命',streaming:'抓包中',off:'已关闭',upstream:'上级 DHCP',fallback:'兜底 (10.254.254.x)',host:'台',hosts:'台',storm_pfx:'! 疑似广播风暴/环路: 广播 '},\
en:{bridge_status:'Bridge Status',field_diag:'Field Diagnostics',live_badge:'Live',link_speed:'Link Speed',wired_pps:'Wired Traffic',top_talker:'Top Talker',active_sub:'Active Subnets',vlan_tags:'VLAN Tags',switch_nb:'Switch (LLDP/CDP)',pcap_port:'PCAP (:19000)',btn_config:'Configuration',btn_to_a:'Switch to Mode A (Bridge)',btn_to_b:'Switch to Mode B (Hotspot)',eth_link:'ETH Link',mgmt_ip:'Mgmt IP',wifi_ap:'Wi-Fi AP',clients:'Clients',traffic:'Traffic',pcap_st:'PCAP',uptime:'Uptime',free_heap:'Free Heap',work_mode:'Work Mode',dhcp_mode:'DHCP Mode',eth_clients:'ETH Clients',logout:'Logout',pwd_box:'Web Password (Optional)',pwd_login:'Login Required',pwd_btn_login:'Login',pwd_set:'Save Password',pwd_hint:'Leave empty to disable password protection.',mode_a:'Mode A: L2 Bridge',mode_b:'Mode B: Hotspot Share',conn:'Connected',disc:'Disconnected',idle:'Idle',listening:'Listening...',waiting:'Waiting (30-60s)...',nolink:'No link',untagged:'Untagged',standby:'Standby',streaming:'Streaming',off:'Off',upstream:'Upstream',fallback:'Fallback (10.254.254.x)',host:' host',hosts:' hosts',storm_pfx:'! Broadcast Storm / Loop: Bcast '}\
};\
var LANG=(function(){try{var s=localStorage.getItem('lang');if(s==='zh'||s==='en')return s;}catch(e){}return (navigator.language||'').toLowerCase().indexOf('zh')===0?'zh':'en';})();\
function T(k){return (I18N[LANG]&&I18N[LANG][k])||I18N.en[k]||k;}\
function applyLang(){\
document.documentElement.lang=(LANG==='zh'?'zh-CN':'en');\
var b=document.getElementById('langBtn');if(b)b.textContent=(LANG==='zh'?'EN':'中文');\
var els=document.querySelectorAll('[data-i18n]');\
for(var i=0;i<els.length;i++){var k=els[i].getAttribute('data-i18n');if(I18N[LANG][k])els[i].textContent=I18N[LANG][k];}\
var wm=document.getElementById('s_mode');if(wm){wm.textContent=wm.getAttribute('data-m')==='1'?T('mode_b'):T('mode_a');}\
if(window._lastField)renderField(window._lastField);\
}\
function toggleLang(){LANG=(LANG==='zh'?'en':'zh');try{localStorage.setItem('lang',LANG);}catch(e){}applyLang();}\
function renderField(d){\
window._lastField=d;\
var se=document.getElementById('s_eth');\
if(se)se.innerHTML=d.eth_up?'<strong style=\"color:#4caf50;\">'+T('conn')+'</strong>':'<strong style=\"color:#ff5252;\">'+T('disc')+'</strong>';\
var sd=document.getElementById('s_dhcp');\
if(sd)sd.textContent=d.dhcp_mode==='fallback'?T('fallback'):(d.dhcp_mode==='upstream'?T('upstream'):T('idle'));\
var lk=document.getElementById('f_link');\
if(lk)lk.innerHTML=d.eth_up?('<strong style=\"color:#4caf50;\">'+d.eth_speed+'M '+(d.eth_duplex||'')+'</strong>'):'<strong style=\"color:#ff5252;\">'+T('disc')+'</strong>';\
var pps=document.getElementById('f_pps');\
if(pps)pps.innerHTML=(d.storm?'<strong style=\"color:#ff5252;\">':'')+'RX '+d.rx_pps+' &middot; Bcast '+d.bcast_pps+' &middot; Mcast '+d.mcast_pps+' &middot; ARP '+d.arp_pps+' pps'+(d.storm?'</strong>':'');\
var top=document.getElementById('f_top');\
if(top)top.textContent=(d.top_mac&&d.top_pps>0)?(d.top_mac+' ('+d.top_pps+' pps)'):T('idle');\
var sb=document.getElementById('stormBanner');\
if(sb){\
if(d.storm){sb.style.display='block';sb.textContent=T('storm_pfx')+d.bcast_pps+' pps, ARP '+d.arp_pps+' pps'+(d.top_mac?' ('+d.top_mac+')':'');}\
else{sb.style.display='none';}\
}\
var sub=document.getElementById('f_sub');\
if(sub){\
if(d.subnets&&d.subnets.length>0){\
sub.innerHTML=d.subnets.map(function(s){return s.cidr+' ('+s.hosts+(s.hosts===1?T('host'):T('hosts'))+')';}).join('<br>');\
}else{sub.textContent=d.eth_up?T('listening'):T('nolink');}\
}\
var vl=document.getElementById('f_vlan');\
if(vl)vl.textContent=(d.vlans&&d.vlans.length>0)?('VLAN '+d.vlans.join(', ')):T('untagged');\
var nb=document.getElementById('f_nb');\
if(nb){\
if(d.neighbor){var n=d.neighbor;nb.textContent='['+n.proto+'] '+n.sys+(n.port?' / '+n.port:'')+(n.ip?' ('+n.ip+')':'');}\
else{nb.textContent=d.eth_up?T('waiting'):T('nolink');}\
}\
var pc=document.getElementById('f_pcap');\
if(pc)pc.innerHTML=d.pcap_client?'<strong style=\"color:#ffb300;\">'+T('streaming')+'</strong>':(d.pcap_on?'<strong style=\"color:#4caf50;\">'+T('standby')+'</strong>':T('off'));\
}\
applyLang();\
if(document.getElementById('f_link')){\
var _busy=false;\
function poll(){if(_busy)return;_busy=true;fetch('/api/field',{cache:'no-store'}).then(function(r){return r.json();}).then(renderField).catch(function(){}).finally(function(){_busy=false;});}\
poll();setInterval(poll,1500);\
}\
</script>\
</body>\
</html>"
