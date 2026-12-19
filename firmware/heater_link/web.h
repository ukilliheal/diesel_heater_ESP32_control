// Web page for heater_link: live status and Start / Stop. Served on the home network only, at
// http://heater.local/ or the board's IP. There is no login, so don't expose it to the internet.
// Included from heater_link.ino after the globals it reads (lastHtr, displayFrame, commands).
#pragma once

#include <ESPmDNS.h>
#include <WebServer.h>

#include "auth.h"
#include "changelog.h"

namespace ota {
bool ready();  // ota.h, included after this file
bool heaterSafe();
extern bool mdnsAnnounced;
}
namespace upd {  // gitea_update.h, included after this file
String statusFields();
bool check(bool install);
void setAuto(bool on);
extern String lastResult;
}

namespace web {

WebServer server(80);
bool started = false, mdnsStarted = false;
uint32_t rebootAt = 0;  // set by Restart on the page; web::loop restarts once the reply has gone

const char kPage[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Diesel heater</title>
<style>
:root{color-scheme:light dark;--bg:#111;--card:#1c1c1e;--fg:#eee;--mut:#999;--ok:#30a46c;--warn:#f5a623;--bad:#e5484d;--acc:#3e63dd;--heat:#f76b15;--s1:#338ced;--grid:rgba(255,255,255,.09);--band:rgba(255,255,255,.07);--line:rgba(128,128,128,.25)}
@media (prefers-color-scheme:light){:root{--bg:#f4f4f5;--card:#fff;--fg:#111;--mut:#666;--s1:#257de0;--grid:rgba(0,0,0,.08);--band:rgba(0,0,0,.05)}}
.rng{display:flex;gap:4px}.rng button{flex:none;font-size:13px;padding:4px 10px;background:none;border:1px solid var(--mut);color:var(--fg)}.rng button.on{background:var(--acc);border-color:var(--acc);color:#fff}
.ch{position:relative;margin-top:10px}.ch .hd{display:flex;justify-content:space-between;font-size:13px;color:var(--mut)}.ch .hd b{color:var(--fg);font-weight:600}
.ch svg{display:block;width:100%;touch-action:pan-y}.ch text{fill:var(--mut);font-size:10px}
#log{height:300px;overflow-y:auto;margin-top:8px;padding:8px;border-radius:8px;background:var(--bg);font:12px/1.5 ui-monospace,SFMono-Regular,Menlo,monospace;white-space:pre-wrap;word-break:break-word}
#log .w{color:var(--warn)}#log .d{color:var(--mut)}#log .t{color:var(--mut)}
.lb{flex:none;font-size:13px;padding:4px 10px;background:none;border:1px solid var(--mut);color:var(--fg)}
#tip{position:absolute;pointer-events:none;display:none;background:var(--bg);border:1px solid var(--mut);border-radius:8px;padding:6px 8px;font-size:12px;line-height:1.5;white-space:nowrap;z-index:2}
body{margin:0;font:16px/1.4 -apple-system,system-ui,sans-serif;background:var(--bg);color:var(--fg)}
main{max-width:560px;margin:0 auto;padding:16px 16px 88px}
h1{font-size:20px;font-weight:600;margin:4px 0 12px}
.card{background:var(--card);border-radius:12px;padding:14px 16px;margin-bottom:12px}
.state{font-size:22px;font-weight:600}.sub{color:var(--mut);font-size:13px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:10px}
.k{color:var(--mut);font-size:13px}.v{font-size:22px;font-weight:600}
.row{display:flex;gap:10px}
button{flex:1;font-size:18px;font-weight:600;padding:14px;border:0;border-radius:10px;color:#fff;cursor:pointer}
button:disabled{opacity:.35;cursor:default}
.ghost{background:none;border:1px solid var(--mut);color:var(--fg)}
.fault{color:var(--bad);font-weight:600}.stale{color:var(--warn)}
.days{display:flex;gap:4px;margin:8px 0}.days button{flex:1;font-size:14px;padding:8px 0;background:none;border:1px solid var(--mut);color:var(--fg)}
.days button.on{background:var(--acc);border-color:var(--acc);color:#fff}
.f{display:flex;align-items:center;gap:8px;margin:8px 0}.f label{flex:1;color:var(--mut);font-size:14px}
input,select{font:inherit;font-size:16px;padding:6px 8px;border-radius:8px;border:1px solid var(--mut);background:var(--bg);color:var(--fg)}
#unit{background:none;border:1px solid var(--mut);color:var(--fg);flex:none;font-size:13px;padding:4px 10px}
.dial{position:relative;width:240px;max-width:100%;margin:0 auto}.dial svg{display:block;width:100%}
.dial .c{position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center;text-align:center;pointer-events:none}
#big{font-size:64px;font-weight:300;line-height:1;letter-spacing:-2px}#bigk{color:var(--mut);font-size:14px;margin-top:6px}
#state{text-align:center;margin-top:-18px}#detail,#fault{text-align:center}
#pwr{width:100%;margin-top:14px;font-size:20px}#pwr.start{background:var(--ok)}#pwr.stop{background:var(--bad)}#pwr.wait{background:var(--mut)}
.chips{display:flex;flex-wrap:wrap;gap:8px;margin-bottom:12px}
.chip{flex:none;font-size:14px;font-weight:500;padding:8px 12px;border-radius:999px;background:var(--card);color:var(--fg);border:0}
.chip .k{font-size:12px;margin-right:4px}
.reads{display:flex;flex-wrap:nowrap;gap:6px;margin-bottom:8px}.reads .chip{flex:1 1 0;min-width:0;text-align:center;white-space:nowrap;font-size:13px;padding:6px 8px}.reads .chip .k{font-size:11px}
@media (max-width:520px){.reads .chip{display:flex;flex-direction:column;padding:6px 4px;border-radius:14px}.reads .chip .k{margin:0}}.chip.hot{color:var(--heat)}.chip.wn{color:var(--warn)}
nav{position:fixed;left:0;right:0;bottom:0;background:var(--card);border-top:1px solid var(--line);display:flex;justify-content:center;padding-bottom:env(safe-area-inset-bottom)}
nav a{flex:1;max-width:140px;text-align:center;padding:10px 0 12px;color:var(--mut);text-decoration:none;font-size:13px;font-weight:600}
nav a.on{color:var(--acc)}nav a i{display:block;font-style:normal;font-size:20px;line-height:1.2}
.rnd{flex:none;width:52px;height:52px;padding:0;border-radius:50%;font-size:26px;line-height:1}
.seg{display:flex;gap:0;border:1px solid var(--mut);border-radius:10px;overflow:hidden;max-width:300px;margin:0 auto}.seg button{font-size:15px;padding:8px;border-radius:0;background:none;color:var(--fg)}.seg button.on{background:var(--acc);color:#fff}
.lockbar{border:1px solid var(--warn)}.lockbar.open{border-color:var(--line)}
body.locked main button:not(.loc),body.locked main input:not(.loc),body.locked main select:not(.loc){pointer-events:none;opacity:.35}
.view{display:none}.view.on{display:block}
</style></head><body><main>
<div class="row" style="align-items:center"><h1 style="flex:1" id="hname">Diesel heater</h1><button id="unit" class="loc">°F</button></div>
<div id="lockbar" class="card lockbar" style="display:none"><div id="lbtxt" style="font-weight:600"></div>
 <div id="lbform" class="row" style="align-items:center;margin-top:8px"><input id="lbpw" class="loc" type="password" autocomplete="current-password" placeholder="Password" style="flex:1;min-width:0"><button id="lbgo" class="loc" style="flex:none;background:var(--acc);font-size:15px;padding:8px 14px">Unlock</button></div>
 <button id="lbout" class="lb loc" style="display:none;margin-top:6px">Lock now</button><div class="sub" id="lbmsg"></div></div>

<section class="view on" id="v-home">
<div class="card">
 <div class="dial"><svg viewBox="0 0 240 240" aria-hidden="true"><path id="arcbg" fill="none" stroke="var(--line)" stroke-width="14" stroke-linecap="round"/>
  <path id="arcv" fill="none" stroke="var(--mut)" stroke-width="14" stroke-linecap="round"/><circle id="arcm" r="9" fill="var(--card)" stroke="var(--fg)" stroke-width="3" style="display:none"/></svg>
  <div class="c"><div id="big">–</div><div id="bigk"></div></div></div>
 <div id="tset" class="row" style="align-items:center;margin-top:-6px"><button id="tdn" class="ghost rnd" aria-label="Lower the target">−</button>
  <div style="flex:1;text-align:center"><div class="k">Keep the room at</div><div class="v" id="ttxt">–</div></div><button id="tup" class="ghost rnd" aria-label="Raise the target">+</button></div>
 <div class="state" id="state" style="margin-top:12px">…</div><div class="sub" id="detail"></div><div id="fault"></div>
 <div id="onopts" style="margin-top:12px">
  <div class="seg" id="seg"><button data-m="t" class="on">Thermostat</button><button data-m="r">Just run</button></div>
  <div class="f" style="justify-content:center"><label for="odur" style="flex:none">Run for</label><select id="odur"></select></div></div>
 <button id="pwr" class="start">Turn on</button>
 <div class="sub" id="cmd" style="margin-top:8px;text-align:center"></div>
 <details id="thelp" style="margin-top:10px"><summary class="sub" style="cursor:pointer">Thermostat mode on the display</summary><div class="sub" style="margin-top:6px;line-height:1.5">
 The thermostat works like a home thermostat: it starts the heater when the room cools to the bottom of your range and stops it at the top, for as long as you choose.<br><br>
 <b>It needs the display in thermostat mode.</b> That's the only way to use the display's temperature sensor: in power-level (Hz) mode the display doesn't send the room temperature at all, so this page can't show it or keep the room at a temperature. "Just run" works in either mode.<br><br>
 <b>To switch:</b> on the heater's display, press <b>Settings</b> and <b>Up</b> at the same time. The display then shows a set temperature instead of a power level (Hz). The same press switches it back.<br><br>
 <b>To check:</b> the dial here then shows the room temperature. The display keeps the mode through a power cut.</div></details>
</div>
<div class="reads" id="reads"></div><div class="chips" id="chips"></div>
</section>

<section class="view" id="v-sched">
<div class="card" id="schcard" style="display:none"><div class="row" style="align-items:center"><div class="k" style="flex:1">Schedules</div><div class="sub" id="clock"></div></div>
<div class="v" id="schnext" style="font-size:18px;margin-top:6px">–</div><div class="sub" id="schnote"></div>
<div id="slist" style="margin-top:8px"></div>
<div class="row" style="margin-top:8px"><button id="sadd" style="background:var(--acc)">Add schedule</button></div>
<div id="sedit" style="display:none;margin-top:10px;border-top:1px solid var(--mut);padding-top:8px"><div class="k" id="sedtitle">New schedule</div>
<div class="f"><label for="stime">Start at</label><input type="time" id="stime"></div>
<div class="f"><label for="sdur">Run for</label><select id="sdur"></select></div>
<div class="days" id="sdays"></div><div class="sub" id="daysnote"></div>
<div class="f"><label for="shold">Thermostat: keep the room at a temperature during this time</label><input type="checkbox" id="shold" style="width:22px;height:22px"></div>
<div id="sholdf" style="display:none"><div class="f"><label for="stgt">Keep the room at</label><input type="number" id="stgt" step="1" style="width:80px"><span class="sub hu"></span></div>
<div class="f"><label for="sband">Give or take</label><select id="sband"></select></div></div>
<div class="row" style="margin-top:8px"><button id="ssave" style="background:var(--acc)">Save</button><button id="scancel" class="ghost">Cancel</button></div></div>
<div class="sub" id="smsg" style="margin-top:8px"></div></div>
<div class="sub" id="schnone" style="display:none">This build only listens, so it has no schedules.</div>
</section>

<section class="view" id="v-hist">
<div class="card" id="histcard" style="position:relative"><div class="row" style="align-items:center"><div class="k" style="flex:1">History</div>
<div class="rng" id="rng"><button data-s="3600" class="loc">1 h</button><button data-s="21600" class="on loc">6 h</button><button data-s="86400" class="loc">24 h</button></div></div>
<div class="sub" id="histnote" style="margin-top:4px">Shaded: heater on. Kept on the board since its last restart.</div><div id="charts"></div><div id="tip"></div></div>
</section>

<section class="view" id="v-more">
<div class="card"><div class="k">Heater details</div>
<div class="grid" style="margin-top:8px">
 <div><div class="k">Heat exchanger</div><div class="v" id="hx">–</div></div>
 <div><div class="k">Battery</div><div class="v" id="batt">–</div></div>
 <div><div class="k">Fuel pump</div><div class="v" id="pump">–</div></div>
 <div><div class="k">Fan</div><div class="v" id="fan">–</div></div>
 <div><div class="k">Glow plug</div><div class="v" id="glow">–</div></div>
 <div><div class="k">Level</div><div class="v" id="level">–</div></div>
</div>
<div id="lvlcard" style="display:none;margin-top:10px"><div class="row" style="align-items:center"><button id="ldn" class="ghost" style="flex:none;width:56px">−</button>
 <div style="flex:1;text-align:center"><div class="k">Power level (display in power-level mode)</div><div class="sub" id="lvlnote"></div></div><span id="lvl2" hidden>–</span><button id="lup" class="ghost" style="flex:none;width:56px">+</button></div></div>
<div class="sub" id="age" style="margin-top:8px"></div><div class="sub" id="link"></div></div>
<div class="card" id="setcard"><div class="k">Settings</div>
<div class="f"><label for="tband">Thermostat range (each side of the target)</label><select id="tband"></select></div>
<div class="f"><label for="scap">Run limit (any run, however started)</label><select id="scap"></select></div>
<div class="f"><label for="slvc">Low-battery cutout: no start below (stopping is always allowed)</label><select id="slvc"></select></div>
<div class="f"><label for="stz">Time zone</label><select id="stz"></select></div>
<div class="row"><button id="sset" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Save these settings</button></div>
<div class="sub" id="setmsg" style="margin-top:8px"></div></div>
<div class="card" id="authcard"><div class="k">Password for the controls</div>
<div id="astat" style="font-weight:600;margin-top:6px"></div><div class="sub" id="asub"></div>
<div id="aoff"><div class="f"><label for="anew">New password (6 or more characters)</label><input id="anew" type="password" maxlength="64" autocomplete="new-password" style="width:150px"></div>
 <div class="f"><label for="anew2">Same again</label><input id="anew2" type="password" maxlength="64" autocomplete="new-password" style="width:150px"></div>
 <div class="row"><button id="aon" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Turn on the password</button></div></div>
<div id="aonf" style="display:none"><div class="f"><label for="acur">Current password</label><input id="acur" type="password" maxlength="64" autocomplete="current-password" style="width:150px"></div>
 <div class="f"><label for="achg">New password (to change it)</label><input id="achg" type="password" maxlength="64" autocomplete="new-password" style="width:150px"></div>
 <div class="row"><button id="achgo" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Change password</button><button id="aoffgo" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Turn off the password</button></div>
 <div class="k" style="margin-top:12px">Devices that don't need the password</div><div id="alist" style="margin-top:4px"></div>
 <div class="row" style="align-items:center;margin-top:6px"><input id="aip" maxlength="15" placeholder="IP address" autocapitalize="off" style="width:130px"><button id="aipgo" class="lb">Add</button><button id="ame" class="lb">Add this device</button></div></div>
<div class="sub" id="amsg" style="margin-top:8px"></div>
<div class="sub" style="margin-top:6px">With the password on, anything that changes the heater or the board needs it: turning on or off, the temperature, schedules and every setting. Anyone on the network can still see the readings. A login lasts until 15 minutes after the last control used. The heater's own display and remote always work. Forgot it? Hold the board's BOOT button for 5 seconds to turn the password off. Give an allowlisted device a fixed address in your router. The page is plain HTTP: if you put it on the internet, put HTTPS in front of it (and never allowlist that proxy).</div></div>
<div class="card" id="logcard"><div class="k">Logging and time</div>
<div id="lstat" style="font-weight:600;margin-top:6px"></div><div class="sub" id="lsub"></div>
<div class="f"><label for="lhost">Log server (Splunk HTTP Event Collector)</label><input id="lhost" maxlength="63" autocapitalize="off" spellcheck="false" style="width:150px"></div>
<div class="f"><label for="lport">Port</label><input id="lport" type="number" min="1" max="65535" style="width:90px"></div>
<div class="f"><label for="ltok">Token</label><input id="ltok" type="password" maxlength="64" autocomplete="new-password" spellcheck="false" style="width:170px"></div>
<div class="f"><label for="lntp">Time server (NTP)</label><input id="lntp" maxlength="63" autocapitalize="off" spellcheck="false" style="width:150px"></div>
<div class="row"><button id="lsave" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Save</button><button id="loff" class="ghost" style="flex:none;font-size:14px;padding:6px 12px">Turn logging off</button></div>
<div class="sub" id="lmsg" style="margin-top:8px"></div>
<div class="sub" style="margin-top:6px">Events go over plain HTTP to a Splunk HTTP Event Collector, or anything that accepts the same format. Leave Token empty to keep the saved one; with no token, nothing is sent. The time server sets the board's clock, which schedules need. A build made with home_config.h puts its own values back at every restart.</div></div>
<div class="card"><div class="k">Firmware</div>
<div class="row" style="align-items:center;margin-top:6px"><div id="fw" style="flex:1"></div><button id="upd" class="lb">Check for update</button></div>
<div id="updcard" style="display:none;margin-top:10px"><div id="updtxt" style="font-weight:600"></div><div class="sub" id="updnote"></div>
<div class="row" style="margin-top:8px"><button id="inst" style="background:var(--acc)">Install</button></div></div>
<div class="f"><label for="autoupd">Install updates automatically (checked every 6 h; only while the heater is off)</label><input type="checkbox" id="autoupd" style="width:20px;height:20px"></div>
<div class="sub" id="probnote"></div>
<div class="row" style="margin-top:6px"><button class="lb loc" id="wnbtn">What's new</button></div>
<div id="wncard" style="display:none;margin-top:8px"><div class="row" style="align-items:center"><div class="k" style="flex:1">What's new</div><button class="lb loc" id="wnclose">Close</button></div><div id="wnbody" style="margin-top:6px;font-size:14px"></div></div></div>
<div class="card" id="wificard"><div class="k">This heater and Wi-Fi</div>
<div class="f"><label for="iname">Name of this heater (page heading, browser tab)</label><input id="iname" maxlength="32" style="width:170px"></div>
<div class="f"><label for="imdns">Web address</label><input id="imdns" maxlength="24" style="width:110px" autocapitalize="off" spellcheck="false"><span class="sub">.local</span><button class="lb" id="isave">Save</button></div>
<div class="sub" id="imsg"></div>
<div id="wstat" style="font-weight:600;margin-top:10px"></div><div class="sub" id="wsub"></div>
<div class="row" style="margin-top:8px"><button class="lb" id="wchg">Change network</button><button class="lb" id="wretry" style="display:none">Try home Wi-Fi now</button></div>
<div id="wform" style="display:none;margin-top:8px">
<div class="row" style="align-items:center"><button class="lb" id="wscan">Scan</button><div class="sub" id="wscanmsg" style="flex:1"></div></div>
<div id="wnets" style="margin:6px 0"></div>
<div class="f"><label for="wssid">Network name</label><input id="wssid" maxlength="32" autocomplete="off" style="width:180px"></div>
<div class="f"><label for="wpass">Password</label><input id="wpass" type="password" maxlength="63" autocomplete="new-password" style="width:180px"></div>
<div class="row"><button id="wgo" style="background:var(--acc)">Connect</button><button id="wcancel" class="ghost">Cancel</button></div>
<div class="sub" style="margin-top:6px">The board tries it for up to 30 s and keeps it only if it connects; otherwise it goes back to the current network. If you're on the home network and it moves to another, this page will stop updating: find it on the new network.</div></div>
<div class="f" style="margin-top:10px"><label for="wap">Fallback network password (empty = open network)</label><input id="wap" type="password" maxlength="63" autocomplete="new-password" style="width:140px"><button class="lb" id="wapgo">Save</button></div>
<div class="sub" id="wmsg"></div>
<div class="sub" style="margin-top:4px">If the home network is unavailable for a minute, the board starts its own network (named like the board) at http://192.168.4.1/. An open one lets anyone in range use this page, including Start.</div></div>
<div class="card"><div class="row" style="align-items:center"><div class="k" style="flex:1">Restart the board</div><button class="lb" id="rbt">Restart</button></div>
<div class="sub" id="rbtmsg" style="margin-top:4px">Only while the heater is off: a restart pauses the link, and a running heater would fault. Settings and schedules are kept; history and the event log start again.</div></div>
<div class="card"><div class="row" style="align-items:center"><div class="k" style="flex:1">Event log</div>
<label class="sub" style="display:flex;align-items:center;gap:4px"><input type="checkbox" id="logd" class="loc">Details</label><button class="lb loc" id="logp">Pause</button><button class="lb loc" id="logc">Clear</button></div>
<div id="log" aria-live="off"></div><div class="sub" id="lognote" style="margin-top:4px">Events since the board last restarted (it keeps the last 120). Warnings are marked !.</div></div>
</section>
</main>
<nav><a href="#home" data-v="home" class="on"><i>◉</i>Home</a><a href="#sched" data-v="sched"><i>◷</i>Schedule</a><a href="#hist" data-v="hist"><i>∿</i>History</a><a href="#more" data-v="more"><i>⋯</i>More</a></nav>
<script>
let F=localStorage.unit!=='C',d=null;
const $=id=>document.getElementById(id);
$('unit').onclick=()=>{const st=$('stgt').value,sb=+$('sband').value,stC=st===''?null:uToC(st),tb=+$('tband').value;
 F=!F;localStorage.unit=F?'F':'C';if(stC!=null)$('stgt').value=cToU(stC);if($('sband').options.length)bandOpts($('sband'),sb);if($('tband').options.length)bandOpts($('tband'),tb);
 document.querySelectorAll('.hu').forEach(e=>e.textContent=F?'°F':'°C');render();drawHist()};
function t(c){return F?Math.round(c*9/5+32)+' °F':c+' °C'}
function deg(c){return (F?Math.round(c*9/5+32):Math.round(c))+'°'}
function arcPt(f){const a=(135+270*Math.max(0,Math.min(1,f)))*Math.PI/180;return [120+100*Math.cos(a),120+100*Math.sin(a)]}
function arc(f){f=Math.max(0,Math.min(1,f));if(f<0.004)return '';const [x0,y0]=arcPt(0),[x1,y1]=arcPt(f);return `M${x0} ${y0}A100 100 0 ${f>2/3?1:0} 1 ${x1} ${y1}`}
$('arcbg').setAttribute('d',arc(1));
function chip(txt,k,cls,go){const b=document.createElement(go?'button':'span');b.className='chip'+(cls?' '+cls:'');if(k){const s=document.createElement('span');s.className='k';s.textContent=k;b.appendChild(s)}
 b.appendChild(document.createTextNode(txt));if(go)b.onclick=()=>{location.hash=go};return b}
function render(){if(!d)return;const x=d.data||{};$('unit').textContent=F?'°F':'°C';
 const stale=d.heater_age_ms<0||d.heater_age_ms>5000,st=x.state,s=d.sched,fault=x.err_code>=2;
 const mitm=d.mode==='mitm',thermo=x.mode==='thermostat',fixed=x.mode==='fixed_hz';
 const lvc=s&&s.lvc,low=lvc&&x.supply_v!=null&&st===0&&!stale&&x.supply_v*10<lvc;
 const lv=d.level_override>=0?d.level_override:x.set;
 renderHome(x,stale,st,s,low,fault);
 $('lvlcard').style.display=mitm&&fixed?'block':'none';
 $('lvl2').textContent=lv!=null?lv:'–';
 $('ldn').disabled=$('lup').disabled=!mitm||!fixed||stale;
 $('lvlnote').textContent=d.level_override>=0?'Set here (the display still shows its own number).':'Following the display.';
 // chips: the few things worth a glance
 const ch=$('chips'),rd=$('reads');ch.innerHTML='';rd.innerHTML='';
 if(x.supply_v!=null)rd.appendChild(chip(x.supply_v.toFixed(1)+' V','Battery',low?'wn':'',''));
 const hot=!stale&&st>=1&&st<=8?'hot':'';
 if(x.pump_hz!=null)rd.appendChild(chip(x.pump_hz.toFixed(1)+' Hz','Fuel pump',hot,''));
 if(x.fan_rpm!=null)rd.appendChild(chip(x.fan_rpm+' rpm','Fan',hot,''));
 if(x.hx_c!=null)rd.appendChild(chip(t(x.hx_c),innerWidth<=520?'Heat exch.':'Heat exchanger',hot,''));
 if(s&&!s.run_end){const txt=!s.clock&&s.list.some(e=>e.en)?'Paused: no clock':s.next?'Next '+s.next:'';if(txt)ch.appendChild(chip(txt,'Schedule','','#sched'))}
 if(mitm&&!(d.display_age_ms>=0&&d.display_age_ms<3000))ch.appendChild(chip('not connected','Display','wn','#more'));
 if(d.available)ch.appendChild(chip('v'+d.available+' ready to install','Update','','#more'));
 // details (More)
 $('hx').textContent=x.hx_c!=null?t(x.hx_c):'–';$('batt').textContent=x.supply_v!=null?x.supply_v.toFixed(1)+' V':'–';
 $('pump').textContent=x.pump_hz!=null?x.pump_hz.toFixed(1)+' Hz':'–';$('fan').textContent=x.fan_rpm!=null?x.fan_rpm+' rpm':'–';
 $('glow').textContent=x.glow_a!=null?x.glow_a.toFixed(1)+' A':'–';$('level').textContent=lv!=null?lv:'–';
 $('link').textContent=(mitm?('Display: '+(d.display_age_ms>=0&&d.display_age_ms<3000?'connected':'not heard from')+' · mode: man in the middle'):('Mode: '+d.mode))+' · updates: '+(d.ota_ready?'ready':'paused while the heater runs');
 $('fw').textContent='Version '+d.fw+(d.probation?' (just installed, being checked)':'')+(d.signed?' · only signed updates':'')+(d.available?'':' · '+d.update);
 $('probnote').textContent=d.probation?'New firmware is kept once it has run 1 minute with Wi-Fi. If it crashes or gets no Wi-Fi, the board goes back to the previous version by itself.':'';
 $('updcard').style.display=d.available?'block':'none';
 if(d.available){$('updtxt').textContent='Update available: v'+d.available;$('inst').textContent='Install v'+d.available;
  $('inst').disabled=!d.ota_ready;$('updnote').textContent=d.ota_ready?'The board restarts to install it (about 30 s).':'Waiting: updates only install while the heater is off. '+d.update;}
 if(document.activeElement!==$('autoupd'))$('autoupd').checked=!!d.auto_update;
 $('rbt').disabled=!stale&&st!==0;
 renderSched();renderWifi();renderName();renderLog();renderAuth();
 $('age').textContent='Updated '+(d.heater_age_ms>=0?(d.heater_age_ms/1000).toFixed(1)+' s ago':'never');}
const DN=['S','M','T','W','T','F','S'],TZS=[['PST8PDT,M3.2.0,M11.1.0','US Pacific'],['MST7MDT,M3.2.0,M11.1.0','US Mountain'],['MST7','Arizona'],['CST6CDT,M3.2.0,M11.1.0','US Central'],['EST5EDT,M3.2.0,M11.1.0','US Eastern'],['AKST9AKDT,M3.2.0,M11.1.0','Alaska'],['HST10','Hawaii'],['UTC0','UTC']];
let sdays=0x7F,sfilled=false,editIdx=null,listKey='';
const DNL=['Sun','Mon','Tue','Wed','Thu','Fri','Sat'];
function hm(n){return n>=60?(Math.floor(n/60)+' h'+(n%60?' '+n%60+' min':'')):n+' min'}
function hhmm(h,m){return String(h).padStart(2,'0')+':'+String(m).padStart(2,'0')}
function daysText(b){if(b===0)return 'Once';if(b===0x7F)return 'Every day';if(b===0x3E)return 'Weekdays';if(b===0x41)return 'Weekends';return DNL.filter((n,i)=>(b>>i)&1).join(' ')}
function opts(el,list,cur){el.innerHTML='';for(const [v,t] of list){const o=document.createElement('option');o.value=v;o.textContent=t;el.appendChild(o)}
 if(!list.some(x=>String(x[0])===String(cur))){const o=document.createElement('option');o.value=cur;o.textContent=cur;el.appendChild(o)}el.value=cur}
function drawDays(){const b=$('sdays').children;for(let i=0;i<7;i++)b[i].className=(sdays>>i)&1?'on':'';
 $('daysnote').textContent=sdays===0?'No days picked: runs once, then switches off.':sdays===0x7F?'Every day.':''}
DN.forEach((n,i)=>{const b=document.createElement('button');b.textContent=n;b.onclick=()=>{sdays^=1<<i;drawDays()};$('sdays').appendChild(b)});
function fillSettings(s){sfilled=true;opts($('scap'),[[0,'Off'],...[60,120,180,240,360,480,720].map(n=>[n,hm(n)])],s.cap);opts($('stz'),TZS,s.tz);opts($('slvc'),[[0,'Off'],...[105,110,115,120,125].map(n=>[n,(n/10).toFixed(1)+' V'])],s.lvc);bandOpts($('tband'),s.dband)}
function cToU(deci){return F?Math.round(deci/10*9/5+32):Math.round(deci)/10}
function uToC(v){return Math.round((F?(v-32)*5/9:+v)*10)}
function bandOpts(el,curDeci){const L=F?[2,3,4,5,6,8,10].map(b=>[Math.round(b*50/9),'± '+b+' °F']):[1,1.5,2,2.5,3,4,5].map(b=>[b*10,'± '+b+' °C']);
 let best=L[0][0];for(const [v] of L)if(Math.abs(v-curDeci)<Math.abs(best-curDeci))best=v;opts(el,L,best)}
function tempText(deci){return F?Math.round(deci/10*9/5+32)+' °F':(deci/10)+' °C'}
function tgtText(deci,band){return tempText(deci)+' ± '+(F?Math.round(band/10*9/5)+' °F':(band/10)+' °C')}
const DURS=[15,30,45,60,90,120,180,240,360,480,600,720,960,1440];
document.querySelectorAll('.hu').forEach(e=>e.textContent=F?'°F':'°C');
$('shold').onchange=()=>{$('sholdf').style.display=$('shold').checked?'block':'none'};
function openEdit(i){const s=d.sched,e=i===-1?{h:7,m:0,dur:60,days:0x7F,hold:false,tgt:267,band:28}:s.list[i];editIdx=i;
 $('sedtitle').textContent=i===-1?'New schedule':'Edit schedule';$('stime').value=hhmm(e.h,e.m);
 opts($('sdur'),DURS.map(n=>[n,hm(n)]),e.dur);sdays=e.days;drawDays();
 $('shold').checked=!!e.hold;$('sholdf').style.display=e.hold?'block':'none';$('stgt').value=cToU(e.tgt);bandOpts($('sband'),e.band);
 $('sedit').style.display='block';$('sadd').style.display='none';$('smsg').textContent=''}
function closeEdit(){editIdx=null;$('sedit').style.display='none';$('sadd').style.display=''}
async function spost(path,q,okMsg,m='smsg'){try{const r=await (await fetch(path+'?'+q,{method:'POST'})).json();$(m).textContent=r.ok?okMsg:r.msg;if(r.ok)poll();return r.ok}
 catch(e){$(m).textContent='Board not reachable';return false}}
function entryQ(i,e){return 'i='+i+'&en='+(e.en?1:0)+'&h='+e.h+'&m='+e.m+'&dur='+e.dur+'&days='+e.days+'&hold='+(e.hold?1:0)+'&tgt='+e.tgt+'&band='+e.band}
function drawList(s){const key=JSON.stringify(s.list)+F;if(key===listKey)return;listKey=key;const box=$('slist');box.innerHTML='';
 if(!s.list.length){box.innerHTML='<div class="sub">No schedules yet.</div>';return}
 s.list.forEach((e,i)=>{const row=document.createElement('div');row.className='row';row.style.cssText='align-items:center;padding:8px 0;border-top:1px solid rgba(128,128,128,.25)';
  row.innerHTML='<div style="flex:1;'+(e.en?'':'opacity:.45')+'"><div style="font-size:18px;font-weight:600">'+hhmm(e.h,e.m)+' · '+hm(e.dur)+'</div>'+(e.hold?'<div class="sub">Hold '+tgtText(e.tgt,e.band)+'</div>':'')+'<div class="sub">'+daysText(e.days)+(e.en?(e.next?' · next '+e.next:''):' · off')+'</div></div>';
  const tg=document.createElement('input');tg.type='checkbox';tg.checked=e.en;tg.title='On/off';tg.style.cssText='width:22px;height:22px';
  tg.onchange=()=>spost('/api/schedule',entryQ(i,{...e,en:tg.checked}),tg.checked?'Schedule switched on.':'Schedule switched off.');
  const mk=(t,bg,fn)=>{const b=document.createElement('button');b.textContent=t;b.style.cssText='flex:none;font-size:14px;padding:6px 10px;'+bg;b.onclick=fn;return b};
  row.append(tg,mk('Edit','background:none;border:1px solid var(--mut);color:var(--fg)',()=>openEdit(i)),
   mk('Delete','background:var(--bad)',()=>{if(confirm('Delete the '+hhmm(e.h,e.m)+' schedule?')){closeEdit();spost('/api/schedule/delete','i='+i,'Schedule deleted.')}}));
  box.appendChild(row)})}
// ---- home: a thermostat (display in thermostat mode) or "just run" ----
let runMode='t',durT=720,durR=120,tgtLocal=null,tgtTimer=null,actMsg='',actAt=0;
const DUR_T=[60,120,240,480,720,1440,2880,4320],DUR_R=[30,60,120,180,240,360,480,720];
function durTxt(n){return n>=1440&&n%1440===0?(n/1440)+(n===1440?' day':' days'):hm(n)}
function fillDur(){const t=runMode==='t';opts($('odur'),(t?DUR_T:DUR_R).map(n=>[n,durTxt(n)]),t?durT:durR)}
$('odur').onchange=()=>{if(runMode==='t')durT=+$('odur').value;else durR=+$('odur').value};
document.querySelectorAll('#seg button').forEach(b=>b.onclick=()=>{runMode=b.dataset.m;document.querySelectorAll('#seg button').forEach(o=>o.className=o===b?'on':'');fillDur();render()});
fillDur();
function bandTxt(b){return F?Math.round(b/10*9/5)+'°':(b/10)+'°'}
function curTgt(){const s=d&&d.sched;if(tgtLocal!=null)return tgtLocal;if(!s)return 222;return s.hold&&s.run_end?s.tgt:s.dtgt}
function curBand(){const s=d&&d.sched;if(!s)return 11;return s.hold&&s.run_end?s.band:s.dband}
function stepTgt(dir){let t=curTgt();if(F){const f=Math.round(t/10*9/5+32)+dir;t=Math.round((f-32)*50/9)}else t=Math.round(t/5)*5+5*dir;
 t=Math.max(50,Math.min(330,t));tgtLocal=t;render();clearTimeout(tgtTimer);
 tgtTimer=setTimeout(async()=>{try{const r=await (await fetch('/api/target?tgt='+t+'&band='+curBand(),{method:'POST'})).json();if(!r.ok){actMsg=r.msg;actAt=Date.now()}await poll()}catch(e){}tgtLocal=null;render()},700)}
$('tdn').onclick=()=>stepTgt(-1);$('tup').onclick=()=>stepTgt(1);
async function act(path,okMsg){try{const r=await (await fetch(path,{method:'POST'})).json();actMsg=r.ok?okMsg:r.msg}catch(e){actMsg='Board not reachable'}actAt=Date.now();poll()}
$('pwr').onclick=async()=>{const c=$('pwr').dataset.c,s=d&&d.sched;if(!c)return;
 if(c==='off'){if(s&&s.run_end)act('/api/hold/end','Turning off.');else act('/api/stop','Turning off.');return}
 const dur=+$('odur').value,thermo=$('seg').style.display!=='none'&&runMode==='t';
 if(!s||!s.clock){if(confirm('Turn the heater on? It runs until you turn it off (or the run limit stops it).'))act('/api/start','Turning on.');return}
 if(thermo){if(!confirm('Turn the heater on for '+durTxt(dur)+', keeping the room at '+deg(curTgt()/10)+' ± '+bandTxt(curBand())+'?'))return;
  act('/api/hold?tgt='+curTgt()+'&band='+curBand()+'&dur='+dur,'Thermostat on.')}
 else{if(!confirm('Turn the heater on and run it for '+durTxt(dur)+'?'))return;act('/api/run?dur='+dur,'On.')}};
function renderHome(x,stale,st,s,low,fault){
 const thermo=x.mode==='thermostat',room=thermo&&!stale&&x.room_c!=null?x.room_c:null,canT=!!s&&room!=null;
 const sess=!!(s&&s.run_end),hold=sess&&s.hold,tgt=curTgt(),band=curBand();
 const col=fault?'var(--bad)':stale?'var(--warn)':st>=1&&st<=5?'var(--heat)':st>=6?'var(--warn)':'var(--mut)';
 $('big').textContent=room!=null?deg(room):'–';
 $('bigk').textContent=stale?'No report from heater':room!=null?'Room':'No room reading';
 $('arcv').setAttribute('d',room!=null?arc((room-5)/30):'');$('arcv').setAttribute('stroke',col);
 if(canT){const [mx,my]=arcPt((tgt/10-5)/30);$('arcm').setAttribute('cx',mx);$('arcm').setAttribute('cy',my);$('arcm').style.display=''}else $('arcm').style.display='none';
 $('tset').style.display=canT?'flex':'none';$('ttxt').textContent=deg(tgt/10)+' ± '+bandTxt(band);
 $('state').textContent=stale?'No report from heater':(x.state_name||'?');$('state').className='state'+(stale?' stale':'');
 $('detail').textContent=hold?(s.heating?'Heating to '+deg((tgt+band)/10):'Thermostat on · starts again below '+deg((tgt-band)/10))+' · until '+s.run_end
  :sess?'On until '+s.run_end:!stale&&st>=1&&st<=5?'Turned on from the display (or by hand)':!stale&&x.mode&&!thermo?'The display is in power-level mode: switch it to thermostat mode to set a room temperature (see below).':'';
 $('fault').innerHTML=fault?'<span class="fault">Fault E-'+String(x.err_code-1).padStart(2,'0')+': '+x.err_name+'</span>':'';
 const p=$('pwr'),on=stale||sess||(st>=1&&st<=5);p.style.display=d.tx?'':'none';
 if(on){p.textContent='Turn off';p.className='stop';p.dataset.c='off';p.disabled=false}
 else if(st>=6){p.textContent='Turning off…';p.className='wait';p.dataset.c='';p.disabled=true}
 else{p.textContent='Turn on';p.className='start';p.dataset.c='on';p.disabled=!!d.cmd_busy||!!low}
 $('onopts').style.display=d.tx&&!on&&st===0&&s&&s.clock?'':'none';$('seg').style.display=canT?'':'none';
 if(!canT&&runMode==='t'){runMode='r';document.querySelectorAll('#seg button').forEach(o=>o.className=o.dataset.m==='r'?'on':'');fillDur()}
 $('cmd').textContent=low?'Battery low ('+x.supply_v.toFixed(1)+' V): the heater won\'t start below '+(s.lvc/10).toFixed(1)+' V.'
  :Date.now()-actAt<15000?actMsg:!d.tx?'Listen-only build: it can\'t turn the heater on or off.':s&&!s.clock&&!on?'The board has no clock yet: it runs until you turn it off.':'';}
function renderSched(){const s=d.sched;$('schnone').style.display=s?'none':'';$('setcard').style.display=s?'block':'none';if(!s){$('schcard').style.display='none';return}$('schcard').style.display='block';if(!sfilled)fillSettings(s);
 $('clock').textContent=s.clock?'Board time '+s.now:'Board clock not set';const anyOn=s.list.some(e=>e.en);
 $('schnext').textContent=s.run_end?(s.hold?'Thermostat on ('+tgtText(s.tgt,s.band)+') until '+s.run_end:'On until '+s.run_end):!s.clock&&anyOn?'Paused: the board has no clock yet':s.next?'Next start '+s.next+' for '+hm(s.next_dur):s.list.length?'All schedules off':'No schedules';
 $('schnote').textContent=(s.limit_at?'Run limit stops it at '+s.limit_at+'. ':'')+(s.note?'Last: '+s.note:'');
 drawList(s);$('sadd').disabled=s.list.length>=s.max}
$('sadd').onclick=()=>openEdit(-1);$('scancel').onclick=closeEdit;
$('ssave').onclick=async()=>{const [h,m]=$('stime').value.split(':');if(h===undefined||m===undefined){$('smsg').textContent='Pick a start time.';return}
 const e=(editIdx===-1?null:d.sched.list[editIdx])||{en:true},hold=$('shold').checked;
 if(hold&&$('stgt').value===''){$('smsg').textContent='Pick a temperature to hold.';return}
 if(await spost('/api/schedule',entryQ(editIdx,{en:e.en,h:+h,m:+m,dur:$('sdur').value,days:sdays,hold,tgt:hold?uToC($('stgt').value):267,band:hold?$('sband').value:28}),editIdx===-1?'Schedule added.':'Schedule saved.'))closeEdit()};
$('sset').onclick=async()=>{if(await spost('/api/schedule/settings','lvc='+$('slvc').value+'&cap='+$('scap').value+'&tz='+encodeURIComponent($('stz').value),'Settings saved.','setmsg')){await spost('/api/target','tgt='+d.sched.dtgt+'&band='+$('tband').value,'Settings saved.','setmsg');sfilled=false}};
const SN=['Off','Start ack','Glow preheat','Ignition retry','Heating up','Running','Stop ack','Stopping','Cooldown'];
let H=null,HR=21600,hiIdx=null;
const SER=[{k:'hx',name:'Heat exchanger',temp:1},{k:'room',name:'Room (display sensor)',temp:1,opt:1},{k:'pump',name:'Fuel pump',u:' Hz',dp:1},{k:'fan',name:'Fan',u:' rpm',dp:0},{k:'v',name:'Battery',u:' V',dp:1}];
function cv(s,v){return s.temp&&F?v*9/5+32:v}
function fv(s,v){if(v==null)return '–';return s.temp?(F?Math.round(v*9/5+32)+' °F':v+' °C'):v.toFixed(s.dp)+s.u}
async function loadHist(){try{const t=await (await fetch('/api/history?s='+HR)).text(),L=t.trim().split('\n'),hd=Object.fromEntries(L[0].split(',').map(x=>x.split('=')));
 const now=+hd.now,base=Date.now(),n=v=>v===''||v===undefined?null:+v;
 const rows=L.slice(1).map(l=>{const c=l.split(','),st=+c[1],ok=st!==255;
  return {t:base-(now-c[0])*1000,st,hx:ok?n(c[2]):null,room:ok?n(c[3]):null,pump:ok&&c[4]!==''?c[4]/10:null,fan:ok?n(c[5]):null,v:ok&&c[6]!==''?c[6]/10:null}});
 H={rows,t0:base-HR*1000,t1:base};drawHist()}catch(e){$('histnote').textContent='History not available.'}}
function ticks(lo,hi){const span=hi-lo||1,raw=span/3,p=Math.pow(10,Math.floor(Math.log10(raw))),st=[1,2,5,10].map(m=>m*p).find(x=>x>=raw);
 const a=Math.floor(lo/st)*st,out=[];for(let v=a;v<=hi+st*.01;v+=st)out.push(+v.toFixed(6));if(out[out.length-1]<hi)out.push(out[out.length-1]+st);return out}
function drawHist(){if(!H)return;const box=$('charts'),W=box.clientWidth||520,L=36,R=6,Ht=74,rows=H.rows;box.innerHTML='';
 const x=t=>L+(t-H.t0)/(H.t1-H.t0)*(W-L-R);
 const gap=rows.length>1?Math.max(90000,2.5*(rows[rows.length-1].t-rows[0].t)/(rows.length-1)):1e12;
 let bands='',on=null;rows.forEach((r,i)=>{const a=r.st>=1&&r.st<=8;if(a&&on===null)on=r.t;const nx=rows[i+1];
  if(on!==null&&(!a||!nx||nx.t-r.t>gap)){const e=a?r.t:r.t;bands+=`<rect x="${x(on)}" y="0" width="${Math.max(2,x(e)-x(on))}" height="${Ht}" fill="var(--band)"/>`;on=null}});
 const shown=SER.filter(s=>!s.opt||rows.some(r=>r[s.k]!=null));
 shown.forEach((s,si)=>{const vals=rows.filter(r=>r[s.k]!=null).map(r=>cv(s,r[s.k]));const last=[...rows].reverse().find(r=>r[s.k]!=null);
  const div=document.createElement('div');div.className='ch';
  const hd=document.createElement('div');hd.className='hd';const nm=document.createElement('span');nm.textContent=s.name;const lv=document.createElement('b');lv.textContent=last?fv(s,last[s.k]):'–';hd.append(nm,lv);div.appendChild(hd);
  const bottom=si===shown.length-1,SH=Ht+(bottom?14:0);let g='';
  if(vals.length){let lo=Math.min(...vals),hi=Math.max(...vals);if(hi-lo<(s.k==='v'?0.4:2)){const m=(lo+hi)/2,h=s.k==='v'?0.2:1;lo=m-h;hi=m+h}
   const tk=ticks(lo,hi),y0=tk[0],y1=tk[tk.length-1],y=v=>Ht-3-(v-y0)/(y1-y0||1)*(Ht-8);
   tk.forEach(v=>{g+=`<line x1="${L}" x2="${W-R}" y1="${y(v)}" y2="${y(v)}" stroke="var(--grid)"/><text x="${L-4}" y="${y(v)+3}" text-anchor="end">${+v.toFixed(s.dp||0)}</text>`});
   let d='',prev=null;rows.forEach(r=>{const v=r[s.k];if(v==null){prev=null;return}const px=x(r.t).toFixed(1),py=y(cv(s,v)).toFixed(1);d+=(prev&&r.t-prev.t<=gap?'L':'M')+px+' '+py;prev=r});
   g=bands+g+`<path d="${d}" fill="none" stroke="var(--s1)" stroke-width="2" stroke-linejoin="round" stroke-linecap="round"/>`;
   div.dataset.lo=y0;div.dataset.hi=y1}
  else g=bands+`<text x="${(W+L)/2}" y="${Ht/2}" text-anchor="middle">no data yet</text>`;
  if(bottom){const span=H.t1-H.t0,stp=span<=3600e3?900e3:span<=21600e3?3600e3:4*3600e3;for(let t=Math.ceil(H.t0/stp)*stp;t<=H.t1;t+=stp){const d=new Date(t);
   const tx=x(t),an=tx>W-R-16?'end':tx<L+16?'start':'middle';g+=`<text x="${tx}" y="${Ht+12}" text-anchor="${an}">${String(d.getHours()).padStart(2,'0')}:${String(d.getMinutes()).padStart(2,'0')}</text>`}}
  g+=`<line class="xh" x1="0" x2="0" y1="0" y2="${Ht}" stroke="var(--mut)" stroke-width="1" style="display:none"/><circle class="xd" r="4" fill="var(--s1)" stroke="var(--card)" stroke-width="2" style="display:none"/>`;
  div.insertAdjacentHTML('beforeend',`<svg width="${W}" height="${SH}" viewBox="0 0 ${W} ${SH}">${g}</svg>`);
  const svg=div.querySelector('svg');svg.dataset.k=s.k;svg.dataset.si=SER.indexOf(s);
  svg.addEventListener('pointermove',ev=>hover(ev,svg,x));svg.addEventListener('pointerdown',ev=>hover(ev,svg,x));svg.addEventListener('pointerleave',unhover);
  box.appendChild(div)});
 if(!rows.length)box.innerHTML='<div class="sub" style="margin-top:8px">No samples yet: one is taken every 30 s.</div>'}
function unhover(){document.querySelectorAll('.xh,.xd').forEach(e=>e.style.display='none');$('tip').style.display='none'}
function hover(ev,svg,x){if(!H||!H.rows.length)return;const rows=H.rows,rc=svg.getBoundingClientRect(),px=ev.clientX-rc.left;
 let bi=0,bd=1e9;rows.forEach((r,i)=>{const d=Math.abs(x(r.t)-px);if(d<bd){bd=d;bi=i}});const r=rows[bi],X=x(r.t);
 document.querySelectorAll('#charts svg').forEach(sv=>{const s=SER[+sv.dataset.si],h=sv.querySelector('.xh'),dt=sv.querySelector('.xd');h.setAttribute('x1',X);h.setAttribute('x2',X);h.style.display='';
  const p=sv.parentNode,v=r[s.k];if(v==null||p.dataset.lo===undefined){dt.style.display='none';return}const lo=+p.dataset.lo,hi=+p.dataset.hi;
  dt.setAttribute('cx',X);dt.setAttribute('cy',74-3-(cv(s,v)-lo)/(hi-lo||1)*(74-8));dt.style.display=''});
 const tip=$('tip'),d=new Date(r.t);tip.innerHTML='';const add=(txt,b)=>{const e=document.createElement('div');e.textContent=txt;if(b)e.style.fontWeight='600';tip.appendChild(e)};
 add(d.toLocaleTimeString([],{hour:'2-digit',minute:'2-digit'})+' · '+(r.st===255?'no report':SN[r.st]||'?'),1);
 SER.forEach(s=>{if(s.opt&&r[s.k]==null)return;add(s.name+': '+fv(s,r[s.k]))});
 tip.style.display='block';const card=$('histcard').getBoundingClientRect(),tx=rc.left-card.left+X;
 tip.style.left=Math.min(Math.max(4,tx+12),card.width-tip.offsetWidth-4)+'px';tip.style.top=(rc.top-card.top-10)+'px'}
document.querySelectorAll('#rng button').forEach(b=>b.onclick=()=>{document.querySelectorAll('#rng button').forEach(o=>o.className='loc');b.className='on loc';HR=+b.dataset.s;loadHist()});
addEventListener('resize',()=>drawHist());
let logSeq=0,logPaused=false;const LOGMAX=500;
async function pollLog(){if(logPaused)return;try{const t=await (await fetch('/api/log?since='+logSeq)).text();if(!t)return;const box=$('log'),atEnd=box.scrollHeight-box.scrollTop-box.clientHeight<20;
 for(const l of t.split('\n')){if(!l)continue;const [seq,k,ep,up,...rest]=l.split('\t');if(+seq<=logSeq)continue;logSeq=+seq;
  const row=document.createElement('div');row.className=k;row.dataset.k=k;row.style.display=k==='d'&&!$('logd').checked?'none':'';
  const ts=document.createElement('span');ts.className='t';const d=+ep?new Date(ep*1000):null;
  ts.textContent=(d?d.toLocaleString([],{weekday:'short',hour:'2-digit',minute:'2-digit',second:'2-digit'}):'+'+up+' s')+'  ';
  row.append(ts,(k==='w'?'! ':'')+rest.join('\t'));box.appendChild(row)}
 while(box.children.length>LOGMAX)box.firstChild.remove();if(atEnd)box.scrollTop=box.scrollHeight}catch(e){}}
$('logp').onclick=()=>{logPaused=!logPaused;$('logp').textContent=logPaused?'Resume':'Pause';if(!logPaused)pollLog()};
$('logc').onclick=()=>{$('log').innerHTML=''};
$('logd').onchange=()=>{document.querySelectorAll('#log [data-k="d"]').forEach(r=>r.style.display=$('logd').checked?'':'none')};
function aPost(body,okMsg,el='amsg'){return fetch('/api/auth',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body}).then(r=>r.json()).then(r=>{$(el).textContent=r.ok?okMsg:r.msg;poll();return r.ok}).catch(()=>{$(el).textContent='Board not reachable';return false})}
function renderAuth(){const a=d.auth;if(!a)return;document.body.classList.toggle('locked',a.on&&!a.ok);
 const lb=$('lockbar');lb.style.display=a.on?'':'none';lb.classList.toggle('open',a.ok);
 $('lbtxt').textContent=!a.on?'':!a.ok?'🔒 Controls are locked':a.why==='allowlist'?'🔓 Unlocked on this device (allowlist)':'🔓 Unlocked · timeout in '+(a.left>60?Math.ceil(a.left/60)+' minutes':'under a minute');
 $('lbform').style.display=a.on&&!a.ok?'flex':'none';$('lbout').style.display=a.why==='session'?'':'none';
 if(a.wait&&!a.ok)$('lbmsg').textContent='Too many wrong passwords: try again in '+a.wait+' s.';
 $('astat').textContent=a.on?'On':'Off: anyone on the network can use the controls';
 $('asub').textContent=a.on?'This device ('+a.ip+'): '+(a.ok?(a.why==='allowlist'?'on the allowlist':'logged in'):'locked'):'';
 $('aoff').style.display=a.on?'none':'';$('aonf').style.display=a.on?'':'none';
 const key=a.allow.join(',')+a.ok;if($('alist').dataset.k!==key){$('alist').dataset.k=key;const box=$('alist');box.innerHTML='';
  if(!a.allow.length){box.innerHTML='<div class="sub">None.</div>'}
  a.allow.forEach(ip=>{const r=document.createElement('div');r.className='row';r.style.cssText='align-items:center;padding:4px 0';const t=document.createElement('div');t.style.flex='1';t.textContent=ip+(ip===a.ip?' (this device)':'');
   const b=document.createElement('button');b.className='lb';b.textContent='Remove';b.onclick=()=>aPost('a=unallow&ip='+encodeURIComponent(ip),'Removed.');r.append(t,b);box.appendChild(r)})}}
async function login(){const pw=$('lbpw').value;if(!pw)return;try{const r=await (await fetch('/api/login',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'pw='+encodeURIComponent(pw)})).json();
 $('lbmsg').textContent=r.ok?'':r.msg;if(r.ok)$('lbpw').value='';poll()}catch(e){$('lbmsg').textContent='Board not reachable'}}
$('lbgo').onclick=login;$('lbpw').onkeydown=e=>{if(e.key==='Enter')login()};
$('lbout').onclick=async()=>{await fetch('/api/logout',{method:'POST'});$('lbmsg').textContent='Locked.';poll()};
$('aon').onclick=()=>{const p=$('anew').value;if(p.length<6){$('amsg').textContent='Use 6 or more characters.';return}if(p!==$('anew2').value){$('amsg').textContent='The two passwords differ.';return}
 aPost('a=on&pw='+encodeURIComponent(p),'Password on. This device stays logged in for now.').then(ok=>{if(ok){$('anew').value=$('anew2').value=''}})};
$('achgo').onclick=()=>{const p=$('achg').value;if(p.length<6){$('amsg').textContent='Use 6 or more characters.';return}
 aPost('a=change&cur='+encodeURIComponent($('acur').value)+'&pw='+encodeURIComponent(p),'Password changed. Other devices need the new one.').then(ok=>{if(ok){$('acur').value=$('achg').value=''}})};
$('aoffgo').onclick=()=>{if(!confirm('Turn the password off? Anyone on the network can then use the controls.'))return;
 aPost('a=off&cur='+encodeURIComponent($('acur').value),'Password off.').then(ok=>{if(ok)$('acur').value=''})};
$('aipgo').onclick=()=>aPost('a=allow&ip='+encodeURIComponent($('aip').value.trim()),'Added.').then(ok=>{if(ok)$('aip').value=''});
$('ame').onclick=()=>aPost('a=allow&ip=me','Added this device.');
let logFilled=false;
function renderLog(){const l=d.log;if(!l)return;
 if(!logFilled){$('lhost').value=l.host;$('lport').value=l.port;$('lntp').value=l.ntp;logFilled=true}
 $('ltok').placeholder=l.token?'saved':'none';
 $('lstat').textContent=!l.on?'Logging off':l.last===200?'Logging to '+l.host:l.last===0?'Logging on, nothing sent yet':'Logging on, but the server isn\'t accepting events';
 $('lsub').textContent=(l.on?l.sent+' sent'+(l.failed?', '+l.failed+' failed sends':'')+(l.last&&l.last!==200?' · last reply: '+(l.last<0?'no connection':l.last===401||l.last===403?'token refused (HTTP '+l.last+')':'HTTP '+l.last):'')+(l.queued?' · '+l.queued+' waiting':'')+' · ':'')+(l.clock?'clock set':'clock not set yet');
 $('loff').disabled=!l.token}
async function lpost(clear){const b='host='+encodeURIComponent($('lhost').value)+'&port='+encodeURIComponent($('lport').value)+'&ntp='+encodeURIComponent($('lntp').value)+'&token='+encodeURIComponent(clear?'':$('ltok').value)+(clear?'&clear=1':'');
 try{const r=await (await fetch('/api/logging',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:b})).json();
  $('lmsg').textContent=r.ok?(clear?'Logging turned off.':'Saved.'):r.msg;if(r.ok){$('ltok').value='';logFilled=false;poll()}}catch(e){$('lmsg').textContent='Board not reachable'}}
$('lsave').onclick=()=>lpost(false);$('loff').onclick=()=>{if(confirm('Turn logging off? This removes the saved token.'))lpost(true)};
let idFilled=false;
function renderName(){if(!d.name)return;$('hname').textContent=d.name;document.title=d.name;
 if(!idFilled){$('iname').value=d.name;$('imdns').value=d.mdns;idFilled=true}}
$('isave').onclick=async()=>{try{const r=await (await fetch('/api/identity',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},
 body:'name='+encodeURIComponent($('iname').value)+'&mdns='+encodeURIComponent($('imdns').value)})).json();
 $('imsg').textContent=r.ok?'Saved. The page is now also at http://'+$('imdns').value.toLowerCase().replace(/\.local$/,'')+'.local/':r.msg;if(r.ok){idFilled=false;poll()}}catch(e){$('imsg').textContent='Board not reachable'}};
function renderWifi(){const w=d.wifi;if(!w)return;
 $('wstat').textContent=w.testing?'Trying a new network…':w.sta?'Connected to "'+w.ssid+'"':w.ssid?'Not connected to "'+w.ssid+'"':'No network saved';
 $('wsub').textContent=(w.sta?w.ip+' · signal '+w.rssi+' dBm':'')+(w.ap?(w.sta?' · ':'')+'Fallback network "'+w.ap_name+'" is on ('+(w.ap_open?'open':'password')+', '+w.ap_clients+' connected)'+(w.ap_clients&&!w.sta?': home Wi-Fi retries paused while connected':''):'')+(w.result?' · '+w.result:'');
 $('wretry').style.display=w.ap&&!w.sta&&w.ssid?'':'none'}
$('wchg').onclick=()=>{$('wform').style.display='block';$('wchg').style.display='none';if(d&&d.wifi)$('wssid').value=d.wifi.ssid};
$('wcancel').onclick=()=>{$('wform').style.display='none';$('wchg').style.display='';$('wpass').value=''};
$('wscan').onclick=async()=>{$('wscanmsg').textContent='Scanning…';$('wnets').innerHTML='';try{await fetch('/api/wifi/scan',{method:'POST'});
 for(let k=0;k<20;k++){await new Promise(r=>setTimeout(r,800));const r=await (await fetch('/api/wifi/scan')).json();if(r.state!=='running'){
  $('wscanmsg').textContent=r.nets.length?'Tap one to pick it':'Nothing found';r.nets.forEach(n=>{const b=document.createElement('button');b.className='lb';b.style.margin='2px';
   b.textContent=n.ssid+' ('+n.rssi+' dBm'+(n.open?', open':'')+')';b.onclick=()=>{$('wssid').value=n.ssid;$('wpass').focus()};$('wnets').appendChild(b)});return}}
 $('wscanmsg').textContent='Scan took too long'}catch(e){$('wscanmsg').textContent='Board not reachable'}};
$('wgo').onclick=async()=>{const ss=$('wssid').value;if(!ss){$('wmsg').textContent='Enter a network name.';return}
 try{const r=await (await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'ssid='+encodeURIComponent(ss)+'&pass='+encodeURIComponent($('wpass').value)})).json();
  $('wmsg').textContent=r.ok?'Trying "'+ss+'"…':r.msg;if(r.ok){$('wpass').value='';$('wform').style.display='none';$('wchg').style.display=''}}catch(e){$('wmsg').textContent='Board not reachable'}};
$('wapgo').onclick=async()=>{try{const r=await (await fetch('/api/wifi/ap',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'pass='+encodeURIComponent($('wap').value)})).json();
 $('wmsg').textContent=r.ok?($('wap').value?'Fallback network password saved.':'Fallback network is open.'):r.msg;if(r.ok)$('wap').value=''}catch(e){$('wmsg').textContent='Board not reachable'}};
$('wretry').onclick=async()=>{await fetch('/api/wifi/retry',{method:'POST'});$('wmsg').textContent='Trying the home network (phones on the fallback network may drop for a moment).'};
async function showChanges(){const box=$('wnbody');box.textContent='Loading…';$('wncard').style.display='block';$('wnbtn').style.display='none';
 try{const t=await (await fetch('/changelog')).text();box.innerHTML='';let ul=null;
  for(const l of t.split('\n')){const m=l.match(/^## v(\d+)\s*(.*)$/);
   if(m){const h=document.createElement('div');h.style.cssText='font-weight:600;margin-top:10px';h.textContent='Version '+m[1]+' '+m[2].replace(/[()]/g,'')+(d&&+m[1]===d.fw?' · on this board':'');box.appendChild(h);ul=document.createElement('ul');ul.style.cssText='margin:4px 0 0;padding-left:20px';box.appendChild(ul)}
   else if(l.startsWith('- ')&&ul){const li=document.createElement('li');li.textContent=l.slice(2);ul.appendChild(li)}}}
 catch(e){box.textContent='Board not reachable'}}
$('wnbtn').onclick=showChanges;$('wnclose').onclick=()=>{$('wncard').style.display='none';$('wnbtn').style.display=''};
async function poll(){try{d=await (await fetch('/api/status')).json();render()}catch(e){$('age').textContent='Board not reachable'}}
async function cmd(c){if(c==='start'&&!confirm('Start the heater?'))return;
 const r=await (await fetch('/api/'+c,{method:'POST'})).json();$('cmd').textContent=r.msg;poll()}
$('rbt').onclick=async()=>{if(!confirm('Restart the board now?'))return;try{const r=await (await fetch('/api/reboot',{method:'POST'})).json();
 $('rbtmsg').textContent=r.ok?'Restarting. This page picks up again by itself in about 15 s.':r.msg}catch(e){$('rbtmsg').textContent='Board not reachable'}};
function show(){const v=(location.hash||'#home').slice(1),ok=['home','sched','hist','more'].includes(v)?v:'home';
 document.querySelectorAll('.view').forEach(e=>e.classList.toggle('on',e.id==='v-'+ok));document.querySelectorAll('nav a').forEach(a=>a.classList.toggle('on',a.dataset.v===ok));
 if(ok==='hist')drawHist();scrollTo(0,0)}
addEventListener('hashchange',show);show();
$('upd').onclick=async()=>{$('fw').textContent='Checking Gitea…';const r=await (await fetch('/api/update?install=0',{method:'POST'})).json();$('fw').textContent=r.msg;poll()};
$('inst').onclick=async()=>{if(!confirm('Install the update now? The board restarts.'))return;$('updnote').textContent='Installing…';
 try{const r=await (await fetch('/api/update?install=1',{method:'POST'})).json();$('updnote').textContent=r.msg}catch(e){$('updnote').textContent='Installing; the board is restarting.'}};
$('autoupd').onchange=async()=>{await fetch('/api/update/auto?on='+($('autoupd').checked?1:0),{method:'POST'});poll()};
async function lvl(n){const r=await (await fetch('/api/level?set='+n,{method:'POST'})).json();$('cmd').textContent=r.msg;poll()}
$('ldn').onclick=()=>{const v=+$('lvl2').textContent;if(v>8)lvl(v-1)};$('lup').onclick=()=>{const v=+$('lvl2').textContent;if(v<35)lvl(v+1)};
poll();setInterval(poll,1000);loadHist();setInterval(loadHist,30000);pollLog();setInterval(pollLog,2000);
</script></body></html>)HTML";

String jsonEscape(const String& in) {
  String o;
  for (char ch : in) {
    if (ch == '"' || ch == '\\') o += '\\';
    if ((uint8_t)ch >= 0x20) o += ch;
  }
  return o;
}

void handleStatus() {
  uint32_t now = millis();
  String j = "{\"name\":\"" + jsonEscape(cfg::name) + "\",\"mdns\":\"" + cfg::mdns + "\",\"mode\":\"" + String(kModeName) + "\",\"tx\":";
  j += kTxEnabled ? "true" : "false";
  if (kMitm) j += "," + mitm::statusFields();
  else j += ",\"level_override\":-1";
  j += ",\"heater_age_ms\":" + String(haveHtr ? (long)(now - lastHtrMs) : -1L);
  j += ",\"display_age_ms\":" + String(haveDisplay ? (long)(now - displayFrameMs) : -1L);
  j += "," + upd::statusFields();
  j += ",\"ota_ready\":";
  j += ota::ready() ? "true" : "false";
  j += ",\"cmd_busy\":";
  j += want != Cmd::None ? "true" : "false";
  j += ",\"cmd_result\":\"" + jsonEscape(cmdResult) + "\"";
  if (kTxEnabled) j += "," + sched::statusFields();
  j += "," + net::statusFields();
  j += "," + hec::statusFields();
  j += "," + auth::statusFields(server);
  j += ",\"data\":{" + hec::exchangeFields(haveDisplay ? displayFrame : nullptr, haveHtr ? lastHtr : nullptr, 0) + "}}";
  server.send(200, "application/json", j);
}

void handleCommand(Cmd c) {
  bool ok = requestCommand(c, "web");
  String j = String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":\"" + jsonEscape(cmdResult) + "\"}";
  server.send(ok ? 200 : 409, "application/json", j);
}

void handleLevel() {
  if (!server.hasArg("set")) {
    server.send(400, "application/json", "{\"ok\":false,\"msg\":\"missing set\"}");
    return;
  }
  bool ok = requestLevel(server.arg("set").toInt(), "web");
  String j = String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":\"" + jsonEscape(cmdResult) + "\"}";
  server.send(ok ? 200 : 409, "application/json", j);
}

// Schedules: add (i=-1) or change one, delete one, or the shared run limit and time zone.
void sendResult(const String& err) {
  bool ok = err.length() == 0;
  String j = String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":\"" + jsonEscape(ok ? String("Saved.") : err) + "\"}";
  server.send(ok ? 200 : 400, "application/json", j);
}
int numArg(const char* k) { return server.hasArg(k) ? (int)server.arg(k).toInt() : -2; }
const char* kListenOnly = "this build only listens (LINK_MODE=0)";

void handleSchedule() {
  if (!kTxEnabled) return sendResult(kListenOnly);
  int i = numArg("i");
  if (i < -1) return sendResult("missing schedule number");
  sendResult(sched::putEntry(i, numArg("en") == 1, numArg("h"), numArg("m"), numArg("dur"), numArg("days"),
                             numArg("hold") == 1, numArg("tgt"), numArg("band")));
}

void handleScheduleDelete() {
  if (!kTxEnabled) return sendResult(kListenOnly);
  sendResult(sched::removeEntry(numArg("i")));
}

void handleHold() {
  if (!kTxEnabled) return sendResult(kListenOnly);
  sendResult(sched::holdNow(numArg("tgt"), numArg("band"), numArg("dur")));
}

void handleHoldEnd() {
  if (!kTxEnabled) return sendResult(kListenOnly);
  sendResult(sched::endNow());
}

void handleScheduleSettings() {
  if (!kTxEnabled) return sendResult(kListenOnly);
  sendResult(sched::putSettings(numArg("cap"), server.arg("tz"), server.hasArg("lvc") ? numArg("lvc") : lvcDeci));
}

// A post from a page on another site (a browser sends its Origin): refused, so a web page
// elsewhere can't use this board's controls through a visitor's browser.
bool sameOrigin() {
  String o = server.header("Origin");
  if (!o.length()) return true;  // not from a browser page (curl, scripts)
  int at = o.indexOf("://");
  return at >= 0 && o.substring(at + 3) == server.hostHeader();
}

void sendJson(int code, const String& j) { server.send(code, "application/json", j); }

// A control: refused unless the controls are unlocked for this client (auth.h).
void ctl(const char* uri, std::function<void()> fn) {
  server.on(uri, HTTP_POST, [fn] {
    if (!sameOrigin()) return sendJson(403, "{\"ok\":false,\"msg\":\"refused: from another site\"}");
    if (!auth::why(server, true)[0])
      return sendJson(401, "{\"ok\":false,\"locked\":true,\"msg\":\"Controls are locked: log in first.\"}");
    fn();
  });
}

void setSessionCookie(const String& tok) {
  server.sendHeader("Set-Cookie", "hs=" + tok + "; Path=/; HttpOnly; SameSite=Strict");
}

void begin() {
  if (!hec::enabled) return;
  auth::load();
  static const char* kHeaders[] = {"Cookie", "Origin"};
  server.collectHeaders(kHeaders, 2);  // no Wi-Fi configured
  server.on("/", HTTP_GET, [] {
    server.sendHeader("X-Frame-Options", "DENY");  // no framing (clickjacking)
    server.sendHeader("X-Content-Type-Options", "nosniff");
    server.sendHeader("Referrer-Policy", "no-referrer");
    server.sendHeader("Content-Security-Policy",
                      "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; "
                      "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; form-action 'self'; base-uri 'none'");
    server.sendHeader("Cache-Control", "no-store");
    server.send_P(200, "text/html", kPage);
  });
  server.on("/api/status", HTTP_GET, handleStatus);
  ctl("/api/start", [] { handleCommand(Cmd::Start); });
  ctl("/api/stop", [] { handleCommand(Cmd::Stop); });
  ctl("/api/level", handleLevel);
  ctl("/api/identity", [] {
    String old = cfg::mdns;
    String err = cfg::setIdentity(server.arg("name"), server.arg("mdns"));
    if (!err.length()) {
      elog::add('i', "this heater is now \"%s\" at http://%s.local/", cfg::name.c_str(), cfg::mdns.c_str());
      if (cfg::mdns != old && mdnsStarted) {  // re-announce under the new name (web::loop restarts it)
        MDNS.end();
        mdnsStarted = false;
        ota::mdnsAnnounced = false;
      }
    }
    sendResult(err);
  });
  ctl("/api/logging", [] {  // log server (Splunk HEC) and time server
    String err = hec::setServers(server.arg("host"), server.arg("port").toInt(), server.arg("token"),
                                 server.arg("clear") == "1", server.arg("ntp"));
    if (!err.length()) {
      sched::applyTz();  // setting the time server resets the time zone
      elog::add('i', "log server %s:%u (%s), time server %s", cfg::hecHost.c_str(), cfg::hecPort,
                cfg::hecToken.length() ? "on" : "off: no token", cfg::ntpHost.c_str());
    }
    sendResult(err);
  });
  server.on("/changelog", HTTP_GET, [] { server.send_P(200, "text/plain; charset=utf-8", kChangelog); });
  server.on("/api/log", HTTP_GET, [] { elog::serve(server, server.hasArg("since") ? server.arg("since").toInt() : 0); });
  server.on("/api/history", HTTP_GET, [] {
    long s = server.hasArg("s") ? server.arg("s").toInt() : 21600;
    hist::serve(server, s < 60 ? 60 : s > 86400 ? 86400 : s);
  });
  ctl("/api/schedule", handleSchedule);
  ctl("/api/schedule/delete", handleScheduleDelete);
  ctl("/api/hold", handleHold);
  ctl("/api/run", [] {  // on demand: run for dur minutes
    if (!kTxEnabled) return sendResult(kListenOnly);
    sendResult(sched::runNow(numArg("dur")));
  });
  ctl("/api/target", [] {  // thermostat target and range (+ and - on the page)
    if (!kTxEnabled) return sendResult(kListenOnly);
    sendResult(sched::setTarget(numArg("tgt"), numArg("band")));
  });
  ctl("/api/wifi/scan", [] {
    net::startScan();
    server.send(200, "application/json", "{\"ok\":true}");
  });
  server.on("/api/wifi/scan", HTTP_GET, [] { server.send(200, "application/json", net::scanJson()); });
  ctl("/api/wifi", [] { sendResult(net::tryNetwork(server.arg("ssid"), server.arg("pass"))); });
  ctl("/api/wifi/ap", [] { sendResult(net::setApPass(server.arg("pass"))); });
  ctl("/api/wifi/retry", [] {
    net::retryNow();
    sendResult("");
  });
  ctl("/api/hold/end", handleHoldEnd);
  ctl("/api/schedule/settings", handleScheduleSettings);
  ctl("/api/update/auto", [] {
    upd::setAuto(server.arg("on") == "1");
    server.send(200, "application/json", "{\"ok\":true}");
  });
  ctl("/api/update", [] {
    // install=1 (the Install button): installs and reboots if there's a newer release and the
    // heater is off. Otherwise (Check for update) it only looks.
    if (!ota::heaterSafe())  // a slow Gitea would pause the link to a running heater for seconds
      upd::lastResult = "update checks wait until the heater is off";
    else
      upd::check(server.arg("install") == "1");
    server.send(200, "application/json", "{\"ok\":true,\"msg\":\"" + jsonEscape(upd::lastResult) + "\"}");
  });
  ctl("/api/reboot", [] {
    // Only while the heater is off: a restart pauses the link, and a running heater faults E-08.
    if (!ota::heaterSafe()) return sendResult("Restart only while the heater is off: a running heater would fault.");
    if (want != Cmd::None) return sendResult("A command is in progress: try again in a few seconds.");
    elog::add('i', "restart requested from the web page");
    hec::push(hec::envelope("diesel_heater:command", "\"kind\":\"board\",\"event\":\"restart\",\"source\":\"web\""));
    rebootAt = millis() + 1500;  // let this reply and the Splunk event go out first
    sendResult("");
  });
  server.on("/api/login", HTTP_POST, [] {
    if (!sameOrigin()) return sendJson(403, "{\"ok\":false,\"msg\":\"refused: from another site\"}");
    String tok, err = auth::login(server.arg("pw"), server.client().remoteIP(), tok);
    if (!err.length()) setSessionCookie(tok);
    sendResult(err);
  });
  server.on("/api/logout", HTTP_POST, [] {
    if (!sameOrigin()) return sendJson(403, "{\"ok\":false,\"msg\":\"refused: from another site\"}");
    auth::logout(server);
    server.sendHeader("Set-Cookie", "hs=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
    sendResult("");
  });
  ctl("/api/auth", [] {  // the lock's settings: on, change, off, allowlist
    String a = server.arg("a"), err;
    IPAddress from = server.client().remoteIP();
    if (a == "on") {
      err = auth::enable(server.arg("pw"), from);
      if (!err.length()) setSessionCookie(auth::newSession());  // don't lock out who turned it on
    } else if (a == "change") {
      err = auth::change(server.arg("cur"), server.arg("pw"), from);
      if (!err.length()) setSessionCookie(auth::newSession());
    } else if (a == "off") {
      err = auth::disable(server.arg("cur"), from);
    } else if (a == "allow") {
      err = auth::allowAdd(server.arg("ip") == "me" ? from.toString() : server.arg("ip"));
    } else if (a == "unallow") {
      err = auth::allowRemove(server.arg("ip"));
    } else {
      err = "unknown action";
    }
    sendResult(err);
  });
  server.onNotFound([] {
    // On the fallback network, any other address (a phone's "are we online?" check) goes to the
    // heater page, so phones offer it as a sign-in page.
    if (net::apOn && server.hostHeader() != net::kApIp.toString()) {
      server.sendHeader("Location", "http://192.168.4.1/", true);
      server.send(302, "text/plain", "");
      return;
    }
    server.send(404, "text/plain", "not found");
  });
  server.begin();
  started = true;
}

void loop() {
  if (!started) return;
  server.handleClient();
  if (rebootAt && (int32_t)(millis() - rebootAt) >= 0) {
    if (ota::heaterSafe()) ESP.restart();
    rebootAt = 0;  // the heater started meanwhile: don't
  }
  if (!mdnsStarted && WiFi.status() == WL_CONNECTED) {
    mdnsStarted = MDNS.begin(cfg::mdns.c_str());
    if (mdnsStarted) {
      MDNS.addService("http", "tcp", 80);
      Serial.printf("-- web page: http://%s.local/ or http://%s/\n", cfg::mdns.c_str(), WiFi.localIP().toString().c_str());
    }
  }
}

}  // namespace web
