/*  ESP32-CAM Face Enroll + Recognition (dHash) + Servo Door (MCPWM) + Gmail Alert
    - Board: AI Thinker ESP32-CAM
    - WiFi: SSID "Vu Kien" (open)
    - Servo: MCPWM on GPIO12
    - Flow: ĐÚNG mặt -> TẮT camera -> mở cửa 5s -> đóng -> xong mới bật lại
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "esp_camera.h"
#include "img_converters.h"
#include <FS.h>
#include "SPIFFS.h"
#include <memory>
#include <vector>

// ===== Wi-Fi =====
const char* WIFI_SSID = "Vu Kien";
const char* WIFI_PASS = "";

// ===== Flash LED =====
#define LED_FLASH_PIN 4

// ===== Servo via MCPWM (ƯU TIÊN) =====
#include "driver/mcpwm.h"
#include "soc/mcpwm_reg.h"
#include "soc/mcpwm_struct.h"

#define SERVO_GPIO        12
#define SERVO_FREQ_HZ     50
#define SERVO_MIN_US      500
#define SERVO_MAX_US      2400
#define SERVO_OPEN_DEG    90
#define SERVO_CLOSE_DEG   0
#define STEP_DEG          2
#define STEP_MS           15

static bool     servoReady = false;
static int      servoAngle = SERVO_CLOSE_DEG;
static int      servoTarget= SERVO_CLOSE_DEG;
static uint32_t nextServoStepAt = 0;
static uint32_t servoAutoCloseAt = 0;

// NEW: cờ bận cửa (đang mở/đang đóng) -> camera phải nhường
static volatile bool doorBusy = false;

static inline uint32_t deg2us(int deg){
  deg = constrain(deg, 0, 180);
  return SERVO_MIN_US + (uint32_t)((SERVO_MAX_US - SERVO_MIN_US) * (deg / 180.0f));
}
static void servoWriteUs(uint32_t us){
  float period_us = 1000000.0f / SERVO_FREQ_HZ; // 20ms
  float duty = (us / period_us) * 100.0f;
  if(duty < 2.0f) duty = 2.0f;
  if(duty > 12.5f) duty = 12.5f;
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, MCPWM_DUTY_MODE_0);
}
void servoSetTarget(int deg){ servoTarget = constrain(deg,0,180); nextServoStepAt=0; }
void servoOpenFor5s(){
  // bắt đầu pha cửa -> camera phải nhường
  doorBusy = true;
  servoSetTarget(SERVO_OPEN_DEG);
  servoAutoCloseAt = millis()+5000UL;
}
void serviceServo(){
  if(!servoReady) return;
  uint32_t now=millis();

  if(servoAutoCloseAt && (int32_t)(now - servoAutoCloseAt) >= 0){
    servoAutoCloseAt = 0;
    servoSetTarget(SERVO_CLOSE_DEG);
  }

  if(servoAngle==servoTarget || now<nextServoStepAt){
    // nếu đã đóng hẳn và không còn lịch auto-close -> hết bận
    if(servoAngle==SERVO_CLOSE_DEG && servoTarget==SERVO_CLOSE_DEG && servoAutoCloseAt==0){
      doorBusy = false;
    }
    return;
  }
  nextServoStepAt = now + STEP_MS;
  int d = servoTarget - servoAngle;
  if(abs(d)<=STEP_DEG) servoAngle = servoTarget;
  else servoAngle += (d>0?STEP_DEG:-STEP_DEG);
  servoWriteUs(deg2us(servoAngle));
}
bool servoInitMCPWM(int pin){
  pinMode(pin, OUTPUT);
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0A, pin);
  mcpwm_config_t cfg; cfg.frequency = SERVO_FREQ_HZ; cfg.cmpr_a=0; cfg.cmpr_b=0;
  cfg.counter_mode = MCPWM_UP_COUNTER; cfg.duty_mode = MCPWM_DUTY_MODE_0;
  if(mcpwm_init(MCPWM_UNIT_0, MCPWM_TIMER_0, &cfg)!=ESP_OK) return false;
  servoReady = true; servoAngle = servoTarget = SERVO_CLOSE_DEG;
  servoWriteUs(deg2us(servoAngle));
  Serial.printf("[SERVO] MCPWM OK @ GPIO%d\n", pin);
  return true;
}

// ===== Camera – AI Thinker =====
#define PWDN_GPIO_NUM     32
#define RESET_GPIO_NUM    -1
#define XCLK_GPIO_NUM      0
#define SIOD_GPIO_NUM     26
#define SIOC_GPIO_NUM     27
#define Y9_GPIO_NUM       35
#define Y8_GPIO_NUM       34
#define Y7_GPIO_NUM       39
#define Y6_GPIO_NUM       36
#define Y5_GPIO_NUM       21
#define Y4_GPIO_NUM       19
#define Y3_GPIO_NUM       18
#define Y2_GPIO_NUM        5
#define VSYNC_GPIO_NUM    25
#define HREF_GPIO_NUM     23
#define PCLK_GPIO_NUM     22

bool camInit(){
  camera_config_t c;
  c.ledc_channel = LEDC_CHANNEL_2; // tách khỏi mọi thứ khác
  c.ledc_timer   = LEDC_TIMER_2;
  c.pin_d0=Y2_GPIO_NUM; c.pin_d1=Y3_GPIO_NUM; c.pin_d2=Y4_GPIO_NUM; c.pin_d3=Y5_GPIO_NUM;
  c.pin_d4=Y6_GPIO_NUM; c.pin_d5=Y7_GPIO_NUM; c.pin_d6=Y8_GPIO_NUM; c.pin_d7=Y9_GPIO_NUM;
  c.pin_xclk=XCLK_GPIO_NUM; c.pin_pclk=PCLK_GPIO_NUM; c.pin_vsync=VSYNC_GPIO_NUM; c.pin_href=HREF_GPIO_NUM;
  c.pin_sscb_sda=SIOD_GPIO_NUM; c.pin_sscb_scl=SIOC_GPIO_NUM;
  c.pin_pwdn=PWDN_GPIO_NUM; c.pin_reset=RESET_GPIO_NUM;
  c.xclk_freq_hz=20000000;
  c.frame_size=FRAMESIZE_QVGA;
  c.pixel_format=PIXFORMAT_JPEG;
  c.jpeg_quality=15;
  c.fb_count=2;
  c.grab_mode=CAMERA_GRAB_LATEST;
  esp_err_t e=esp_camera_init(&c);
  if(e!=ESP_OK){ Serial.printf("[CAM] FAIL 0x%x\n", e); return false; }
  Serial.println("[CAM] OK (LEDC TIMER_2/CH2)"); return true;
}

// ===== SMTP (ESP Mail Client) =====
#include <ESP_Mail_Client.h>

const char* GMAIL_EMAIL    = "youremail@gmail.com";          // TODO
const char* GMAIL_APP_PASS = "YOUR_16_CHAR_APP_PASSWORD";    // TODO
const char* ALERT_TO       = "youremail@gmail.com";          // TODO
const char* FROM_NAME      = "SECURITY";
SMTPSession smtp;

bool sendAlertEmailFromFile(const char* path){
  if(!SPIFFS.exists(path)) return false;

  Session_Config cfg;
  cfg.server.host_name = "smtp.gmail.com";
  cfg.server.port      = 587;
  cfg.login.email      = GMAIL_EMAIL;
  cfg.login.password   = GMAIL_APP_PASS;
  cfg.secure.startTLS  = true;
  cfg.time.ntp_server  = F("pool.ntp.org");
  cfg.time.gmt_offset  = 7 * 3600;

  SMTP_Message msg;
  msg.sender.name  = FROM_NAME;
  msg.sender.email = GMAIL_EMAIL;
  msg.subject      = "ESP32-CAM Alert: Unknown face";
  msg.addRecipient("Owner", ALERT_TO);
  msg.html.content = "<p>Unknown face detected. See attached snapshot.</p>";

  SMTP_Attachment att;
  att.descr.filename    = "intruder.jpg";
  att.descr.mime        = "image/jpeg";
  att.file.path         = path;
  att.file.storage_type = esp_mail_file_storage_type_flash;
  msg.addAttachment(att);

  smtp.debug(0);
  if(!smtp.connect(&cfg)) return false;
  bool ok = MailClient.sendMail(&smtp, &msg);
  smtp.closeSession();
  return ok;
}

// ===== WebServer (1 lần) =====
WebServer server(80);

// ===== UI (HTML Light Theme + Toast + Badge) =====
static const char HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><meta name=viewport content="width=device-width,initial-scale=1">
<title>ESP32-CAM Face + Servo</title>
<style>
:root{
  --bg:#f8fafc; --card:#ffffff; --b:#e2e8f0; --txt:#0f172a; --mut:#64748b;
  --pri:#16a34a; --acc:#2563eb; --warn:#d97706; --dan:#dc2626; --badge:#065f46; --badge-b:#34d399;
}
*{box-sizing:border-box}body{font-family:system-ui;margin:0;background:var(--bg);color:var(--txt)}
.wrap{max-width:1100px;margin:auto;padding:16px}
.card{background:var(--card);border:1px solid var(--b);border-radius:16px;padding:14px;margin:10px 0;box-shadow:0 8px 24px rgba(2,6,23,.06)}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
.btn{padding:9px 13px;border:1px solid var(--b);border-radius:10px;background:#f1f5f9;color:#0f172a;cursor:pointer}
.btn.pri{background:linear-gradient(180deg,#22c55e,#16a34a);border-color:#16a34a;color:#fff}
.btn.acc{background:linear-gradient(180deg,#60a5fa,#3b82f6);border-color:#2563eb;color:#fff}
.btn.warn{background:linear-gradient(180deg,#fbbf24,#f59e0b);border-color:#d97706;color:#fff}
.btn.dan{background:linear-gradient(180deg,#f87171,#ef4444);border-color:#dc2626;color:#fff}
.h3{font-weight:700;margin:0 0 8px}
img.v{width:100%;max-height:58vh;object-fit:contain;border:1px solid var(--b);border-radius:12px;background:#f1f5f9}
.grid6{display:grid;grid-template-columns:repeat(6,1fr);gap:8px}
.thumb{width:100%;height:88px;object-fit:cover;border-radius:10px;border:1px solid var(--b);background:#f1f5f9}
pre{background:#f8fafc;border:1px solid var(--b);border-radius:10px;color:#0f172a;padding:8px;white-space:pre-wrap}
.badge{display:inline-flex;gap:6px;padding:4px 10px;border-radius:999px;background:var(--badge);border:1px solid var(--badge-b);color:#ecfeff}
#toast{position:fixed;left:50%;top:24px;transform:translateX(-50%);background:#111827;color:#fff;padding:10px 14px;border-radius:12px;box-shadow:0 10px 30px rgba(0,0,0,.25);opacity:0;pointer-events:none;transition:opacity .25s, transform .25s;z-index:9999}
#toast.show{opacity:1;transform:translateX(-50%) translateY(0)}
</style></head><body>
<div id="toast"></div>
<div class=wrap>
<div class="card"><div class=row style="justify-content:space-between">
  <div class=h3>ESP32-CAM Face (dHash) + Servo (MCPWM)</div>
  <div id=st class=badge>Idle</div>
</div></div>

<div class=card>
  <div class=h3>1) Live</div>
  <div class=row>
    <button class="btn acc" onclick="startLive()">Start Live</button>
    <button class="btn dan" onclick="stopLive()">Stop</button>
  </div>
  <img id=v1 class=v>
</div>

<div class=card>
  <div class=h3>2) Enroll (đăng ký)</div>
  <div class=row>
    <input id=name type=text placeholder="Tên (vd: admin)" style="min-width:220px">
    <label>Số mẫu</label><input id=sam type=number value=6 min=3 max=20>
    <button class="btn pri" onclick="startEnroll()">Start Enroll</button>
    <button class="btn" onclick="takeSample()">Take sample</button>
  </div>
  <small style="color:var(--mut)">Giữ đủ sáng, 30–70cm; đổi góc trái/phải, cười/không cười.</small>
  <div class="grid6" style="margin-top:8px">
    <img id=t0 class=thumb><img id=t1 class=thumb><img id=t2 class=thumb>
    <img id=t3 class=thumb><img id=t4 class=thumb><img id=t5 class=thumb>
  </div>
  <pre id=elog></pre>
</div>

<div class=card>
  <div class=h3>3) Recognition</div>
  <div class=row>
    <button class="btn pri" onclick="startRec()">Start Recognition</button>
    <button class="btn dan" onclick="stopRec()">Stop</button>
    <label>Threshold</label><input id=th type=number value=20 min=4 max=32>
    <button class="btn warn" onclick="door(1)">Open Door</button>
    <button class="btn" onclick="door(0)">Close Door</button>
  </div>
  <img id=v2 class=v>
  <pre id=rlog></pre>
</div>

<div class=card>
  <div class=h3>4) DB</div>
  <div class=row>
    <button class=btn onclick="listDb()">List</button>
    <input id=rm type=text placeholder="Tên để xoá">
    <button class="btn warn" onclick="rmName()">Remove Name</button>
    <button class="btn dan" onclick="clearDb()">Clear All</button>
  </div>
  <pre id=db></pre>
</div>

<script>
const Q=s=>document.querySelector(s);
const toast = (msg) => {
  const t = Q('#toast'); t.textContent = msg;
  t.classList.add('show'); setTimeout(()=>t.classList.remove('show'), 2500);
};
function setSt(s){ Q('#st').textContent=s; }

// Live
function startLive(){ Q('#v1').src='/stream?ts='+Date.now(); setSt('Live'); }
function stopLive(){ Q('#v1').src=''; setSt('Idle'); }

// Enroll
async function startEnroll(){
  const name=encodeURIComponent(Q('#name').value||'user');
  const n=Q('#sam').value||6;
  Q('#elog').textContent='...';
  const r=await fetch('/enroll/start?name='+name+'&n='+n);
  Q('#elog').textContent=await r.text();
}
function fillThumbs(){ for(let i=0;i<6;i++){ Q('#t'+i).src='/latest.jpg?i='+i+'&ts='+Date.now(); } }
async function takeSample(){
  const r=await fetch('/enroll/capture',{method:'POST'});
  Q('#elog').textContent=await r.text();
  fillThumbs();
}

// Recognition
let recTimer=null, recWatch=null;
async function startRec(){
  const th=Q('#th').value||20;
  Q('#v2').src='/recstream?th='+th+'&ts='+Date.now();
  setSt('Recognizing...');
  if(recTimer) clearInterval(recTimer);
  if(recWatch) clearInterval(recWatch);
  recTimer=setInterval(async()=>{ Q('#rlog').textContent=await (await fetch('/rec_status')).text(); },600);
  recWatch=setInterval(async()=>{
    const e=(await (await fetch('/rec_event')).text()).trim(); // e.g. "MATCH:admin" | "NONE"
    if(e.startsWith('MATCH')){
      const name = e.includes(':') ? e.split(':')[1] : 'user';
      Q('#v2').src=''; setSt('Door opening...');
      toast('✅ Authorized: '+name+' — Door opening');
      await new Promise(r=>setTimeout(r, 6200)); // chờ servo mở 5s và đóng lại (dư buffer)
      Q('#rlog').textContent='Resuming recognition...';
      Q('#v2').src='/recstream?th='+th+'&ts='+Date.now();
      await fetch('/rec_event?ack=1');
    }
  }, 500);
}
function stopRec(){
  Q('#v2').src=''; setSt('Idle');
  if(recTimer) clearInterval(recTimer);
  if(recWatch) clearInterval(recWatch);
  fetch('/rec_stop');
}

// DB
async function listDb(){ Q('#db').textContent=await (await fetch('/db')).text(); }
async function rmName(){ const n=encodeURIComponent(Q('#rm').value||''); if(!n){alert('Nhập tên');return;}
  Q('#db').textContent=await (await fetch('/db/remove?name='+n,{method:'POST'})).text(); }
async function clearDb(){ if(!confirm('Xoá toàn bộ DB?'))return; Q('#db').textContent=await (await fetch('/db/clear',{method:'POST'})).text(); }

// Door
async function door(open){ await fetch(open?'/door/open':'/door/close'); }
fillThumbs();
</script>
</body></html>
)HTML";

// ===== dHash =====
#define CROP_PERCENT 60
uint64_t dHash64(const uint8_t* g){ uint64_t h=0; for(int y=0;y<8;y++){ for(int x=0;x<8;x++){ uint8_t a=g[y*9+x], b=g[y*9+x+1]; h=(h<<1)|(a>b); } } return h; }
int hamming64(uint64_t a,uint64_t b){ return __builtin_popcountll(a^b); }
String toHex64(uint64_t v){ char b[17]; sprintf(b,"%016llX",(unsigned long long)v); return String(b); }
bool fromHex64(const String& s, uint64_t& out){
  if(s.length()!=16) return false; unsigned long long v=0ULL;
  for(char c: s){ int d=(c>='0'&&c<='9')?c-'0':(c>='A'&&c<='F')?c-'A'+10:(c>='a'&&c<='f')?c-'a'+10:-1; if(d<0) return false; v=(v<<4)|d; }
  out=(uint64_t)v; return true;
}
void downsampleGrayCenter(const uint8_t* rgb,int w,int h,int W,int H,uint8_t* out,int cropPercent){
  int cw=(long)w*cropPercent/100, ch=(long)h*cropPercent/100;
  int x0=(w-cw)/2, y0=(h-ch)/2; if(cw<1)cw=1; if(ch<1)ch=1;
  float sx=(float)cw/W, sy=(float)ch/H; int gmin=255,gmax=0;
  for(int j=0;j<H;j++){ for(int i=0;i<W;i++){
    int x=x0+(int)(i*sx); int y=y0+(int)(j*sy); if(x>=w)x=w-1; if(y>=h)y=h-1;
    const uint8_t* p=rgb+(y*w+x)*3;
    // FIX: dùng cộng, KHÔNG phải bitwise AND
    uint8_t g=(uint8_t)(((int)p[0]*77 + (int)p[1]*150 + (int)p[2]*29) >> 8);
    out[j*W+i]=g; if(g<gmin)gmin=g; if(g>gmax)gmax=g;
  }}
  int range=gmax-gmin; if(range<1)range=1;
  for(int k=0;k<W*H;k++){ int v=((int)out[k]-gmin)*255/range; if(v<0)v=0; if(v>255)v=255; out[k]=(uint8_t)v; }
}
bool captureDHash(uint64_t& outHash){
  uint64_t arr[3]; int got=0;
  for(int t=0;t<3;t++){
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(30); continue; }
    int w=fb->width,h=fb->height;
    std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
    bool ok = rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get());
    esp_camera_fb_return(fb);
    if(!ok){ delay(20); continue; }
    uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(),w,h,9,8,gray,CROP_PERCENT);
    arr[got++]=dHash64(gray); delay(60);
  }
  if(got==0) return false;
  if(got==1){ outHash=arr[0]; return true; }
  if(got==2){ outHash=(hamming64(arr[0],arr[1])<=32?arr[0]:arr[1]); return true; }
  uint64_t res=0; for(int i=0;i<64;i++){ int ones=((arr[0]>>i)&1)+((arr[1]>>i)&1)+((arr[2]>>i)&1); if(ones>=2) res|=(1ULL<<i); } outHash=res; return true;
}

// ===== SPIFFS: latest thumbs + DB =====
int latestIndex=0;
String latestPathFn(int i){ return String("/latest/shot")+i+".jpg"; }
bool saveLatestJpeg(const uint8_t* buf,size_t len){
  SPIFFS.mkdir("/latest"); String p=latestPathFn(latestIndex);
  File f=SPIFFS.open(p,FILE_WRITE); if(!f) return false;
  size_t w=f.write(buf,len); f.close(); latestIndex=(latestIndex+1)%6; return w==len;
}
String sanitizeName(const String& in){ String s; for(char c: in){ if(isalnum((unsigned char)c)||c=='-'||c=='_') s+=c; } if(s=="") s="user"; return s; }
String faceFile(const String& name){ return String("/faces/")+sanitizeName(name)+".txt"; }
bool appendHash(const String& name,uint64_t h){
  String p=faceFile(name);
  File f=SPIFFS.open(p,FILE_APPEND);
  if(!f){ SPIFFS.mkdir("/faces"); f=SPIFFS.open(p,FILE_WRITE); if(!f) return false; }
  String line=toHex64(h)+"\n"; size_t n=f.print(line); f.close(); return n==line.length();
}
String listDB(){
  String out; File root=SPIFFS.open("/faces"); if(!root) return "(empty)";
  File file=root.openNextFile(); while(file){
    out+=file.name(); out+="  ";
    int c=0; while(file.available()){ if(file.read()=='\n') c++; }
    out+=String(c)+" samples\n"; file=root.openNextFile();
  }
  return out==""?"(empty)":out;
}
bool removeNameAll(const String& name){ String p=faceFile(name); return SPIFFS.exists(p)?SPIFFS.remove(p):false; }
bool clearAll(){ File root=SPIFFS.open("/faces"); if(!root) return true; File file=root.openNextFile(); bool ok=true; while(file){ ok&=SPIFFS.remove(file.name()); file=root.openNextFile(); } return ok; }
struct Item{ String name; uint64_t h; };
std::vector<Item> loadAll(){
  std::vector<Item> v; File root=SPIFFS.open("/faces"); if(!root) return v;
  File file=root.openNextFile();
  while(file){
    String fn=file.name(); int p=fn.lastIndexOf('/'), q=fn.lastIndexOf('.'); String name=(p>=0&&q>p)?fn.substring(p+1,q):"user";
    file.seek(0); String line;
    while(file.available()){
      char c=(char)file.read();
      if(c=='\n'){ line.trim(); if(line.length()==16){ uint64_t hv; if(fromHex64(line,hv)) v.push_back({name,hv}); } line=""; }
      else line+=c;
    }
    line.trim(); if(line.length()==16){ uint64_t hv; if(fromHex64(line,hv)) v.push_back({name,hv}); }
    file=root.openNextFile();
  }
  return v;
}

// ===== Flash (UNKNOWN) =====
int blinkRemaining=0; bool blinkState=false; uint32_t nextBlinkAt=0;
void scheduleBlink5(){ blinkRemaining=10; nextBlinkAt=millis(); }
void serviceFlash(){
  uint32_t now=millis();
  if(blinkRemaining>0 && now>=nextBlinkAt){
    blinkState=!blinkState; digitalWrite(LED_FLASH_PIN, blinkState?HIGH:LOW);
    blinkRemaining--; nextBlinkAt=now+150;
  }else if(blinkRemaining==0){ digitalWrite(LED_FLASH_PIN, LOW); }
}

// ===== Recognition state =====
bool recognitionActive=false;
int  recognitionThreshold=20;
String recLastStatus="Idle";
String recEvent="NONE"; // "NONE" | "MATCH:<name>"
String recMatchName="";
uint32_t lastEmailAt=0;
const uint32_t ALERT_COOLDOWN_MS = 30000UL;
String enrollName="user";
int    enrollSamples=6;

// ===== WiFi =====
void wifiInit(){
  WiFi.mode(WIFI_STA); WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WiFi] Connecting to \"%s\" ...\n", WIFI_SSID);
  uint32_t t0=millis(); while(WiFi.status()!=WL_CONNECTED && millis()-t0<20000){ delay(300); Serial.print("."); }
  Serial.println(); if(WiFi.status()==WL_CONNECTED){ Serial.print("[WiFi] IP: http://"); Serial.println(WiFi.localIP()); }
  else Serial.println("[WiFi] FAIL");
}

// ===== HTTP Handlers =====
void sendIndex(){
  server.setContentLength(strlen_P(HTML)); server.send(200,"text/html");
  WiFiClient c=server.client(); c.write_P(HTML, strlen_P(HTML));
}

void handleStream(){
  // NEW: nếu cửa đang bận -> không stream (nhường CPU/DRAM cho servo)
  if(doorBusy){ server.send(503,"text/plain","Door in action"); return; }

  WiFiClient client=server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store"); client.println();
  uint32_t last=millis();
  while(client.connected()){
    if(doorBusy) break; // NEW: dừng ngay khi cửa bắt đầu chạy
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(10); yield(); continue; }
    client.print("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: ");
    client.print(fb->len); client.print("\r\n\r\n"); client.write(fb->buf, fb->len); client.print("\r\n");
    saveLatestJpeg(fb->buf, fb->len);
    esp_camera_fb_return(fb);
    uint32_t dt=millis()-last; if(dt<66) delay(66-dt); last=millis();
    serviceServo(); serviceFlash(); yield();
  }
}

void handleLatestJpg(){
  int i=server.hasArg("i")?constrain(server.arg("i").toInt(),0,5):0;
  String p=latestPathFn(i); if(!SPIFFS.exists(p)){ server.send(404,"text/plain","no image"); return; }
  File f=SPIFFS.open(p,FILE_READ);
  server.sendHeader("Cache-Control","no-store"); server.setContentLength(f.size()); server.send(200,"image/jpeg");
  WiFiClient c=server.client(); uint8_t buf[1024]; size_t n; while((n=f.read(buf,sizeof(buf)))>0){ c.write(buf,n);} f.close();
}

void handleEnrollStart(){
  enrollName = sanitizeName(server.hasArg("name")?server.arg("name"):"user");
  enrollSamples = server.hasArg("n")?constrain(server.arg("n").toInt(),3,20):6;
  String s="Enroll for: "+enrollName+" ("+String(enrollSamples)+")\nBấm 'Take sample' để chụp từng ảnh.";
  server.send(200,"text/plain",s);
}
void handleEnrollCapture(){
  static int count=0;
  camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ server.send(503,"text/plain","Capture FAIL"); return; }
  saveLatestJpeg(fb->buf, fb->len);
  int w=fb->width,h=fb->height;
  std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
  bool ok = rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get());
  esp_camera_fb_return(fb);
  if(!ok){ server.send(500,"text/plain","RGB convert FAIL"); return; }
  uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(),w,h,9,8,gray,CROP_PERCENT);
  uint64_t hv = dHash64(gray);
  bool saved = appendHash(enrollName, hv);
  count++;
  String s="["+String(count)+"/"+String(enrollSamples)+"] hash="+toHex64(hv)+(saved?" (saved)":" (save FAIL)");
  if(count>=enrollSamples){ s+="\nDONE."; count=0; }
  server.send(200,"text/plain",s);
}

void handleDoorOpen(){
  doorBusy = true; // NEW
  servoSetTarget(SERVO_OPEN_DEG);
  server.send(200,"text/plain","Door -> OPEN");
}
void handleDoorClose(){
  servoSetTarget(SERVO_CLOSE_DEG);
  // kết thúc bận sẽ do serviceServo() xác nhận khi đóng hẳn
  server.send(200,"text/plain","Door -> CLOSE");
}

void handleRecStream(){
  if(doorBusy){ server.send(503,"text/plain","Door in action"); return; } // NEW

  int th = server.hasArg("th")?server.arg("th").toInt():20; th=constrain(th,4,32);
  recognitionThreshold=th; recognitionActive=true; recLastStatus="Recognizing..."; recEvent="NONE"; recMatchName="";
  auto db = loadAll(); if(db.empty()){ recLastStatus="DB empty. Enroll first."; }

  WiFiClient client=server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store"); client.println();

  uint32_t last=millis(), lastProc=0;
  while(client.connected()){
    if(doorBusy) break; // NEW: nhường khi cửa bận
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(10); yield(); continue; }
    // stream frame
    client.print("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "); client.print(fb->len); client.print("\r\n\r\n");
    client.write(fb->buf, fb->len); client.print("\r\n");
    saveLatestJpeg(fb->buf, fb->len);

    uint32_t now=millis();
    if(now - lastProc >= 400 && recognitionActive && !db.empty()){
      lastProc = now;
      int w=fb->width,h=fb->height;
      std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
      if(rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get())){
        uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(),w,h,9,8,gray,CROP_PERCENT);
        uint64_t hv = dHash64(gray);
        String bestName=""; int bestDist=9999;
        for(auto& it: db){ int d=hamming64(hv,it.h); if(d<bestDist){ bestDist=d; bestName=it.name; } }
        recLastStatus = "hash="+toHex64(hv)+"  best="+bestName+"  dist="+String(bestDist);
        if(bestDist <= recognitionThreshold){
          recLastStatus += "  => MATCH ✅ (Door open 5s rồi close)";
          recMatchName = bestName;
          servoOpenFor5s();                    // NEW: bật cờ doorBusy bên trong
          recEvent="MATCH:"+bestName;          // NEW: trả về kèm tên
          // DỪNG stream ngay để nhường tài nguyên cho servo
          esp_camera_fb_return(fb);
          break;
        }else{
          recLastStatus += "  => UNKNOWN ❌ (Blink + Email if cooldown)";
          if(millis()-lastEmailAt > ALERT_COOLDOWN_MS){
            scheduleBlink5();
            SPIFFS.mkdir("/alert");
            File af=SPIFFS.open("/alert/shot.jpg", FILE_WRITE);
            if(af){ af.write(fb->buf, fb->len); af.close(); lastEmailAt=millis(); }
          }
        }
      }
    }
    esp_camera_fb_return(fb);

    uint32_t dt=millis()-last; if(dt<66) delay(66-dt); last=millis();
    serviceServo(); serviceFlash(); yield();
  }
  recognitionActive=false; recLastStatus="Stopped";
}
void handleRecStop(){ recognitionActive=false; recLastStatus="Stopped"; server.send(200,"text/plain","OK"); }
void handleRecStatus(){ server.send(200,"text/plain",recLastStatus); }
void handleRecEvent(){
  if(server.hasArg("ack")){ recEvent="NONE"; server.send(200,"text/plain","ACK"); }
  else server.send(200,"text/plain",recEvent);
}

// Tuỳ chọn: query trạng thái cửa
void handleDoorStatus(){
  server.send(200,"text/plain", doorBusy ? "BUSY" : "IDLE");
}

void handleCapture(){
  if(doorBusy){ server.send(503,"text/plain","Door in action"); return; } // NEW
  camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ server.send(503,"text/plain","Capture failed"); return; }
  saveLatestJpeg(fb->buf, fb->len);
  server.sendHeader("Cache-Control","no-store");
  server.setContentLength(fb->len); server.send(200,"image/jpeg");
  WiFiClient c=server.client(); c.write(fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

void handleListDb(){ server.send(200,"text/plain",listDB()); }
void handleRemoveName(){ String n=server.hasArg("name")?sanitizeName(server.arg("name")):""; if(n==""){ server.send(400,"text/plain","name required"); return; } bool ok=removeNameAll(n); server.send(200,"text/plain",ok?"Removed":"Not found"); }
void handleClearDb(){ bool ok=clearAll(); server.send(200,"text/plain",ok?"Cleared":"Error"); }

void handleNotFound(){ server.send(404,"text/plain","Not found: "+server.uri()); }

// ===== setup / loop =====
void setup(){
  Serial.begin(115200); delay(200);
  pinMode(LED_FLASH_PIN, OUTPUT); digitalWrite(LED_FLASH_PIN, LOW);

  SPIFFS.begin(true);
  servoInitMCPWM(SERVO_GPIO);
  WiFi.mode(WIFI_STA); WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WiFi] Connecting to \"%s\" ...\n", WIFI_SSID);
  uint32_t t0=millis(); while(WiFi.status()!=WL_CONNECTED && millis()-t0<20000){ delay(300); Serial.print("."); }
  Serial.println(); if(WiFi.status()==WL_CONNECTED){ Serial.print("[WiFi] IP: http://"); Serial.println(WiFi.localIP()); }

  if(!camInit()){ Serial.println("Camera init failed. Halt."); while(true){ delay(1000);} }

  server.on("/",             HTTP_GET, sendIndex);
  server.on("/stream",       HTTP_GET, handleStream);
  server.on("/latest.jpg",   HTTP_GET, handleLatestJpg);

  server.on("/enroll/start", HTTP_GET, handleEnrollStart);
  server.on("/enroll/capture",HTTP_POST, handleEnrollCapture);

  server.on("/recstream",    HTTP_GET, handleRecStream);
  server.on("/rec_stop",     HTTP_GET, handleRecStop);
  server.on("/rec_status",   HTTP_GET, handleRecStatus);
  server.on("/rec_event",    HTTP_GET, handleRecEvent);

  server.on("/door/open",    HTTP_GET, handleDoorOpen);
  server.on("/door/close",   HTTP_GET, handleDoorClose);
  server.on("/door_status",  HTTP_GET, handleDoorStatus); // NEW

  server.on("/capture",      HTTP_GET, handleCapture);
  server.on("/db",           HTTP_GET, handleListDb);
  server.on("/db/remove",    HTTP_POST, handleRemoveName);
  server.on("/db/clear",     HTTP_POST, handleClearDb);
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.println("Open:");
  if(WiFi.status()==WL_CONNECTED){ Serial.print("  http://"); Serial.println(WiFi.localIP()); }
  Serial.println("UI: Live / Enroll / Recognition / DB");
}

void loop(){
  server.handleClient();
  serviceServo();
  serviceFlash();

  // Gửi mail nếu có ảnh alert & đã lưu
  static bool sending=false;
  if(!sending && SPIFFS.exists("/alert/shot.jpg")){
    sending=true;
    bool ok = sendAlertEmailFromFile("/alert/shot.jpg");
    Serial.println(ok ? "[SMTP] Mail sent" : "[SMTP] Mail failed");
    SPIFFS.remove("/alert/shot.jpg");
    sending=false;
  }
}
