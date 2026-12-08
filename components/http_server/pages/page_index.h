/* Index page template - ESP32 Ethernet-WiFi Bridge status */

#define INDEX_TITLE "ESP32 Ethernet-WiFi Bridge"

/* Index Page - Chunked for streaming */
#define INDEX_CHUNK_HEAD "<html>\
<head>\
<meta name='viewport' content='width=device-width, initial-scale=1, maximum-scale=1, user-scalable=0'>\
<meta charset='UTF-8'>\
<title>" INDEX_TITLE "</title>\
<link rel='icon' href='favicon.png'>\
</head>\
<style>\
* {\
box-sizing: border-box;\
margin: 0;\
padding: 0;\
}\
\
body {\
font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'Helvetica Neue', Arial, sans-serif;\
background: linear-gradient(135deg, #1a1510 0%, #1e1a12 100%);\
color: #e0e0e0;\
padding: 1rem;\
min-height: 100vh;\
line-height: 1.6;\
}\
\
h1 {\
font-size: 1.75rem;\
font-weight: 600;\
color: #ffb300;\
margin-bottom: 0.5rem;\
text-align: center;\
text-shadow: 0 0 20px rgba(255, 179, 0, 0.3);\
}\
\
h2 {\
font-size: 1.25rem;\
font-weight: 500;\
color: #ffb300;\
margin: 1.5rem 0 1rem 0;\
}\
\
#container {\
max-width: 600px;\
margin: 0 auto;\
padding: 1.5rem;\
background: rgba(36, 30, 20, 0.9);\
border-radius: 16px;\
box-shadow: 0 8px 32px rgba(0, 0, 0, 0.4);\
backdrop-filter: blur(10px);\
}\
\
.status-table {\
background: rgba(40, 30, 15, 0.6);\
border-radius: 12px;\
padding: 1rem;\
margin: 1rem 0;\
border: 1px solid rgba(255, 179, 0, 0.1);\
}\
\
.status-table table {\
width: 100%;\
border-collapse: collapse;\
}\
\
.status-table td {\
padding: 0.75rem 0.5rem;\
font-size: 0.95rem;\
border-bottom: 1px solid rgba(255, 255, 255, 0.05);\
}\
\
.status-table tr:last-child td {\
border-bottom: none;\
}\
\
.status-table td:first-child {\
color: #888;\
text-align: right;\
padding-right: 1rem;\
width: 45%;\
font-size: 0.9rem;\
}\
\
.status-table td:last-child {\
color: #e0e0e0;\
font-weight: 500;\
}\
\
.button-container {\
display: grid;\
grid-template-columns: 1fr;\
gap: 1rem;\
margin: 2rem 0 1rem 0;\
}\
\
.nav-button {\
background: linear-gradient(135deg, #f7971e 0%, #ffd200 100%);\
color: #1a1510;\
border: none;\
border-radius: 12px;\
padding: 1.25rem 1rem;\
font-size: 1rem;\
font-weight: 600;\
text-decoration: none;\
display: flex;\
align-items: center;\
justify-content: center;\
cursor: pointer;\
transition: all 0.3s ease;\
box-shadow: 0 4px 15px rgba(247, 151, 30, 0.4);\
text-align: center;\
}\
\
.nav-button:hover {\
transform: translateY(-2px);\
box-shadow: 0 6px 20px rgba(247, 151, 30, 0.6);\
}\
\
.nav-button:active {\
transform: translateY(0);\
}\
\
@media (max-width: 600px) {\
body {\
padding: 0.5rem;\
}\
\
#container {\
padding: 1rem;\
border-radius: 12px;\
}\
\
h1 {\
font-size: 1.5rem;\
}\
\
h2 {\
font-size: 1.1rem;\
}\
\
.status-table td {\
padding: 0.5rem 0.25rem;\
font-size: 0.85rem;\
}\
\
.status-table td:first-child {\
width: 50%;\
font-size: 0.8rem;\
}\
}\
</style>\
<body>\
<div id='container'>\
<div style='display: flex; justify-content: space-between; align-items: center; margin-bottom: 0.5rem;'>\
<div style='display: flex; align-items: center;'>\
<a href='/' style='display: inline-block; margin-right: 1rem;'><img src='/favicon.png' alt='Home' style='width: 64px; height: 64px; border: none;'></a>\
<h1 style='margin: 0;'>" INDEX_TITLE "</h1>\
</div>"
/* Logout button streamed here */

#define INDEX_CHUNK_STATUS_OPEN "\
</div>\
<h2>Bridge Status</h2>\
<div class='status-table'>\
<table>"
/* Status rows streamed here */

#define INDEX_CHUNK_STATUS_CLOSE "\
</table>\
</div>"

#define INDEX_CHUNK_FIELD_LIVE "\
<h2>Field Diagnostics <span style='font-size:0.75rem;color:#4caf50;font-weight:400;'>(Live)</span></h2>\
<div id='stormBanner' style='display:none;background:rgba(211,47,47,0.22);border:1px solid #ff5252;color:#ff8a80;border-radius:10px;padding:0.7rem 0.9rem;margin-bottom:0.75rem;font-size:0.9rem;font-weight:600;'></div>\
<div class='status-table' style='margin-top:0.5rem;'>\
<table>\
<tr><td>Link Speed:</td><td id='f_link'>-</td></tr>\
<tr><td>Wired Traffic:</td><td id='f_pps'>-</td></tr>\
<tr><td>Top Talker:</td><td id='f_top' style='font-family:monospace;font-size:0.85rem;'>-</td></tr>\
<tr><td>Active Subnets:</td><td id='f_sub' style='font-family:monospace;font-size:0.85rem;'>Listening...</td></tr>\
<tr><td>VLAN Tags:</td><td id='f_vlan'>Untagged</td></tr>\
<tr><td>Switch (LLDP/CDP):</td><td id='f_nb' style='font-size:0.85rem;'>Waiting...</td></tr>\
<tr><td>PCAP (:19000):</td><td id='f_pcap'>-</td></tr>\
</table>\
</div>\
<script>\
(function(){\
var busy=false;\
function poll(){\
if(busy)return;busy=true;\
fetch('/api/field',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){\
var lk=document.getElementById('f_link');\
if(lk)lk.innerHTML=d.eth_up?('<strong style=\"color:#4caf50;\">'+d.eth_speed+'M '+(d.eth_duplex||'')+'</strong>'):'<strong style=\"color:#ff5252;\">Disconnected</strong>';\
var pps=document.getElementById('f_pps');\
if(pps)pps.innerHTML=(d.storm?'<strong style=\"color:#ff5252;\">':'')+'RX '+d.rx_pps+' &middot; Bcast '+d.bcast_pps+' &middot; Mcast '+d.mcast_pps+' &middot; ARP '+d.arp_pps+' pps'+(d.storm?'</strong>':'');\
var top=document.getElementById('f_top');\
if(top)top.textContent=(d.top_mac&&d.top_pps>0)?(d.top_mac+' ('+d.top_pps+' pps)'):'Idle';\
var sb=document.getElementById('stormBanner');\
if(sb){\
if(d.storm){sb.style.display='block';sb.textContent='! Broadcast Storm / Loop Suspected: Bcast '+d.bcast_pps+' pps, ARP '+d.arp_pps+' pps'+(d.top_mac?' (Top: '+d.top_mac+')':'');}\
else{sb.style.display='none';}\
}\
var sub=document.getElementById('f_sub');\
if(sub){\
if(d.subnets&&d.subnets.length>0){\
sub.innerHTML=d.subnets.map(function(s){return s.cidr+' ('+s.hosts+(s.hosts===1?' host)':' hosts)');}).join('<br>');\
}else{sub.textContent=d.eth_up?'Listening...':'No link';}\
}\
var vl=document.getElementById('f_vlan');\
if(vl)vl.textContent=(d.vlans&&d.vlans.length>0)?('VLAN '+d.vlans.join(', ')):'Untagged';\
var nb=document.getElementById('f_nb');\
if(nb){\
if(d.neighbor){\
var n=d.neighbor;\
var txt='['+n.proto+'] '+n.sys+(n.port?' / '+n.port:'')+(n.ip?' ('+n.ip+')':'');\
nb.textContent=txt;\
}else{nb.textContent=d.eth_up?'Waiting (30-60s)...':'No link';}\
}\
var pc=document.getElementById('f_pcap');\
if(pc)pc.innerHTML=d.pcap_client?'<strong style=\"color:#ffb300;\">Streaming</strong>':(d.pcap_on?'<strong style=\"color:#4caf50;\">Standby</strong>':'Off');\
}).catch(function(){}).finally(function(){busy=false;});\
}\
poll();setInterval(poll,1500);\
})();\
</script>"

#define INDEX_CHUNK_BUTTONS "\
<div class='button-container'>\
<a href='/config' class='nav-button'>Configuration</a>\
</div>"
/* Auth UI streamed here */

#define INDEX_CHUNK_TAIL "\
<div style='margin-top: 2rem; padding-top: 1rem; border-top: 1px solid rgba(255, 255, 255, 0.1); text-align: center;'>\
<span style='color: #666; font-size: 0.75rem; font-family: monospace;'>v%s | Build: %s %s | ESP-IDF: "\
IDF_VER\
" | <a href='https://github.com/martin-ger/esp32_eth_wifi_bridge' target='_blank' rel='noopener' style='color: #ffb300; text-decoration: none;'>Source</a></span>\
</div>\
</div>\
</body>\
</html>"

