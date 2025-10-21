/*
  ESP32-CAM Quick Test (AI Thinker) — FIXED STREAM
  - WiFi SSID: "Vu Kien" (open)
  - Routes:
      /         : trang HTML đơn giản
      /stream   : MJPEG stream (multipart/x-mixed-replace)
      /capture  : 1 ảnh JPEG
      /flash?on=1|0 : bật/tắt flash GPIO4
*/

#include <Arduino.h>
#include <WiFi.h>
#include "esp_camera.h"
#include <WebServer.h>

// ===== Wi-Fi =====
const char* WIFI_SSID = "Vu Kien";   // <-- SSID của bạn có khoảng trắng
const char* WIFI_PASS = "";          // open

// ==== AI Thinker ESP32-CAM pin map ====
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

// Flash LED (AI Thinker): GPIO4
#define LED_FLASH_PIN      4

WebServer server(80);

// ----------- HTML đơn giản -----------
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><title>ESP32-CAM Test</title>
<style>
body{font-family:system-ui,Arial;margin:20px}
.btn{padding:8px 12px;border:1px solid #999;border-radius:8px;background:#f5f5f5;cursor:pointer;margin-right:8px}
img{max-width:100%;border:1px solid #ccc;border-radius:8px}
</style></head><body>
<h2>ESP32-CAM Quick Test</h2>
<p>
  <button class="btn" onclick="startStream()">Start Stream</button>
  <button class="btn" onclick="capture()">Capture</button>
  <button class="btn" onclick="flash(1)">Flash ON</button>
  <button class="btn" onclick="flash(0)">Flash OFF</button>
</p>
<img id="view" src="" alt="video here">
<script>
function startStream(){ document.getElementById('view').src='/stream?ts='+Date.now(); }
async function capture(){ document.getElementById('view').src='/capture?ts='+Date.now(); }
async function flash(v){ await fetch('/flash?on='+v); }
</script>
</body></html>
)HTML";

// ----------- Helpers -----------
bool initWiFi(){
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WiFi] Connecting to \"%s\" ...\n", WIFI_SSID);
  unsigned long t0 = millis();
  while (WiFi.status()!=WL_CONNECTED && millis()-t0<20000){
    delay(300); Serial.print(".");
  }
  Serial.println();
  if (WiFi.status()==WL_CONNECTED){
    Serial.print("[WiFi] OK, IP = ");
    Serial.println(WiFi.localIP());
    return true;
  }
  Serial.println("[WiFi] FAIL");
  return false;
}

bool initCamera(){
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0       = Y2_GPIO_NUM;
  config.pin_d1       = Y3_GPIO_NUM;
  config.pin_d2       = Y4_GPIO_NUM;
  config.pin_d3       = Y5_GPIO_NUM;
  config.pin_d4       = Y6_GPIO_NUM;
  config.pin_d5       = Y7_GPIO_NUM;
  config.pin_d6       = Y8_GPIO_NUM;
  config.pin_d7       = Y9_GPIO_NUM;
  config.pin_xclk     = XCLK_GPIO_NUM;
  config.pin_pclk     = PCLK_GPIO_NUM;
  config.pin_vsync    = VSYNC_GPIO_NUM;
  config.pin_href     = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn     = PWDN_GPIO_NUM;
  config.pin_reset    = RESET_GPIO_NUM;

  config.xclk_freq_hz = 20000000;
  // Giảm frame để tránh FB-OVF. Khi ổn định hãy đổi lên FRAMESIZE_QVGA hoặc VGA.
  config.frame_size   = FRAMESIZE_QQVGA;   // 160x120
  config.pixel_format = PIXFORMAT_JPEG;
  config.jpeg_quality = 15;                // 0..63 (thấp = chất lượng cao). 15 cho nhẹ tải.
  config.fb_count     = 2;
  config.grab_mode    = CAMERA_GRAB_LATEST;

  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK){
    Serial.printf("[CAM] Init failed (0x%x)\n", err);
    return false;
  }
  Serial.println("[CAM] Init OK");

  // Có thể tinh chỉnh sensor (tùy cảm biến)
  sensor_t* s = esp_camera_sensor_get();
  if (s){
    s->set_framesize(s, FRAMESIZE_QQVGA);  // đồng bộ thêm
    s->set_brightness(s, 1);               // -2..2
    s->set_contrast(s, 0);
    // s->set_hmirror(s, 1);               // nếu hình bị lật
    // s->set_vflip(s, 1);
  }
  return true;
}

// ----------- HTTP Handlers -----------
void handleIndex(){
  server.setContentLength(strlen_P(INDEX_HTML));
  server.send(200, "text/html");
  WiFiClient c = server.client();
  c.write_P(INDEX_HTML, strlen_P(INDEX_HTML));
}

void handleFlash(){
  bool on = server.hasArg("on") && server.arg("on") == "1";
  digitalWrite(LED_FLASH_PIN, on ? HIGH : LOW);
  server.send(200, "text/plain", on ? "Flash ON" : "Flash OFF");
}

void handleCapture(){
  camera_fb_t * fb = esp_camera_fb_get();
  if(!fb){
    server.send(503, "text/plain", "Camera capture failed");
    return;
  }
  server.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
  server.setContentLength(fb->len);
  server.send(200, "image/jpeg");
  WiFiClient c = server.client();
  size_t sent = c.write((const char*)fb->buf, fb->len);
  (void)sent;
  esp_camera_fb_return(fb);
}

// Stream ổn định hơn: header thủ công + boundary + delay/yield hợp lý
void handleStream(){
  WiFiClient client = server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store, must-revalidate");
  client.println("Pragma: no-cache");
  client.println("Connection: close");
  client.println();

  uint32_t lastTs = millis();
  while (client.connected()){
    camera_fb_t * fb = esp_camera_fb_get();
    if (!fb) { delay(10); yield(); continue; }

    client.print("--frame\r\n");
    client.print("Content-Type: image/jpeg\r\n");
    client.print("Content-Length: ");
    client.print(fb->len);
    client.print("\r\n\r\n");
    client.write(fb->buf, fb->len);
    client.print("\r\n");
    esp_camera_fb_return(fb);

    // giới hạn FPS ~15
    uint32_t now = millis();
    uint32_t dt = now - lastTs;
    if (dt < 66) delay(66 - dt);
    lastTs = now;

    // tránh WDT
    yield();
    if (!client.connected()) break;
  }
}

void handleNotFound(){
  String msg = "Not found: " + server.uri();
  server.send(404, "text/plain", msg);
}

// ----------- Arduino entry -----------
void setup(){
  Serial.begin(115200);
  delay(300);

  pinMode(LED_FLASH_PIN, OUTPUT);
  digitalWrite(LED_FLASH_PIN, LOW); // tắt flash

  initWiFi();

  if (!initCamera()){
    Serial.println("Halt due to camera init error.");
    while(true) delay(1000);
  }

  server.on("/",        HTTP_GET, handleIndex);
  server.on("/capture", HTTP_GET, handleCapture);
  server.on("/stream",  HTTP_GET, handleStream);
  server.on("/flash",   HTTP_GET, handleFlash);
  server.onNotFound(handleNotFound);
  server.begin();

  Serial.println("Open browser:");
  Serial.print("  http://"); Serial.println(WiFi.localIP());
  Serial.println("First try: /capture (should download a JPEG). Then /stream.");
}

void loop(){
  server.handleClient();
}
