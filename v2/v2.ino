/*
  ESP32-CAM: Stream + Enroll + Continuous Recognition (dHash) + Gmail Alert
  - Không dùng ESP-WHO; nhẹ, dễ chạy trên ESP32-CAM.
  - Khi MATCH: Flash ON 5s.
  - Khi UNKNOWN: Flash nháy 5 lần + Gửi ảnh cảnh báo Gmail (587 STARTTLS).

  Board: AI Thinker ESP32-CAM
  WiFi : SSID "Vu Kien" (open / không mật khẩu)
*/

#include <Arduino.h>
#include <WiFi.h>
#include "esp_camera.h"
#include "img_converters.h"
#include <WebServer.h>
#include <FS.h>
#include "SPIFFS.h"
#include <memory>

// ====== ESP Mail Client (cài từ Library Manager: "ESP Mail Client" by Mobizt) ======
#include <ESP_Mail_Client.h>

// ====== Wi-Fi ======
const char* WIFI_SSID = "Vu Kien";
const char* WIFI_PASS = "";

// ====== Gmail SMTP ======
const char* GMAIL_EMAIL    = "tnluatvn@gmail.com";
const char* GMAIL_APP_PASS = "YOUR_16_CHAR_APP_PASSWORD";   // <-- ĐIỀN App Password 16 ký tự
const char* ALERT_TO       = "tnluatvn@gmail.com";
const char* FROM_NAME      = "Business Law";

// ====== AI Thinker ESP32-CAM pin map ======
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

#define LED_FLASH_PIN      4

// chỉ lấy vùng giữa ảnh để giảm nhiễu nền
#define CROP_PERCENT 60   // 50–70 hợp lý
// cooldown gửi email (tránh spam)
#define ALERT_COOLDOWN_MS 30000UL

WebServer server(80);
SMTPSession smtp;

// ====== UI (HTML) ======
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><title>ESP32-CAM Face (dHash)</title>
<style>
body{font-family:system-ui,Arial;margin:16px;max-width:1100px}
.card{border:1px solid #ddd;border-radius:12px;padding:12px;margin:0 0 14px}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
.btn{padding:8px 12px;border:1px solid #888;border-radius:8px;background:#f5f5f5;cursor:pointer}
input[type=text],input[type=number]{padding:6px 8px;border:1px solid #bbb;border-radius:8px}
img.thumb{width:150px;height:auto;border:1px solid #ccc;border-radius:8px}
#view{max-width:100%;border:1px solid #ccc;border-radius:8px}
pre{background:#f7f7f7;padding:8px;border-radius:8px;white-space:pre-wrap;overflow:auto}
small{color:#666}
h3{margin:6px 0 10px}
.badge{display:inline-block;padding:2px 8px;border-radius:999px;background:#eee;margin-left:8px}
</style></head><body>
<h2>ESP32-CAM Face (dHash + SPIFFS) <span id="status" class="badge">Idle</span></h2>

<div class="card">
  <h3>1) Live</h3>
  <div class="row">
    <button class="btn" onclick="startStream()">Start Stream</button>
    <button class="btn" onclick="stopStream()">Stop Stream</button>
    <button class="btn" onclick="capture()">Capture</button>
    <button class="btn" onclick="flash(1)">Flash ON</button>
    <button class="btn" onclick="flash(0)">Flash OFF</button>
  </div>
  <img id="view" src="" alt="video">
</div>

<div class="card">
  <h3>2) Enroll (Đăng ký)</h3>
  <div class="row">
    <input id="name" type="text" placeholder="Tên (vd: admin)" style="min-width:260px">
    <label>Mẫu:</label><input id="samples" type="number" value="6" min="3" max="20">
    <button class="btn" onclick="enroll()">Start Enroll</button>
  </div>
  <small>Gợi ý: đủ sáng, 30–70cm, đổi góc trái/phải, cười/không cười.</small>
  <pre id="log"></pre>
  <div class="row" id="thumbs">
    <img class="thumb" id="t0"><img class="thumb" id="t1">
    <img class="thumb" id="t2"><img class="thumb" id="t3">
    <img class="thumb" id="t4"><img class="thumb" id="t5">
  </div>
</div>

<div class="card">
  <h3>3) Continuous Recognition</h3>
  <div class="row">
    <button class="btn" onclick="startRec()">Start Recognition</button>
    <button class="btn" onclick="stopRec()">Stop Recognition</button>
    <label>Threshold</label><input id="th" type="number" value="20" min="4" max="32">
  </div>
  <pre id="rec"></pre>
</div>

<div class="card">
  <h3>4) Database</h3>
  <div class="row">
    <button class="btn" onclick="listDb()">List</button>
    <input id="rmname" type="text" placeholder="Tên để xoá">
    <button class="btn" onclick="removeName()">Remove Name</button>
    <button class="btn" style="border-color:#c33;color:#c33" onclick="clearDb()">Clear All</button>
  </div>
  <pre id="db"></pre>
</div>

<script>
const Q = s=>document.querySelector(s);
function setStatus(t){ Q('#status').textContent=t; }
function startStream(){ Q('#view').src='/stream?ts='+Date.now(); setStatus('Streaming'); }
function stopStream(){ Q('#view').src=''; setStatus('Idle'); }
function capture(){ Q('#view').src='/capture?ts='+Date.now(); }
async function flash(v){ await fetch('/flash?on='+v); }
function refreshThumbs(){ for(let i=0;i<6;i++){ Q('#t'+i).src='/latest.jpg?i='+i+'&ts='+Date.now(); } }
async function enroll(){
  const name = encodeURIComponent(Q('#name').value||'user');
  const n = Q('#samples').value||6;
  Q('#log').textContent='...';
  const r = await fetch('/enroll?name='+name+'&n='+n,{method:'POST'});
  Q('#log').textContent = await r.text();
  refreshThumbs();
}
async function startRec(){
  const th = Q('#th').value||20;
  Q('#view').src='/recstream?th='+th+'&ts='+Date.now();
  setStatus('Recognizing...');
  if (window._recTimer) clearInterval(window._recTimer);
  window._recTimer = setInterval(async()=>{
    let s = await (await fetch('/rec_status')).text();
    Q('#rec').textContent = s;
  }, 600);
}
function stopRec(){
  Q('#view').src='';
  setStatus('Idle');
  if (window._recTimer) clearInterval(window._recTimer);
  fetch('/rec_stop');
}
async function listDb(){ const r = await fetch('/db'); Q('#db').textContent = await r.text(); }
async function removeName(){ const name = encodeURIComponent(Q('#rmname').value||''); if(!name){ alert('Nhập tên'); return; }
  const r = await fetch('/db/remove?name='+name,{method:'POST'}); Q('#db').textContent = await r.text(); }
async function clearDb(){ if(!confirm('Xoá toàn bộ DB?')) return; const r = await fetch('/db/clear',{method:'POST'}); Q('#db').textContent = await r.text(); }
refreshThumbs();
</script>
</body></html>
)HTML";

// ====== WiFi / Camera ======
bool initWiFi(){
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WiFi] Connecting to \"%s\" ...\n", WIFI_SSID);
  unsigned long t0 = millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-t0<20000){ delay(300); Serial.print("."); }
  Serial.println();
  if (WiFi.status()==WL_CONNECTED){ Serial.print("[WiFi] OK, IP = "); Serial.println(WiFi.localIP()); return true; }
  Serial.println("[WiFi] FAIL"); return false;
}

bool initCamera(){
  camera_config_t cfg;
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.ledc_timer   = LEDC_TIMER_0;
  cfg.pin_d0=Y2_GPIO_NUM; cfg.pin_d1=Y3_GPIO_NUM; cfg.pin_d2=Y4_GPIO_NUM; cfg.pin_d3=Y5_GPIO_NUM;
  cfg.pin_d4=Y6_GPIO_NUM; cfg.pin_d5=Y7_GPIO_NUM; cfg.pin_d6=Y8_GPIO_NUM; cfg.pin_d7=Y9_GPIO_NUM;
  cfg.pin_xclk=XCLK_GPIO_NUM; cfg.pin_pclk=PCLK_GPIO_NUM; cfg.pin_vsync=VSYNC_GPIO_NUM; cfg.pin_href=HREF_GPIO_NUM;
  cfg.pin_sscb_sda=SIOD_GPIO_NUM; cfg.pin_sscb_scl=SIOC_GPIO_NUM;
  cfg.pin_pwdn=PWDN_GPIO_NUM; cfg.pin_reset=RESET_GPIO_NUM;
  cfg.xclk_freq_hz=20000000;
  cfg.frame_size=FRAMESIZE_QVGA;     // nếu yếu thì đổi QQVGA
  cfg.pixel_format=PIXFORMAT_JPEG;
  cfg.jpeg_quality=15;
  cfg.fb_count=2;
  cfg.grab_mode=CAMERA_GRAB_LATEST;

  esp_err_t err = esp_camera_init(&cfg);
  if (err != ESP_OK){ Serial.printf("[CAM] Init failed (0x%x)\n", err); return false; }
  Serial.println("[CAM] Init OK"); return true;
}

// ====== dHash helpers ======
uint64_t dHash64(const uint8_t* g){
  uint64_t h=0; for(int y=0;y<8;y++){ for(int x=0;x<8;x++){ uint8_t a=g[y*9+x], b=g[y*9+x+1]; h=(h<<1)|(a>b); } } return h;
}
int hamming64(uint64_t a, uint64_t b){ return __builtin_popcountll(a^b); }
String toHex64(uint64_t v){ char b[17]; sprintf(b,"%016llX",(unsigned long long)v); return String(b); }
bool fromHex64(const String& s, uint64_t& out){
  if(s.length()!=16) return false; unsigned long long v=0ULL;
  for(char c: s){ int d=(c>='0'&&c<='9')?c-'0':(c>='A'&&c<='F')?c-'A'+10:(c>='a'&&c<='f')?c-'a'+10:-1; if(d<0) return false; v=(v<<4)|d; }
  out=(uint64_t)v; return true;
}

// Downsample vùng giữa + normalize
void downsampleGrayCenter(const uint8_t* rgb, int w, int h, int W, int H, uint8_t* out, int cropPercent){
  int cw=(long)w*cropPercent/100, ch=(long)h*cropPercent/100;
  int x0=(w-cw)/2, y0=(h-ch)/2; if(cw<1)cw=1; if(ch<1)ch=1;
  float sx=(float)cw/W, sy=(float)ch/H; int gmin=255,gmax=0;
  for(int j=0;j<H;j++){ for(int i=0;i<W;i++){
    int x=x0+(int)(i*sx); int y=y0+(int)(j*sy); if(x>=w)x=w-1; if(y>=h)y=h-1;
    const uint8_t* p = rgb+(y*w+x)*3; uint8_t g=(uint8_t)((p[0]*77+p[1]*150+p[2]*29)>>8);
    out[j*W+i]=g; if(g<gmin)gmin=g; if(g>gmax)gmax=g;
  }}
  int range=gmax-gmin; if(range<1)range=1;
  for(int k=0;k<W*H;k++){ int v=((int)out[k]-gmin)*255/range; if(v<0)v=0; if(v>255)v=255; out[k]=(uint8_t)v; }
}

// chụp 3 frame -> đa số bit
bool captureDHash(uint64_t& outHash){
  uint64_t arr[3]; int got=0;
  for(int t=0;t<3;t++){
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(30); continue; }
    int w=fb->width,h=fb->height;
    std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
    bool ok = rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get());
    esp_camera_fb_return(fb);
    if(!ok){ delay(20); continue; }
    uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(), w,h, 9,8, gray, CROP_PERCENT);
    arr[got++]=dHash64(gray); delay(60);
  }
  if(got==0) return false;
  if(got==1){ outHash=arr[0]; return true; }
  if(got==2){ outHash=(hamming64(arr[0],arr[1])<=32?arr[0]:arr[1]); return true; }
  uint64_t res=0; for(int i=0;i<64;i++){ int ones=((arr[0]>>i)&1)+((arr[1]>>i)&1)+((arr[2]>>i)&1); if(ones>=2) res|=(1ULL<<i); } outHash=res; return true;
}

// ====== Lưu 6 ảnh gần nhất (SPIFFS) ======
int latestIndex=0;
String latestPath(int i){ return String("/latest/shot")+i+".jpg"; }
bool saveLatestJpeg(const uint8_t* buf,size_t len){
  SPIFFS.mkdir("/latest");
  String p=latestPath(latestIndex);
  File f=SPIFFS.open(p,FILE_WRITE); if(!f) return false;
  size_t w=f.write(buf,len); f.close();
  latestIndex=(latestIndex+1)%6;
  return w==len;
}

// ====== DB (SPIFFS) ======
String sanitizeName(const String& in){ String s; for(char c: in){ if(isalnum((unsigned char)c)||c=='-'||c=='_') s+=c; } if(s=="") s="user"; return s; }
String faceFile(const String& name){ return String("/faces/")+sanitizeName(name)+".txt"; }
bool appendHash(const String& name,uint64_t h){
  String p=faceFile(name);
  File f=SPIFFS.open(p,FILE_APPEND);
  if(!f){ SPIFFS.mkdir("/faces"); f=SPIFFS.open(p,FILE_WRITE); if(!f) return false; }
  String line=toHex64(h)+"\n";
  size_t n=f.print(line); f.close(); return n==line.length();
}
String listDB(){
  String out; File root=SPIFFS.open("/faces"); if(!root) return "(empty)";
  File file=root.openNextFile();
  while(file){
    out+=file.name(); out+="  ";
    int c=0; while(file.available()){ if(file.read()=='\n') c++; }
    out+=String(c)+" samples\n";
    file=root.openNextFile();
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
    String fn=file.name(); int p=fn.lastIndexOf('/'),q=fn.lastIndexOf('.');
    String name=(p>=0&&q>p)?fn.substring(p+1,q):"user";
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

// ====== Flash control (5s hold + blink 5 lần) ======
uint32_t flashHoldUntil = 0;
int blinkRemaining = 0; bool blinkState=false; uint32_t nextBlinkAt=0;

void flashHold5s(){ flashHoldUntil = millis()+5000UL; }
void scheduleBlink5(){ blinkRemaining = 10; nextBlinkAt = millis(); } // 10 toggles ~ 5 nháy
void serviceFlash(){
  uint32_t now=millis();
  if(flashHoldUntil){
    if(now < flashHoldUntil) digitalWrite(LED_FLASH_PIN,HIGH);
    else { digitalWrite(LED_FLASH_PIN,LOW); flashHoldUntil=0; }
  }
  if(blinkRemaining>0 && now>=nextBlinkAt){
    blinkState=!blinkState; digitalWrite(LED_FLASH_PIN, blinkState?HIGH:LOW);
    blinkRemaining--; nextBlinkAt=now+150;
  }
}

// ====== SMTP: gửi ảnh từ SPIFFS làm attachment ======
bool sendAlertEmailFromFile(const char* path){
  if (!SPIFFS.exists(path)) return false;

  // --- SMTP session (Gmail STARTTLS 587) ---
  Session_Config cfg;
  cfg.server.host_name = "smtp.gmail.com";
  cfg.server.port      = 587;
  cfg.login.email      = GMAIL_EMAIL;
  cfg.login.password   = GMAIL_APP_PASS;
  cfg.secure.startTLS  = true;           // chú ý: secure.startTLS
  cfg.time.ntp_server  = F("pool.ntp.org");
  cfg.time.gmt_offset  = 7 * 3600;

  // --- Message ---
  SMTP_Message msg;
  msg.sender.name  = FROM_NAME;
  msg.sender.email = GMAIL_EMAIL;
  msg.subject      = "ESP32-CAM Alert: Unknown face";
  msg.addRecipient("Owner", ALERT_TO);
  msg.html.content = "<p>Unknown face detected. See attached snapshot.</p>";

  // --- Attachment: lấy thẳng từ SPIFFS ---
  SMTP_Attachment att;
  att.descr.filename   = "intruder.jpg";
  att.descr.mime       = "image/jpeg";
  att.file.path        = path;                                 // <-- SỬA: dùng path, không phải name
  att.file.storage_type= esp_mail_file_storage_type_flash;     // SPIFFS/LittleFS
  // Không cần set transfer_encoding, thư viện tự encode.

  msg.addAttachment(att);

  smtp.debug(0);
  if (!smtp.connect(&cfg)) return false;
  bool ok = MailClient.sendMail(&smtp, &msg);
  smtp.closeSession();
  return ok;
}


// ====== Recognition state / email queue ======
volatile bool recognitionActive = false;
volatile int  recognitionThreshold = 20;
String recLastStatus = "Idle";
uint32_t lastEmailAt = 0;
volatile bool pendingEmail = false;

// ====== HTTP Handlers ======
void handleIndex(){ server.setContentLength(strlen_P(INDEX_HTML)); server.send(200,"text/html"); WiFiClient c=server.client(); c.write_P(INDEX_HTML, strlen_P(INDEX_HTML)); }
void handleFlash(){ bool on=server.hasArg("on") && server.arg("on")=="1"; digitalWrite(LED_FLASH_PIN,on?HIGH:LOW); server.send(200,"text/plain", on?"Flash ON":"Flash OFF"); }

void handleCapture(){
  camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ server.send(503,"text/plain","Camera capture failed"); return; }
  saveLatestJpeg(fb->buf, fb->len);
  server.sendHeader("Cache-Control","no-store");
  server.setContentLength(fb->len); server.send(200,"image/jpeg"); WiFiClient c=server.client(); c.write((const char*)fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

String latestPath(int i);
void handleLatestJpg(){ int i=server.hasArg("i")?constrain(server.arg("i").toInt(),0,5):0; String p=latestPath(i); if(!SPIFFS.exists(p)){ server.send(404,"text/plain","no image"); return; } File f=SPIFFS.open(p,FILE_READ); server.sendHeader("Cache-Control","no-store"); server.setContentLength(f.size()); server.send(200,"image/jpeg"); WiFiClient c=server.client(); uint8_t buf[1024]; size_t n; while((n=f.read(buf,sizeof(buf)))>0){ c.write(buf,n);} f.close(); }

// Stream bình thường
void handleStream(){
  WiFiClient client = server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store, must-revalidate");
  client.println("Connection: close");
  client.println();

  uint32_t lastTs=millis();
  while(client.connected()){
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(10); yield(); continue; }
    client.print("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "); client.print(fb->len); client.print("\r\n\r\n");
    client.write(fb->buf, fb->len); client.print("\r\n");
    saveLatestJpeg(fb->buf, fb->len);
    esp_camera_fb_return(fb);
    uint32_t now=millis(); if(now-lastTs<66) delay(66-(now-lastTs)); lastTs=now; yield(); if(!client.connected()) break;
    serviceFlash();
  }
}

// Stream + nhận diện
void handleRecStream(){
  int th = server.hasArg("th") ? server.arg("th").toInt() : 20;
  th = constrain(th,4,32);
  recognitionThreshold = th;
  recognitionActive = true;
  recLastStatus = "Recognizing...";

  auto db = loadAll();
  if(db.empty()){ recLastStatus="DB empty. Enroll first."; }

  WiFiClient client = server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store, must-revalidate");
  client.println("Connection: close");
  client.println();

  uint32_t lastTs=millis();
  uint32_t lastProc=0;

  while(client.connected()){
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(10); yield(); continue; }

    // Stream hình
    client.print("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "); client.print(fb->len); client.print("\r\n\r\n");
    client.write(fb->buf, fb->len); client.print("\r\n");
    saveLatestJpeg(fb->buf, fb->len);

    // Xử lý nhận diện ~ mỗi 400ms
    uint32_t now=millis();
    if(now - lastProc >= 400 && recognitionActive && !db.empty()){
      lastProc = now;

      int w=fb->width,h=fb->height;
      std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
      bool ok = rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get());
      if(ok){
        uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(), w,h, 9,8, gray, CROP_PERCENT);
        uint64_t hv = dHash64(gray);

        String bestName=""; int bestDist=9999;
        for(auto& it: db){ int d=hamming64(hv,it.h); if(d<bestDist){ bestDist=d; bestName=it.name; } }

        recLastStatus = "hash="+toHex64(hv)+"  best="+bestName+"  dist="+String(bestDist);
        if(bestDist <= recognitionThreshold){
          recLastStatus += "  => MATCH ✅";
          flashHold5s();  // bật đèn 5s
        }else{
          recLastStatus += "  => UNKNOWN ❌";
          // nháy + gửi mail (cooldown 30s)
          if(millis()-lastEmailAt > ALERT_COOLDOWN_MS){
            scheduleBlink5();
            SPIFFS.mkdir("/alert");
            File af = SPIFFS.open("/alert/shot.jpg", FILE_WRITE);
            if(af){ af.write(fb->buf, fb->len); af.close(); pendingEmail = true; lastEmailAt = millis(); }
          }
        }
      }
    }

    esp_camera_fb_return(fb);

    uint32_t dt=millis()-lastTs; if(dt<66) delay(66-dt); lastTs=millis();
    yield();
    if(!client.connected()) break;
    serviceFlash();
  }

  recognitionActive = false;
  recLastStatus = "Stopped";
}

void handleRecStop(){ recognitionActive=false; recLastStatus="Stopped"; server.send(200,"text/plain","OK"); }
void handleRecStatus(){ server.send(200,"text/plain",recLastStatus); }

// Enroll
void handleEnroll(){
  String name = server.hasArg("name")?server.arg("name"):"user"; name=sanitizeName(name);
  int n = server.hasArg("n")?server.arg("n").toInt():6; n=constrain(n,3,20);

  String log; log.reserve(512);
  log += "Enroll: "+name+" ("+String(n)+" samples)\n"; SPIFFS.mkdir("/latest");

  for(int i=1;i<=n;i++){
    camera_fb_t* fb=esp_camera_fb_get();
    if(!fb){ log+=String("  [")+i+"] capture FAIL\n"; server.send(500,"text/plain",log); return; }
    saveLatestJpeg(fb->buf, fb->len);

    int w=fb->width,h=fb->height;
    std::unique_ptr<uint8_t[]> rgb(new (std::nothrow) uint8_t[w*h*3]);
    bool ok = rgb && fmt2rgb888(fb->buf, fb->len, fb->format, rgb.get());
    if(!ok){ esp_camera_fb_return(fb); log+=String("  [")+i+"] rgb FAIL\n"; continue; }

    uint8_t gray[9*8]; downsampleGrayCenter(rgb.get(), w,h, 9,8, gray, CROP_PERCENT);
    uint64_t hv = dHash64(gray);
    bool saved = appendHash(name, hv);
    log+=String("  [")+i+"] hash="+toHex64(hv)+(saved?"  (saved)\n":"  (save FAIL)\n");

    esp_camera_fb_return(fb);
    delay(400);
  }
  log += "Done. Thumbnails (6 ảnh gần nhất) hiển thị ở trên.";
  server.send(200,"text/plain",log);
}

// Recognize 1 lần (để test riêng)
void handleRecognizeOnce(){
  int th = server.hasArg("th")?server.arg("th").toInt():20; th=constrain(th,4,32);
  uint64_t h; if(!captureDHash(h)){ server.send(500,"text/plain","Capture failed"); return; }
  auto db = loadAll(); if(db.empty()){ server.send(200,"text/plain","DB empty. Enroll first."); return; }
  String bestName=""; int bestDist=9999; for(auto& it: db){ int d=hamming64(h,it.h); if(d<bestDist){ bestDist=d; bestName=it.name; } }
  String out="hash="+toHex64(h)+"\n"+"best="+bestName+"  dist="+String(bestDist)+"\n"+(bestDist<=th?"=> MATCH ✅\n":"=> UNKNOWN ❌\n");
  server.send(200,"text/plain",out);
}

// DB
void handleListDb(){ server.send(200,"text/plain",listDB()); }
void handleRemoveName(){ String n=server.hasArg("name")?sanitizeName(server.arg("name")):""; if(n==""){ server.send(400,"text/plain","name required"); return; } bool ok=removeNameAll(n); server.send(200,"text/plain",ok?"Removed":"Not found"); }
void handleClearDb(){ bool ok=clearAll(); server.send(200,"text/plain",ok?"Cleared":"Error"); }

void handleNotFound(){ server.send(404,"text/plain","Not found: "+server.uri()); }

// ====== setup / loop ======
void setup(){
  Serial.begin(115200); delay(300);
  pinMode(LED_FLASH_PIN, OUTPUT); digitalWrite(LED_FLASH_PIN, LOW);

  SPIFFS.begin(true);
  initWiFi();
  if(!initCamera()){ Serial.println("Camera init failed. Halt."); while(true) delay(1000); }

  server.on("/",            HTTP_GET, handleIndex);
  server.on("/stream",      HTTP_GET, handleStream);
  server.on("/recstream",   HTTP_GET, handleRecStream);
  server.on("/rec_stop",    HTTP_GET, handleRecStop);
  server.on("/rec_status",  HTTP_GET, handleRecStatus);
  server.on("/capture",     HTTP_GET, handleCapture);
  server.on("/latest.jpg",  HTTP_GET, handleLatestJpg);
  server.on("/flash",       HTTP_GET, handleFlash);
  server.on("/enroll",      HTTP_POST, handleEnroll);
  server.on("/recognize",   HTTP_GET, handleRecognizeOnce);
  server.on("/db",          HTTP_GET, handleListDb);
  server.on("/db/remove",   HTTP_POST, handleRemoveName);
  server.on("/db/clear",    HTTP_POST, handleClearDb);
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.println("Open:");
  Serial.print("  http://"); Serial.println(WiFi.localIP());
  Serial.println("UI: Stream / Enroll / Start Recognition / DB.");
}

void loop(){
  server.handleClient();
  serviceFlash();

  // gửi email nếu có pending (ảnh lưu ở /alert/shot.jpg)
  if(pendingEmail){
    bool ok = sendAlertEmailFromFile("/alert/shot.jpg");
    Serial.println(ok ? "[SMTP] Mail sent" : "[SMTP] Mail failed");
    pendingEmail = false;
  }
}
