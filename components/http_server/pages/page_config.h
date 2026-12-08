/* Configuration page template - WT32-ETH01 GeekOps Dual-Mode Bridge */
#include "wifi_config.h"

/* Config Page - Chunked for streaming */
#define CONFIG_CHUNK_HEAD "<!DOCTYPE html><html lang='zh-CN'>\
<head>\
<meta name='viewport' content='width=device-width, initial-scale=1, maximum-scale=1, user-scalable=0'>\
<meta charset='UTF-8'>\
<title>Configuration</title>\
<link rel='icon' href='favicon.png'>\
</head>\
<style>\
* { box-sizing: border-box; margin: 0; padding: 0; }\
body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, 'Helvetica Neue', Arial, sans-serif; background: linear-gradient(135deg, #1a1510 0%, #1e1a12 100%); color: #e0e0e0; padding: 0.5rem; min-height: 100vh; line-height: 1.4; }\
#container { max-width: 520px; margin: 0 auto; padding: 0.85rem; background: rgba(36, 30, 20, 0.92); border-radius: 14px; box-shadow: 0 6px 24px rgba(0, 0, 0, 0.45); }\
.topbar { display: flex; justify-content: space-between; align-items: center; gap: 0.5rem; margin-bottom: 0.55rem; padding-bottom: 0.5rem; border-bottom: 1px solid rgba(255, 179, 0, 0.18); }\
.brand { display: flex; align-items: center; gap: 0.55rem; }\
.brand img { width: 34px; height: 34px; border: none; }\
h1 { font-size: 1.1rem; font-weight: 600; color: #ffb300; }\
.top-acts { display: flex; align-items: center; gap: 0.4rem; }\
.pill-btn { padding: 0.28rem 0.6rem; background: rgba(255, 179, 0, 0.14); color: #ffb300; border: 1px solid rgba(255, 179, 0, 0.35); border-radius: 6px; font-size: 0.78rem; font-weight: 600; cursor: pointer; text-decoration: none; }\
.pill-red { background: rgba(255, 82, 82, 0.14); color: #ff5252; border-color: rgba(255, 82, 82, 0.45); }\
h2 { font-size: 0.95rem; font-weight: 600; color: #ffb300; margin: 0.9rem 0 0.45rem 0; padding-bottom: 0.3rem; border-bottom: 1px solid rgba(255, 179, 0, 0.16); }\
h3 { font-size: 0.86rem; color: #bbb; margin: 0.7rem 0 0.35rem 0; }\
form { margin-bottom: 0.75rem; }\
table { width: 100%; border-collapse: collapse; }\
td { padding: 0.3rem 0; vertical-align: middle; font-size: 0.86rem; }\
td:first-child { color: #999; font-size: 0.82rem; padding-right: 0.5rem; width: 32%; text-align: left; }\
input[type='text'], input[type='password'], input[type='number'], select { width: 100%; background: rgba(40, 30, 15, 0.65); border: 1px solid rgba(255, 179, 0, 0.22); border-radius: 7px; color: #e8e8e8; padding: 0.48rem 0.6rem; font-size: 0.88rem; }\
input:focus, select:focus { outline: none; border-color: #ffb300; }\
input::placeholder { color: #666; }\
select { cursor: pointer; }\
select option { background: #1e1a12; color: #e0e0e0; }\
input[type='checkbox'], input[type='radio'] { -webkit-appearance: none; appearance: none; width: 16px; height: 16px; border: 2px solid rgba(255, 179, 0, 0.35); border-radius: 4px; background: rgba(40, 30, 15, 0.65); cursor: pointer; vertical-align: middle; position: relative; margin-right: 0.25rem; }\
input[type='radio'] { border-radius: 50%; }\
input[type='checkbox']:checked, input[type='radio']:checked { background: #ffb300; border-color: #ffb300; }\
input[type='checkbox']:checked::after { content: ''; position: absolute; left: 3px; top: 0px; width: 5px; height: 9px; border: solid #1a1510; border-width: 0 2px 2px 0; transform: rotate(45deg); }\
input[type='radio']:checked::after { content: ''; position: absolute; left: 3px; top: 3px; width: 6px; height: 6px; border-radius: 50%; background: #1a1510; }\
.ok-button, .red-button { border: none; border-radius: 8px; padding: 0.56rem 1rem; font-size: 0.88rem; font-weight: 600; cursor: pointer; width: 100%; margin-top: 0.3rem; }\
.ok-button { background: linear-gradient(135deg, #f7971e 0%, #ffd200 100%); color: #1a1510; }\
.red-button { background: linear-gradient(135deg, #e65100 0%, #bf360c 100%); color: #fff; }\
small { display: block; color: #888; font-size: 0.78rem; margin-top: 0.35rem; line-height: 1.35; }\
details.adv-box { margin-top: 0.9rem; border: 1px solid rgba(255, 179, 0, 0.2); border-radius: 10px; padding: 0.55rem 0.75rem; background: rgba(25, 20, 12, 0.55); }\
details.adv-box > summary { cursor: pointer; font-size: 0.88rem; font-weight: 600; color: #ffb300; list-style: none; display: flex; justify-content: space-between; align-items: center; }\
details.adv-box > summary::-webkit-details-marker { display: none; }\
details.adv-box > summary::after { content: '+'; font-size: 1.05rem; color: #ffb300; }\
details.adv-box[open] > summary::after { content: '-'; }\
</style>\
<body>\
<div id='container'>\
<div class='topbar'>\
<div class='brand'>\
<a href='/'><img src='/favicon.png' alt='Home'></a>\
<h1 data-i18n='cfg_title'>Configuration</h1>\
</div>\
<div class='top-acts'>\
<button type='button' id='langBtn' class='pill-btn' onclick='toggleLang()'>EN</button>"

/* After logout section */
#define CONFIG_CHUNK_SCRIPT "\
</div></div>\
<script>\
var qs = window.location.search.substr(1);\
var formSubmitted = qs.indexOf('ap_ssid=') !== -1 || qs.indexOf('reset=') !== -1 || qs.indexOf('disable_interface=') !== -1 || qs.indexOf('hostname=') !== -1 || qs.indexOf('pcap_save=') !== -1 || qs.indexOf('field_save=') !== -1;\
if (formSubmitted) {\
document.getElementById('container').style.display = 'none';\
document.body.innerHTML ='<div id=\"container\"><h1>WT32-ETH01</h1><p style=\"text-align:center; margin: 1.5rem 0; color: #ffb300;\">Settings saved! Rebooting...</p></div>';\
setTimeout(\"location.href = '/'\", 10000);\
}\
</script>"

/* Field-Ops Dual Mode & Auto Fallback DHCP section (Primary / Top) */
#define CONFIG_CHUNK_FIELD_OPS "\
<h2 data-i18n='sec_field'>Field Ops &amp; Dual Mode</h2>\
<form action='' method='GET'>\
<input type='hidden' name='field_save' value='1'/>\
<table>\
<tr><td data-i18n='lbl_mode'>Work Mode</td><td>\
<label style='display:inline-block;margin-right:0.7rem;'><input type='radio' name='op_mode' value='0' %s><span data-i18n='opt_bridge'>L2 Bridge</span></label>\
<label style='display:inline-block;'><input type='radio' name='op_mode' value='1' %s><span data-i18n='opt_share'>Hotspot Share</span></label>\
</td></tr>\
<tr><td data-i18n='lbl_adhcp'>Wi-Fi DHCP</td><td>\
<label style='margin-right:0.7rem;'><input type='radio' name='auto_dhcp' value='1' %s><span data-i18n='opt_fb'>Auto Fallback</span></label>\
<label><input type='radio' name='auto_dhcp' value='0' %s><span data-i18n='opt_off'>Off</span></label>\
</td></tr>\
<tr><td data-i18n='lbl_hssid'>Hotspot SSID</td><td><input type='text' name='sta_ssid' value='%s' placeholder='Phone hotspot name'/></td></tr>\
<tr><td data-i18n='lbl_hpw'>Hotspot Pass</td><td><input type='password' name='sta_passwd' value='' placeholder='(unchanged if empty)'/></td></tr>\
<tr><td></td><td><button type='submit' class='ok-button' data-i18n='btn_save_rb'>Save &amp; Reboot</button></td></tr>\
</table>\
<small data-i18n='hint_field'>Bridge: Wi-Fi-only fallback DHCP (10.254.254.x, no gateway, zero ETH leakage). Hotspot: shares phone 4G/5G to ETH 192.168.50.x, auto-reverts in 30s if unreachable.</small>\
</form>"

/* AP Settings section */
#define CONFIG_CHUNK_AP "\
<h2 data-i18n='sec_ap'>Access Point Settings</h2>\
<form action='' method='GET'>\
<table>\
<tr><td data-i18n='lbl_ssid'>SSID</td><td><input type='text' name='ap_ssid' value='%s' placeholder='Network name'/></td></tr>\
<tr><td data-i18n='lbl_pw'>Password</td><td><input type='text' id='ap_pw' name='ap_password' placeholder='unchanged' oninput=\"document.getElementById('ap_op').checked=false;\"/></td></tr>\
<tr><td data-i18n='lbl_ch'>Channel</td><td><input type='number' name='ap_channel' min='0' max='%d' value='%d' style='width:4.5em'/> <span style='color:#888;font-size:0.78rem;'>(0 = auto)</span></td></tr>\
<tr><td data-i18n='lbl_cc'>Country</td><td><input type='text' name='wifi_cc' maxlength='2' value='%s' style='width:4.5em'/> <span style='color:#888;font-size:0.78rem;'>(CN/US/01)</span></td></tr>\
<tr><td data-i18n='lbl_sec'>Security</td><td><select name='ap_auth'><option value='0' %s>WPA2/WPA3</option><option value='1' %s>WPA2 only</option><option value='2' %s>WPA3 only</option></select></td></tr>\
<tr><td data-i18n='lbl_en'>Enabled</td><td><input type='checkbox' name='ap_enable' value='1' %s></td></tr>\
<tr><td data-i18n='lbl_opt'>Options</td><td><label style='margin-right:0.6rem;'><input type='checkbox' id='ap_op' name='ap_open' value='1' %s onchange=\"if(this.checked)document.getElementById('ap_pw').value='';\"><span style='color:#aaa;font-size:0.8rem;' data-i18n='opt_open'>Open</span></label><label><input type='checkbox' name='ap_hidden' value='1' %s><span style='color:#aaa;font-size:0.8rem;' data-i18n='opt_hid'>Hidden</span></label></td></tr>\
<tr><td></td><td><button type='submit' class='ok-button' data-i18n='btn_save_rb'>Save &amp; Reboot</button></td></tr>\
</table>\
</form>"

/* Device management section (OTA + Reboot) */
#define CONFIG_CHUNK_TAIL "\
<h2 data-i18n='sec_dev'>Device Management</h2>\
<div id='mainContent'>\
<h3 data-i18n='sec_ota'>Firmware Update (OTA)</h3>"

/* OTA info streamed dynamically here */
#define CONFIG_CHUNK_TAIL2 "\
<table>\
<tr><td data-i18n='lbl_upload'>Upload</td><td>\
<label style='display:inline-block;padding:0.45rem 0.75rem;background:rgba(22,33,62,0.6);border:1px solid rgba(0,217,255,0.22);border-radius:7px;color:#e0e0e0;font-size:0.84rem;cursor:pointer;margin-bottom:0.35rem;'>\
<input type='file' id='otaFile' accept='.bin' style='display:none;'/>\
<span id='otaFileName' data-i18n='lbl_choose'>Choose .bin file...</span>\
</label><br/>\
<button type='button' onclick='uploadOTA()' class='ok-button' data-i18n='btn_ota'>Upload Firmware</button>\
<div id='otaProgress' style='margin-top:0.4rem;'>\
<div id='otaBar' style='display:none;height:5px;background:rgba(255,179,0,0.2);border-radius:3px;overflow:hidden;'>\
<div id='otaBarFill' style='height:100%;width:0;background:#ffb300;transition:width 0.3s;'></div>\
</div>\
</div>\
<div id='otaStatus' style='margin-top:0.35rem;font-size:0.84rem;'></div>\
</td></tr>\
</table>\
<form action='' method='GET' style='margin-top:0.4rem;'>\
<table>\
<tr><td data-i18n='lbl_reboot'>Reboot</td><td><button type='submit' name='reset' value='1' class='red-button' data-i18n='btn_reboot'>Reboot Now</button></td></tr>\
</table>\
</form>\
</div>\
<div id='rebootScreen' style='display:none;text-align:center;padding:1.5rem 0;'>\
<h2 style='color:#4caf50;border:none;' id='rebootTitle'>Success</h2>\
<p style='font-size:0.95rem;margin:0.4rem 0;' id='rebootMsg'>The device is rebooting...</p>\
<p style='font-size:1.4rem;font-weight:bold;color:#ffb300;' id='countdown'></p>\
<p style='color:#888;font-size:0.84rem;' id='rebootHint'>Redirecting to home page...</p>\
</div>\
<script>\
document.getElementById('otaFile').addEventListener('change',function(){document.getElementById('otaFileName').textContent=this.files[0]?this.files[0].name:'Choose .bin file...';});\
function uploadOTA(){\
var f=document.getElementById('otaFile').files[0];\
if(!f){document.getElementById('otaStatus').textContent='Select a .bin file first.';return;}\
if(!f.name.endsWith('.bin')){document.getElementById('otaStatus').innerHTML='<span style=\"color:#ff5252;\">Please select a .bin file</span>';return;}\
document.getElementById('otaStatus').textContent='Uploading...';\
document.getElementById('otaBar').style.display='block';\
var xhr=new XMLHttpRequest();\
xhr.open('POST','/api/ota-upload',true);\
xhr.upload.onprogress=function(e){if(e.lengthComputable){var pct=Math.round(e.loaded/e.total*100);document.getElementById('otaBarFill').style.width=pct+'%';document.getElementById('otaStatus').textContent='Uploading... '+pct+'%';}};\
xhr.onload=function(){\
try{var d=JSON.parse(xhr.responseText);\
if(d.ok){\
document.getElementById('mainContent').style.display='none';\
var adv=document.getElementById('advBox');if(adv)adv.style.display='none';\
document.getElementById('rebootScreen').style.display='block';\
document.getElementById('rebootTitle').textContent='Firmware Updated';\
document.getElementById('rebootMsg').textContent='The device is rebooting with new firmware.';\
var c=10;var el=document.getElementById('countdown');\
var t=setInterval(function(){c--;el.textContent=c;if(c<=0){clearInterval(t);window.location.href='/';}},1000);\
}else{\
document.getElementById('otaBarFill').style.width='0';document.getElementById('otaBar').style.display='none';\
document.getElementById('otaStatus').innerHTML='<span style=\"color:#ff5252;\">'+d.msg+'</span>';\
}}catch(e){document.getElementById('otaStatus').innerHTML='<span style=\"color:#ff5252;\">Upload failed</span>';}\
};\
xhr.onerror=function(){document.getElementById('otaStatus').innerHTML='<span style=\"color:#ff5252;\">Connection error</span>';};\
xhr.send(f);\
}\
function factoryReset(){\
if(!confirm('Factory reset will erase ALL settings and reboot. Continue?'))return;\
var st=document.getElementById('frStatus');st.textContent='Resetting...';\
var xhr=new XMLHttpRequest();\
xhr.open('POST','/api/factory-reset',true);\
xhr.onload=function(){\
try{var d=JSON.parse(xhr.responseText);\
if(d.ok){\
document.getElementById('mainContent').style.display='none';\
var adv=document.getElementById('advBox');if(adv)adv.style.display='none';\
document.getElementById('rebootScreen').style.display='block';\
document.getElementById('rebootTitle').textContent='Factory Reset Done';\
document.getElementById('rebootMsg').textContent='All settings were erased and the device is rebooting.';\
document.getElementById('rebootHint').textContent='Reconnect to esp32-bridge.';\
}else{st.innerHTML='<span style=\"color:#ff5252;\">'+d.msg+'</span>';}\
}catch(e){st.innerHTML='<span style=\"color:#ff5252;\">Reset failed (HTTP '+xhr.status+')</span>';}\
};\
xhr.onerror=function(){st.innerHTML='<span style=\"color:#ff5252;\">Connection error</span>';};\
xhr.send();\
}\
</script>"

/* Collapsible Advanced & Diagnostics wrapper */
#define CONFIG_CHUNK_ADV_START "\
<details id='advBox' class='adv-box'>\
<summary data-i18n='sec_adv'>Advanced &amp; Diagnostics (PCAP / SSH / Reset)</summary>"

/* PCAP Capture section */
#define CONFIG_CHUNK_PCAP "\
<h2 data-i18n='sec_pcap'>Packet Capture (PCAP)</h2>\
<form action='' method='GET'>\
<input type='hidden' name='pcap_save' value='1'/>\
<table>\
<tr><td data-i18n='lbl_cap'>Capture</td><td>\
<label style='margin-right:0.7rem;'><input type='radio' name='pcap_enabled' value='1' %s><span data-i18n='opt_on'>Enabled</span></label>\
<label><input type='radio' name='pcap_enabled' value='0' %s><span data-i18n='opt_dis'>Disabled</span></label>\
</td></tr>\
<tr><td data-i18n='lbl_snap'>Snaplen</td><td><input type='number' name='pcap_snaplen' value='%d' min='64' max='1600' style='width:5.5em'/> bytes</td></tr>\
<tr><td></td><td><button type='submit' class='ok-button' data-i18n='btn_save'>Save</button></td></tr>\
</table>\
<small style='font-family:monospace;'>nc %s 19000 | tshark -r -</small>\
</form>"

/* Remote Console section (SSH) */
#define CONFIG_CHUNK_RC "\
<h2 data-i18n='sec_rc'>Remote Console (SSH)</h2>\
<form action='' method='GET'>\
<input type='hidden' name='rc_save' value='1'/>\
<table>\
<tr><td data-i18n='lbl_svc'>Service</td><td>\
<label style='margin-right:0.7rem;'><input type='radio' name='rc_enabled' value='1' %s><span data-i18n='opt_on'>Enabled</span></label>\
<label><input type='radio' name='rc_enabled' value='0' %s><span data-i18n='opt_dis'>Disabled</span></label>\
</td></tr>\
<tr><td data-i18n='lbl_st'>Status</td><td><strong style='color: %s;'>%s</strong>%s</td></tr>\
<tr><td data-i18n='lbl_port'>Port</td><td><input type='number' name='rc_port' value='%d' min='1' max='65535' style='width:5.5em'/></td></tr>\
<tr><td data-i18n='lbl_bind'>Bind</td><td>\
<label style='margin-right:0.7rem;'><input type='checkbox' name='rc_bind_ap' value='1' %s>WiFi</label>\
<label><input type='checkbox' name='rc_bind_eth' value='1' %s>ETH</label>\
</td></tr>\
<tr><td data-i18n='lbl_to'>Idle Timeout</td><td><input type='number' name='rc_timeout' value='%lu' min='0' max='86400' style='width:5.5em'/> s</td></tr>\
<tr><td>Host Key</td><td><code style='font-size:0.76rem;word-break:break-all;'>%s</code></td></tr>\
<tr><td></td><td><button type='submit' class='ok-button' data-i18n='btn_save'>Save</button></td></tr>\
</table>\
</form>"

/* Hostname section */
#define CONFIG_CHUNK_HOSTNAME "\
<h2 data-i18n='sec_host'>Hostname</h2>\
<form action='' method='GET'>\
<table>\
<tr><td data-i18n='lbl_host'>Hostname</td><td><input type='text' name='hostname' value='%s' placeholder='%s'/></td></tr>\
<tr><td></td><td><button type='submit' class='ok-button' data-i18n='btn_save_rb'>Save &amp; Reboot</button></td></tr>\
</table>\
</form>"

/* Danger Zone */
#define CONFIG_CHUNK_DANGER "\
<div id='dangerZone' style='margin-top:0.8rem;padding:0.7rem;background:rgba(255,152,0,0.12);border:1px solid #ff9800;border-radius:8px;'>\
<h2 style='color:#ff9800;margin-top:0;border:none;' data-i18n='sec_danger'>Danger Zone</h2>\
<form action='' method='GET' style='margin-bottom:0.4rem;'>\
<table>\
<tr><td style='color:#ff8a65;font-weight:600;' data-i18n='lbl_disweb'>Disable Web</td>\
<td><button type='submit' name='disable_interface' value='1' class='red-button' onclick='return confirm(\"Disable web UI? Only console can re-enable it.\");' data-i18n='btn_disweb'>Disable</button></td></tr>\
</table>\
</form>\
<table>\
<tr><td style='color:#ff8a65;font-weight:600;' data-i18n='lbl_freset'>Factory Reset</td>\
<td><button type='button' onclick='factoryReset()' class='red-button' data-i18n='btn_freset'>Factory Reset</button>\
<div id='frStatus' style='margin-top:0.3rem;font-size:0.82rem;'></div></td></tr>\
</table>\
</div>"

#define CONFIG_CHUNK_ADV_END "</details>"

/* Footer + compact bilingual i18n */
#define CONFIG_CHUNK_FOOTER "\
<div style='margin-top: 0.9rem; text-align: center;'>\
<a href='/' style='display:inline-block;padding:0.55rem 1.8rem;background:linear-gradient(135deg,#f7971e 0%,#ffd200 100%);color:#1a1510;border-radius:8px;text-decoration:none;font-size:0.88rem;font-weight:600;' data-i18n='btn_home'>Home</a>\
</div>\
</div>\
<script>\
var CI18N={\
zh:{cfg_title:'系统配置',logout:'退出',sec_field:'外勤双模与兜底 DHCP',lbl_mode:'工作模式',opt_bridge:'L2 透明网桥',opt_share:'热点共享 (手机→网口)',lbl_adhcp:'无线兜底 DHCP',opt_fb:'自动兜底',opt_off:'关闭',lbl_hssid:'手机热点名',lbl_hpw:'热点密码',btn_save_rb:'保存并重启',btn_save:'保存',hint_field:'网桥模式：无上级 DHCP 时仅向 Wi-Fi 手机发 10.254.254.x（无网关、零有线泄露）。热点模式：把手机流量共享给网口 192.168.50.x，30 秒连不上自动回退网桥。',sec_ap:'无线热点 (AP) 设置',lbl_ssid:'热点名称',lbl_pw:'热点密码',lbl_ch:'信道',lbl_cc:'国家码',lbl_sec:'加密方式',lbl_en:'启用 AP',lbl_opt:'选项',opt_open:'开放无密',opt_hid:'隐藏 SSID',sec_dev:'设备与固件管理',sec_ota:'网页 OTA 升级',lbl_upload:'选择固件',lbl_choose:'选择 .bin 文件...',btn_ota:'上传并升级',lbl_reboot:'设备重启',btn_reboot:'立即重启',sec_adv:'高级与诊断 (抓包 / SSH / 重置)',sec_pcap:'实时抓包 (PCAP)',lbl_cap:'抓包服务',opt_on:'启用',opt_dis:'禁用',lbl_snap:'截断长度',sec_rc:'远程终端 (SSH)',lbl_svc:'服务开关',lbl_st:'状态',lbl_port:'端口',lbl_bind:'监听接口',lbl_to:'空闲超时',sec_host:'主机名',lbl_host:'主机名',sec_danger:'危险操作',lbl_disweb:'关闭网页',btn_disweb:'禁用网页后台',lbl_freset:'恢复出厂',btn_freset:'清空全部配置',btn_home:'返回首页'},\
en:{cfg_title:'Configuration',logout:'Logout',sec_field:'Field Ops & Dual Mode',lbl_mode:'Work Mode',opt_bridge:'L2 Bridge',opt_share:'Hotspot Share',lbl_adhcp:'Wi-Fi DHCP',opt_fb:'Auto Fallback',opt_off:'Off',lbl_hssid:'Hotspot SSID',lbl_hpw:'Hotspot Pass',btn_save_rb:'Save & Reboot',btn_save:'Save',hint_field:'Bridge: Wi-Fi-only fallback DHCP (10.254.254.x, no gateway, zero ETH leakage). Hotspot: shares phone 4G/5G to ETH 192.168.50.x, auto-reverts in 30s if unreachable.',sec_ap:'Access Point Settings',lbl_ssid:'SSID',lbl_pw:'Password',lbl_ch:'Channel',lbl_cc:'Country',lbl_sec:'Security',lbl_en:'Enabled',lbl_opt:'Options',opt_open:'Open',opt_hid:'Hidden',sec_dev:'Device Management',sec_ota:'Firmware Update (OTA)',lbl_upload:'Upload',lbl_choose:'Choose .bin file...',btn_ota:'Upload Firmware',lbl_reboot:'Reboot',btn_reboot:'Reboot Now',sec_adv:'Advanced & Diagnostics (PCAP / SSH / Reset)',sec_pcap:'Packet Capture (PCAP)',lbl_cap:'Capture',opt_on:'Enabled',opt_dis:'Disabled',lbl_snap:'Snaplen',sec_rc:'Remote Console (SSH)',lbl_svc:'Service',lbl_st:'Status',lbl_port:'Port',lbl_bind:'Bind',lbl_to:'Idle Timeout',sec_host:'Hostname',lbl_host:'Hostname',sec_danger:'Danger Zone',lbl_disweb:'Disable Web',btn_disweb:'Disable',lbl_freset:'Factory Reset',btn_freset:'Factory Reset',btn_home:'Home'}\
};\
var LANG=(function(){try{var s=localStorage.getItem('lang');if(s==='zh'||s==='en')return s;}catch(e){}return (navigator.language||'').toLowerCase().indexOf('zh')===0?'zh':'en';})();\
function applyLang(){\
document.documentElement.lang=(LANG==='zh'?'zh-CN':'en');\
var b=document.getElementById('langBtn');if(b)b.textContent=(LANG==='zh'?'EN':'中文');\
var els=document.querySelectorAll('[data-i18n]');\
for(var i=0;i<els.length;i++){var k=els[i].getAttribute('data-i18n');if(CI18N[LANG][k])els[i].textContent=CI18N[LANG][k];}\
}\
function toggleLang(){LANG=(LANG==='zh'?'en':'zh');try{localStorage.setItem('lang',LANG);}catch(e){}applyLang();}\
applyLang();\
</script>\
</body>\
</html>"
