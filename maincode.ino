/*
 * SUBO Xbox Controller
 * ESP32-S3 : Wi-Fi hotspot + phone web controller  ->  BLE HID gamepad for Fire TV / Xbox Cloud Gaming
 *
 * Libraries (Arduino IDE > Tools > Manage Libraries / Add .ZIP):
 *   - ESP32-BLE-Gamepad  by lemmingDev   (master / v0.8.0 API, provides <BleGamepad.h>)
 *   - NimBLE-Arduino     by h2zero       (latest 2.x from Library Manager)
 *   - WebSockets         by Markus Sattler (Links2004), 2.6+  (provides <WebSocketsServer.h>)
 *   - WiFi.h and WebServer.h come with the "esp32 by Espressif Systems" board package.
 *
 * Board: ESP32S3 Dev Module, USB CDC On Boot: Enabled, CPU 240 MHz, Flash size = your board's real size.
 *
 * Phone: join Wi-Fi SUBO-XBOX (password below), open http://192.168.4.1
 */

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <BleGamepad.h>
#include <math.h>
#include <string.h>

// ============================== USER SETTINGS ==============================
static const char*    AP_SSID          = "SUBO-XBOX";
static const char*    AP_PASS          = "12345678";       // must be 8+ characters
static const uint8_t  AP_CHANNEL       = 11;               // ch 11 stays clear of BLE advertising channels
static const char*    BLE_NAME         = "SUBO Xbox Controller";
static const char*    BLE_MAKER        = "SUBO";

static const uint32_t PULSE_MS         = 110;              // digital button press length
static const uint32_t REPEAT_GAP_MS    = 35;               // release time between two pulses of the same button
static const uint32_t FAILSAFE_MS      = 700;              // no phone data for this long -> neutral
static const uint32_t MIN_REPORT_MS    = 8;                // BLE report rate limit (don't flood the radio)
static const uint32_t REFRESH_MS       = 200;              // re-send current state (repairs a dropped BLE report)
static const float    STICK_DEADZONE   = 0.12f;            // radial dead-zone, 0.0 - 0.5

// ====================== COMPATIBILITY SWITCHES (flip after testing on the Fire TV) ======================
// Right stick Y: 0 = HID Rz (Android's documented right stick = Z + Rz), 1 = HID Rx (some pads/devices use it)
#define RIGHT_STICK_Y_ON_RX        0
// 1 = swap LT/RT if a gamepad tester shows them reversed
#define SWAP_TRIGGERS              0
// 1 = also press digital L2/R2 (HID buttons 9/10) while LT/RT is held, for apps that ignore the analog axis
#define TRIGGERS_ALSO_PRESS_L2R2   0
// Back/Select button: 1 = gamepad Select ("View" on Xbox), 0 = Android Back key
#define BACK_SENDS_SELECT          1
// Home button: 0 = HID Home key (may open the Fire TV launcher), 1 = gamepad Mode/Guide button (HID button 13)
#define HOME_AS_MODE_BUTTON        0
// ================================================================================================

// Digital slots (bit number in the 16-bit edge mask sent by the phone page)
enum Slot : uint8_t {
  S_A = 0, S_B, S_X, S_Y, S_LB, S_RB, S_L3, S_R3,
  S_START, S_BACK, S_MENU, S_HOME,
  S_UP, S_DOWN, S_LEFT, S_RIGHT,
  S_COUNT
};

// Slot -> HID button number. Android maps HID buttons 1,2,4,5,7,8,14,15 to A,B,X,Y,L1,R1,THUMBL,THUMBR,
// and 11/12/13 to SELECT/START/MODE (button 3 and 6 are BUTTON_C / BUTTON_Z, so they are skipped on purpose).
static const uint8_t BTN_MAP[8] = { BUTTON_1, BUTTON_2, BUTTON_4, BUTTON_5, BUTTON_7, BUTTON_8, BUTTON_14, BUTTON_15 };

// ================================ GLOBALS ================================
BleGamepad              bleGamepad(BLE_NAME, BLE_MAKER, 100);
BleGamepadConfiguration gpConfig;
WebServer               http(80);
WebSocketsServer        wsServer(81);

struct Input {
  int8_t  lx = 0, ly = 0, rx = 0, ry = 0;   // -127..127
  uint8_t lt = 0, rt = 0;                   // 0..100 %
};
static Input    inp;
static uint32_t lastFrameMs = 0;
static bool     gotFrame    = false;

enum PulseState : uint8_t { P_IDLE, P_DOWN, P_GAP };
struct Pulse { PulseState s = P_IDLE; uint32_t until = 0; bool queued = false; };
static Pulse pulses[S_COUNT];

struct OutState {
  int16_t  lx, ly, rx, ry, lt, rt;
  uint16_t btn;      // bit = slot, 1 = currently down
  uint8_t  hat;
  uint8_t  pad;
};
static OutState sentState;
static uint32_t lastReportMs  = 0;
static bool     bleWasConnected = false;
static bool     forceSend       = true;

// ============================== EMBEDDED WEB PAGE ==============================
static const char INDEX_HTML[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover">
<meta name="theme-color" content="#0b0e11">
<title>SUBO Xbox Controller</title>
<style>
:root{--u:3.6px;--bg:#0b0e11;--p:#222a33;--ln:#3a4652;--tx:#e8edf2;--dm:#8a97a4;--on:#4a5a6b}
*{box-sizing:border-box;-webkit-tap-highlight-color:transparent;-webkit-touch-callout:none;-webkit-user-select:none;user-select:none;touch-action:none}
html,body{margin:0;height:100%;overflow:hidden;background:var(--bg);color:var(--tx);overscroll-behavior:none;
 font:700 calc(var(--u)*4) system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
#pad{position:absolute;left:0;top:0;right:0;bottom:0}
.e{position:absolute;left:var(--x);top:var(--y);width:calc(var(--u)*var(--w));height:calc(var(--u)*var(--h,var(--w)));transform:translate(-50%,-50%)}
.b{display:flex;align-items:center;justify-content:center;background:var(--p);border:2px solid var(--ln);border-radius:calc(var(--u)*3);color:var(--tx)}
.b.on{background:var(--on);border-color:#b8c7d6}
.r{border-radius:50%}
.a{color:#2fbf4a;border-color:#2fbf4a}.bb{color:#e5483f;border-color:#e5483f}
.xx{color:#3b82f6;border-color:#3b82f6}.y{color:#f2c230;border-color:#f2c230}
.a.on,.bb.on,.xx.on,.y.on{color:#fff}
.a.on{background:#2fbf4a}.bb.on{background:#e5483f}.xx.on{background:#3b82f6}.y.on{background:#f2c230;color:#111}
.s{border-radius:50%;background:radial-gradient(circle,#1a2027 0%,#141a20 100%);border:2px solid var(--ln)}
.k{position:absolute;left:50%;top:50%;width:46%;height:46%;margin:-23% 0 0 -23%;border-radius:50%;background:#5b6b7b;border:2px solid #9fb0c0}
.dp{position:absolute;width:34%;height:34%}
.dp.u{left:33%;top:0}.dp.d{left:33%;bottom:0}.dp.l{left:0;top:33%}.dp.rr{right:0;top:33%}
.dm{position:absolute;left:33%;top:33%;width:34%;height:34%;background:var(--p)}
.t{font-size:calc(var(--u)*3.4);color:var(--dm);display:flex;align-items:center;justify-content:center;gap:calc(var(--u)*2)}
.dt{width:calc(var(--u)*2.6);height:calc(var(--u)*2.6);border-radius:50%;background:#b33;display:inline-block;margin-right:calc(var(--u)*1)}
.dt.g{background:#2fbf4a}
#rot{display:none;position:fixed;left:0;top:0;right:0;bottom:0;background:#0b0e11;z-index:9;align-items:center;justify-content:center;
 text-align:center;font-size:18px;padding:24px;color:var(--tx)}
@media (orientation:portrait){#rot{display:flex}}
</style></head><body>
<div id="rot">Rotate your phone to landscape</div>
<div id="pad">
 <!-- top row -->
 <div class="e b" data-t="lt" style="--x:8%;--y:9%;--w:21;--h:12">LT</div>
 <div class="e b" data-b="4"  style="--x:22%;--y:9%;--w:19;--h:12">LB</div>
 <div class="e b" data-b="5"  style="--x:78%;--y:9%;--w:19;--h:12">RB</div>
 <div class="e b" data-t="rt" style="--x:92%;--y:9%;--w:21;--h:12">RT</div>
 <!-- status / tools -->
 <div class="e t" style="--x:50%;--y:8%;--w:36;--h:8"><span><i class="dt" id="dLink"></i>Phone</span><span><i class="dt" id="dTv"></i>TV</span></div>
 <div class="e b" id="trg" style="--x:40%;--y:21%;--w:15;--h:8">TRG 100%</div>
 <div class="e b" id="fs"  style="--x:60%;--y:21%;--w:15;--h:8">Fullscreen</div>
 <!-- left stick + L3 -->
 <div class="e s" data-s="l" style="--x:15%;--y:40%;--w:38"><div class="k"></div></div>
 <div class="e b" data-b="6" style="--x:8%;--y:68%;--w:11;--h:8">L3</div>
 <!-- d-pad -->
 <div class="e" style="--x:33%;--y:76%;--w:32">
  <div class="dm"></div>
  <div class="dp b u" data-b="12">&#9650;</div>
  <div class="dp b d" data-b="13">&#9660;</div>
  <div class="dp b l" data-b="14">&#9664;</div>
  <div class="dp b rr" data-b="15">&#9654;</div>
 </div>
 <!-- centre buttons -->
 <div class="e b" data-b="8"  style="--x:44%;--y:38%;--w:17;--h:11">Start</div>
 <div class="e b" data-b="9"  style="--x:56%;--y:38%;--w:17;--h:11">Back</div>
 <div class="e b" data-b="10" style="--x:44%;--y:52%;--w:17;--h:11">Menu</div>
 <div class="e b" data-b="11" style="--x:56%;--y:52%;--w:17;--h:11">Home</div>
 <!-- ABXY -->
 <div class="e b r y"  data-b="3" style="--x:86%;--y:22%;--w:17">Y</div>
 <div class="e b r xx" data-b="2" style="--x:78.5%;--y:40%;--w:17">X</div>
 <div class="e b r bb" data-b="1" style="--x:93.5%;--y:40%;--w:17">B</div>
 <div class="e b r a"  data-b="0" style="--x:86%;--y:58%;--w:17">A</div>
 <!-- right stick + R3 -->
 <div class="e s" data-s="r" style="--x:68%;--y:76%;--w:38"><div class="k"></div></div>
 <div class="e b" data-b="7" style="--x:92%;--y:72%;--w:11;--h:8">R3</div>
</div>
<script>
(function(){
'use strict';
var FRAME_MS=15, KEEPALIVE_MS=200;
var st={lx:0,ly:0,rx:0,ry:0,lt:0,rt:0}, edges=0, trg=100, trgList=[100,75,50,25];
var ws=null, open=false, last=0, timer=null;
var root=document.documentElement;

function fit(){root.style.setProperty('--u',(window.innerHeight/100)+'px');}
fit();window.addEventListener('resize',fit);window.addEventListener('orientationchange',fit);

function dot(id,on){var e=document.getElementById(id);if(e){e.className=on?'dt g':'dt';}}
dot('dLink',0);dot('dTv',0);

function flush(){
  if(!open){edges=0;return;}
  if(!edges&&ws.bufferedAmount>0){if(!timer){timer=setTimeout(function(){timer=null;flush();},4);}return;}
  var b=new ArrayBuffer(8),i=new Int8Array(b),u=new Uint8Array(b);
  i[0]=st.lx;i[1]=st.ly;i[2]=st.rx;i[3]=st.ry;
  u[4]=st.lt;u[5]=st.rt;u[6]=edges&255;u[7]=(edges>>8)&255;
  edges=0;
  try{ws.send(b);}catch(e){}
  last=performance.now();
}
function kick(){
  var w=FRAME_MS-(performance.now()-last);
  if(w<=0){flush();}
  else if(!timer){timer=setTimeout(function(){timer=null;flush();},w);}
}
function neutral(){
  st.lx=st.ly=st.rx=st.ry=st.lt=st.rt=0;
  document.querySelectorAll('.k').forEach(function(k){k.style.transform='';});
  document.querySelectorAll('.on').forEach(function(e){e.classList.remove('on');});
  flush();
}

function connect(){
  ws=new WebSocket('ws://'+location.hostname+':81/');
  ws.binaryType='arraybuffer';
  ws.onopen=function(){open=true;dot('dLink',1);flush();};
  ws.onclose=function(){open=false;dot('dLink',0);dot('dTv',0);setTimeout(connect,500);};
  ws.onerror=function(){try{ws.close();}catch(e){}};
  ws.onmessage=function(m){
    if(typeof m.data==='string'){
      if(m.data==='ble:1'){dot('dTv',1);}else if(m.data==='ble:0'){dot('dTv',0);}
    }
  };
}
connect();
setInterval(function(){if(open&&performance.now()-last>=KEEPALIVE_MS){flush();}},100);

/* digital pulse buttons: only the touch-down edge is sent, the ESP32 makes the 110 ms pulse */
document.querySelectorAll('[data-b]').forEach(function(el){
  var bit=1<<(+el.dataset.b);
  el.addEventListener('pointerdown',function(e){e.preventDefault();el.classList.add('on');edges|=bit;flush();});
  var off=function(){el.classList.remove('on');};
  el.addEventListener('pointerup',off);
  el.addEventListener('pointercancel',off);
  el.addEventListener('pointerleave',off);
});

/* analog triggers: held while touched */
document.querySelectorAll('[data-t]').forEach(function(el){
  var k=el.dataset.t, pid=null;
  el.addEventListener('pointerdown',function(e){
    e.preventDefault();if(pid!==null){return;}
    pid=e.pointerId;try{el.setPointerCapture(pid);}catch(x){}
    el.classList.add('on');st[k]=trg;kick();
  });
  var up=function(e){if(e.pointerId!==pid){return;}pid=null;el.classList.remove('on');st[k]=0;kick();};
  el.addEventListener('pointerup',up);
  el.addEventListener('pointercancel',up);
  el.addEventListener('lostpointercapture',up);
});

/* analog sticks: follow the finger, centre on release */
document.querySelectorAll('[data-s]').forEach(function(el){
  var k=el.dataset.s, knob=el.querySelector('.k'), pid=null, cx=0, cy=0, R=1, kr=0;
  function set(vx,vy){
    st[k+'x']=Math.round(vx*127);st[k+'y']=Math.round(vy*127);
    var m=R-kr;knob.style.transform='translate('+(vx*m)+'px,'+(vy*m)+'px)';kick();
  }
  function move(e){
    if(e.pointerId!==pid){return;}
    var dx=(e.clientX-cx)/R, dy=(e.clientY-cy)/R, d=Math.hypot(dx,dy);
    if(d>1){dx/=d;dy/=d;}
    set(dx,dy);
  }
  el.addEventListener('pointerdown',function(e){
    e.preventDefault();if(pid!==null){return;}
    pid=e.pointerId;try{el.setPointerCapture(pid);}catch(x){}
    var r=el.getBoundingClientRect();R=r.width/2;cx=r.left+R;cy=r.top+r.height/2;
    kr=knob.getBoundingClientRect().width/2;move(e);
  });
  el.addEventListener('pointermove',move);
  var up=function(e){if(e.pointerId!==pid){return;}pid=null;set(0,0);};
  el.addEventListener('pointerup',up);
  el.addEventListener('pointercancel',up);
  el.addEventListener('lostpointercapture',up);
});

/* trigger strength chip (applies to LT and RT presses) */
var trgEl=document.getElementById('trg');
trgEl.addEventListener('click',function(){
  trg=trgList[(trgList.indexOf(trg)+1)%trgList.length];
  trgEl.textContent='TRG '+trg+'%';
  if(st.lt>0){st.lt=trg;}if(st.rt>0){st.rt=trg;}kick();
});

/* fullscreen (Android Chrome); iPhone Safari does not allow it for web pages */
var fsEl=document.getElementById('fs');
fsEl.addEventListener('click',function(){
  var d=document,el=d.documentElement;
  if(d.fullscreenElement||d.webkitFullscreenElement){(d.exitFullscreen||d.webkitExitFullscreen).call(d);return;}
  var rq=el.requestFullscreen||el.webkitRequestFullscreen;
  if(!rq){fsEl.textContent='No fullscreen';return;}
  try{
    Promise.resolve(rq.call(el)).then(function(){
      try{screen.orientation.lock('landscape').catch(function(){});}catch(e){}
    }).catch(function(){fsEl.textContent='No fullscreen';});
  }catch(e){fsEl.textContent='No fullscreen';}
});

document.addEventListener('contextmenu',function(e){e.preventDefault();});
document.addEventListener('visibilitychange',function(){if(document.hidden){neutral();}});
window.addEventListener('blur',neutral);
window.addEventListener('pagehide',neutral);
})();
</script></body></html>
)rawliteral";

// ================================ INPUT HANDLING ================================
static inline bool timeReached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

static void pulseTrigger(uint8_t slot, uint32_t now) {
  Pulse& p = pulses[slot];
  if (p.s == P_IDLE) { p.s = P_DOWN; p.until = now + PULSE_MS; }
  else               { p.queued = true; }          // a tap during a pulse/gap is replayed once afterwards
}

static void pulseUpdate(uint32_t now) {
  for (uint8_t i = 0; i < S_COUNT; i++) {
    Pulse& p = pulses[i];
    if (p.s == P_DOWN && timeReached(now, p.until)) {
      p.s = P_GAP; p.until = now + REPEAT_GAP_MS;
    } else if (p.s == P_GAP && timeReached(now, p.until)) {
      if (p.queued) { p.queued = false; p.s = P_DOWN; p.until = now + PULSE_MS; }
      else          { p.s = P_IDLE; }
    }
  }
}

static void resetInputs() {
  inp = Input();
  for (uint8_t i = 0; i < S_COUNT; i++) pulses[i] = Pulse();
}

static void handleFrame(const uint8_t* p, uint32_t now) {
  inp.lx = (int8_t)p[0]; inp.ly = (int8_t)p[1];
  inp.rx = (int8_t)p[2]; inp.ry = (int8_t)p[3];
  inp.lt = p[4] > 100 ? 100 : p[4];
  inp.rt = p[5] > 100 ? 100 : p[5];
  uint16_t edges = (uint16_t)p[6] | ((uint16_t)p[7] << 8);
  for (uint8_t i = 0; i < S_COUNT; i++) {
    if (edges & (1u << i)) pulseTrigger(i, now);
  }
  lastFrameMs = now;
  gotFrame = true;
}

static void stickToAxes(int8_t ix, int8_t iy, int16_t& ox, int16_t& oy) {
  float x = ix / 127.0f, y = iy / 127.0f;
  float m = sqrtf(x * x + y * y);
  if (m < STICK_DEADZONE) { ox = 0; oy = 0; return; }
  if (m > 1.0f) { x /= m; y /= m; m = 1.0f; }
  float s = ((m - STICK_DEADZONE) / (1.0f - STICK_DEADZONE)) / m;
  ox = (int16_t)lroundf(x * s * 32767.0f);
  oy = (int16_t)lroundf(y * s * 32767.0f);
}

static uint8_t hatFrom(bool u, bool d, bool l, bool r) {
  if (u && d) { u = false; d = false; }
  if (l && r) { l = false; r = false; }
  if (u && r) return HAT_UP_RIGHT;
  if (d && r) return HAT_DOWN_RIGHT;
  if (d && l) return HAT_DOWN_LEFT;
  if (u && l) return HAT_UP_LEFT;
  if (u) return HAT_UP;
  if (r) return HAT_RIGHT;
  if (d) return HAT_DOWN;
  if (l) return HAT_LEFT;
  return HAT_CENTERED;
}

static OutState buildState() {
  OutState s;
  memset(&s, 0, sizeof(s));
  stickToAxes(inp.lx, inp.ly, s.lx, s.ly);
  stickToAxes(inp.rx, inp.ry, s.rx, s.ry);
  int16_t lt = (int16_t)((uint32_t)inp.lt * 32767u / 100u);
  int16_t rt = (int16_t)((uint32_t)inp.rt * 32767u / 100u);
#if SWAP_TRIGGERS
  s.lt = rt; s.rt = lt;
#else
  s.lt = lt; s.rt = rt;
#endif
  for (uint8_t i = 0; i < S_COUNT; i++) {
    if (pulses[i].s == P_DOWN) s.btn |= (uint16_t)(1u << i);
  }
  s.hat = hatFrom(s.btn & (1u << S_UP), s.btn & (1u << S_DOWN), s.btn & (1u << S_LEFT), s.btn & (1u << S_RIGHT));
  return s;
}

static void applyToBle(const OutState& s) {
  bleGamepad.setLeftThumb(s.lx, s.ly);
  bleGamepad.setZ(s.rx);                       // right stick X
#if RIGHT_STICK_Y_ON_RX
  bleGamepad.setRX(s.ry);                      // right stick Y (Android-style)
#else
  bleGamepad.setRZ(s.ry);                      // right stick Y (Windows-style)
#endif
  bleGamepad.setBrake(s.lt);                   // LT -> Android BRAKE
  bleGamepad.setAccelerator(s.rt);             // RT -> Android GAS
  bleGamepad.setHat1(s.hat);

  for (uint8_t i = 0; i < 8; i++) {
    if (s.btn & (1u << i)) bleGamepad.press(BTN_MAP[i]); else bleGamepad.release(BTN_MAP[i]);
  }
#if TRIGGERS_ALSO_PRESS_L2R2
  if (s.lt > 0) bleGamepad.press(BUTTON_9);  else bleGamepad.release(BUTTON_9);
  if (s.rt > 0) bleGamepad.press(BUTTON_10); else bleGamepad.release(BUTTON_10);
#endif

  if (s.btn & (1u << S_START)) bleGamepad.pressStart(); else bleGamepad.releaseStart();
  if (s.btn & (1u << S_MENU))  bleGamepad.pressMenu();  else bleGamepad.releaseMenu();
#if BACK_SENDS_SELECT
  if (s.btn & (1u << S_BACK))  bleGamepad.pressSelect(); else bleGamepad.releaseSelect();
#else
  if (s.btn & (1u << S_BACK))  bleGamepad.pressBack();   else bleGamepad.releaseBack();
#endif
#if HOME_AS_MODE_BUTTON
  if (s.btn & (1u << S_HOME))  bleGamepad.press(BUTTON_13); else bleGamepad.release(BUTTON_13);
#else
  if (s.btn & (1u << S_HOME))  bleGamepad.pressHome();   else bleGamepad.releaseHome();
#endif

  bleGamepad.sendReport();
}

static void pushReport(uint32_t now) {
  bool connected = bleGamepad.isConnected();
  if (connected != bleWasConnected) {
    bleWasConnected = connected;
    forceSend = true;
    wsServer.broadcastTXT(connected ? "ble:1" : "ble:0");
    Serial.println(connected ? "BLE: host connected" : "BLE: host disconnected");
  }
  if (!connected) return;

  OutState want = buildState();
  bool changed  = memcmp(&want, &sentState, sizeof(OutState)) != 0;
  bool due      = forceSend || changed || (now - lastReportMs >= REFRESH_MS);
  if (!due) return;
  // Button/D-pad changes go out immediately (human-rate, keeps the pulse exactly PULSE_MS long);
  // continuous stick/trigger changes are rate-limited so the BLE radio is not flooded.
  bool urgent = (want.btn != sentState.btn) || (want.hat != sentState.hat);
  if (!forceSend && !urgent && (now - lastReportMs) < MIN_REPORT_MS) return;

  applyToBle(want);
  sentState    = want;
  lastReportMs = now;
  forceSend    = false;
}

// ================================ NETWORK CALLBACKS ================================
static void onWsEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      wsServer.sendTXT(num, bleGamepad.isConnected() ? "ble:1" : "ble:0");
      break;
    case WStype_DISCONNECTED:
      resetInputs();
      forceSend = true;
      break;
    case WStype_BIN:
      if (length >= 8) handleFrame(payload, millis());
      break;
    default:
      break;
  }
}

static void handleRoot() {
  http.sendHeader("Cache-Control", "no-store");
  http.send_P(200, "text/html", INDEX_HTML);
}

// ================================ ARDUINO ================================
void setup() {
  Serial.begin(115200);
  memset(&sentState, 0, sizeof(sentState));

  // --- BLE HID gamepad (Generic HID mode is the library default; Android needs it) ---
  gpConfig.setAutoReport(false);                                  // we call sendReport() ourselves
  gpConfig.setControllerType(CONTROLLER_TYPE_GAMEPAD);
  gpConfig.setButtonCount(16);
  gpConfig.setHatSwitchCount(1);
#if RIGHT_STICK_Y_ON_RX
  gpConfig.setWhichAxes(true, true, true, true, false, false, false, false);   // X, Y, Z, Rx
#else
  gpConfig.setWhichAxes(true, true, true, false, false, true, false, false);   // X, Y, Z, Rz
#endif
  gpConfig.setWhichSimulationControls(false, false, true, true, false);        // accelerator + brake = RT + LT on Android
  gpConfig.setWhichSpecialButtons(true, true, true, true, true, false, false, false); // start, select, menu, home, back
  gpConfig.setAxesMin(-32767);
  gpConfig.setAxesMax(32767);
  gpConfig.setSimulationMin(0);
  gpConfig.setSimulationMax(32767);
  bleGamepad.begin(&gpConfig);

  // --- Wi-Fi hotspot + web server + WebSocket ---
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL, 0, 2);
  Serial.print("Hotspot ");  Serial.print(AP_SSID);
  Serial.print("  page: http://"); Serial.println(WiFi.softAPIP());

  http.on("/", HTTP_GET, handleRoot);
  http.onNotFound([]() { http.send(404, "text/plain", "Not found"); });
  http.begin();

  wsServer.begin();
  wsServer.onEvent(onWsEvent);
}

void loop() {
  http.handleClient();
  wsServer.loop();

  uint32_t now = millis();
  if (gotFrame && (now - lastFrameMs) > FAILSAFE_MS) {   // phone went quiet -> neutral, nothing stuck
    resetInputs();
    gotFrame = false;
    forceSend = true;
  }
  pulseUpdate(now);
  pushReport(now);
  delay(1);
}
