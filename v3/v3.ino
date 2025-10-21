/*
  ESP32-CAM — SERVO ƯU TIÊN (MCPWM) + UI + (tùy chọn) Camera Stream
  - Servo dùng MCPWM (không đụng LEDC/SD), mặc định GPIO12
  - KHÔNG khởi tạo SD/SD_MMC => không giữ các chân 2/12/13/14/15
  - Camera (nếu dùng) ép LEDC TIMER_2/CHANNEL_2 để tách rời
  - Web:
      /           UI
      /open       Servo -> 90° (mượt)
      /close      Servo -> 0°  (mượt)
      /status     Trả về góc/target/pin
      /stream     MJPEG (bật/tắt bằng nút)
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include "esp_camera.h"
#include "img_converters.h"

// ===== Wi-Fi =====
const char* WIFI_SSID = "Vu Kien";
const char* WIFI_PASS = "";

// ===== Flash LED (tùy chọn) =====
#define LED_FLASH_PIN 4

// ======= SERVO (MCPWM) =======
#include "driver/mcpwm.h"
#include "soc/mcpwm_reg.h"
#include "soc/mcpwm_struct.h"

// CHÂN SERVO ƯU TIÊN (đổi nếu cần: 12, 14, 13, 15 đều ra được MCPWM)
#define SERVO_GPIO       12     // <-- Bạn đang dùng 12
#define SERVO_FREQ_HZ    50
#define SERVO_MIN_US     500
#define SERVO_MAX_US    2400
#define SERVO_OPEN_DEG    90
#define SERVO_CLOSE_DEG    0
#define STEP_DEG            2
#define STEP_MS            15

static int   g_angle  = SERVO_CLOSE_DEG;
static int   g_target = SERVO_CLOSE_DEG;
static bool  g_ready  = false;
static uint32_t nextStepAt = 0;

// map độ -> độ rộng xung (us)
static inline uint32_t deg2us(int deg){
  deg = constrain(deg, 0, 180);
  return SERVO_MIN_US + (uint32_t)((SERVO_MAX_US - SERVO_MIN_US) * (deg / 180.0f));
}
static void servoWriteMicroseconds(uint32_t us){
  // duty (0..100) = (us / T) * 100, với T= 1e6 / F
  float period_us = 1000000.0f / SERVO_FREQ_HZ; // 20,000us
  float duty = (us / period_us) * 100.0f;
  if (duty < 2.0f) duty = 2.0f;       // chặn an toàn
  if (duty > 12.5f) duty = 12.5f;
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, MCPWM_DUTY_MODE_0);
}
static void servoGoto(int deg){
  g_target = constrain(deg, 0, 180);
  nextStepAt = 0;
}
static void serviceServo(){
  if(!g_ready) return;
  uint32_t now = millis();
  if(g_angle == g_target || now < nextStepAt) return;
  nextStepAt = now + STEP_MS;
  int d = g_target - g_angle;
  if(abs(d) <= STEP_DEG) g_angle = g_target;
  else g_angle += (d>0 ? STEP_DEG : -STEP_DEG);
  servoWriteMicroseconds(deg2us(g_angle));
}
static bool servoInitMCPWM(int pin){
  // Giải phóng mọi cấu hình trước đó
  pinMode(pin, OUTPUT);
  // cấu hình MCPWM unit0 timer0 operator A -> pin mong muốn
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0A, pin);
  mcpwm_config_t cfg;
  cfg.frequency = SERVO_FREQ_HZ;         // 50Hz
  cfg.cmpr_a = 0;                        // duty initial
  cfg.cmpr_b = 0;
  cfg.counter_mode = MCPWM_UP_COUNTER;
  cfg.duty_mode = MCPWM_DUTY_MODE_0;
  esp_err_t e1 = mcpwm_init(MCPWM_UNIT_0, MCPWM_TIMER_0, &cfg);
  if (e1 != ESP_OK) return false;
  g_ready = true;
  g_angle = g_target = SERVO_CLOSE_DEG;
  servoWriteMicroseconds(deg2us(g_angle));
  return true;
}

// ====== Camera (AI Thinker) ======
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
  c.ledc_channel = LEDC_CHANNEL_2;  // tách khỏi mọi thứ khác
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

  esp_err_t e = esp_camera_init(&c);
  if(e!=ESP_OK){ Serial.printf("[CAM] FAIL 0x%x\n", e); return false; }
  Serial.println("[CAM] OK (LEDC TIMER_2/CH2)");
  return true;
}

// ====== WiFi ======
void wifiInit(){
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("[WiFi] Connecting to \"%s\"...\n", WIFI_SSID);
  uint32_t t0=millis();
  while(WiFi.status()!=WL_CONNECTED && millis()-t0<20000){ delay(300); Serial.print("."); }
  Serial.println();
  if(WiFi.status()==WL_CONNECTED){
    Serial.print("[WiFi] IP: http://"); Serial.println(WiFi.localIP());
  }else{
    Serial.println("[WiFi] FAIL");
  }
}

// ====== Web ======
WebServer server(80);

const char HTML[] PROGMEM = R"HTML(
<!doctype html><html><head><meta charset="utf-8"><meta name=viewport content="width=device-width,initial-scale=1">
<title>ESP32-CAM + SERVO (MCPWM)</title>
<style>
body{font-family:system-ui;margin:0;background:#0b1220;color:#e5e7eb}
.wrap{max-width:960px;margin:auto;padding:14px}
.card{background:#111827;border:1px solid #1f2937;border-radius:14px;padding:12px;margin:10px 0}
.btn{padding:8px 12px;border-radius:10px;border:1px solid #334155;background:#1f2937;color:#e5e7eb;cursor:pointer}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}
img.v{width:100%;max-height:60vh;object-fit:contain;border:1px solid #273248;border-radius:10px;background:#0b1220}
</style></head><body><div class=wrap>
<div class=card>
  <div class=row>
    <button class=btn onclick="fetch('/open')">Mở (90°)</button>
    <button class=btn onclick="fetch('/close')">Đóng (0°)</button>
    <button class=btn onclick="fetch('/status').then(r=>r.text()).then(alert)">Trạng thái</button>
  </div>
</div>
<div class=card>
  <div class=row>
    <button class=btn onclick="document.getElementById('v').src='/stream?ts='+Date.now()">Bắt đầu phát trực tuyến</button>
    <button class=btn onclick="document.getElementById('v').src=''">Dừng lại</button>
  </div>
  <img id=v class=v>
</div>
</div></body></html>
)HTML";

void hIndex(){ server.setContentLength(strlen_P(HTML)); server.send(200,"text/html"); WiFiClient c=server.client(); c.write_P(HTML, strlen_P(HTML)); }
void hOpen(){ servoGoto(SERVO_OPEN_DEG); server.send(200,"text/plain","OPEN"); }
void hClose(){ servoGoto(SERVO_CLOSE_DEG); server.send(200,"text/plain","CLOSE"); }
void hStatus(){
  String s = String("ready=")+(g_ready?"1":"0")+
             ", angle="+g_angle+", target="+g_target+
             ", pin="+SERVO_GPIO;
  server.send(200,"text/plain", s);
}
void hStream(){
  WiFiClient client = server.client();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: multipart/x-mixed-replace; boundary=frame");
  client.println("Cache-Control: no-cache, no-store");
  client.println();
  uint32_t last=millis();
  while(client.connected()){
    camera_fb_t* fb=esp_camera_fb_get(); if(!fb){ delay(10); yield(); continue; }
    client.print("--frame\r\nContent-Type: image/jpeg\r\nContent-Length: "); client.print(fb->len); client.print("\r\n\r\n");
    client.write(fb->buf, fb->len); client.print("\r\n");
    esp_camera_fb_return(fb);
    uint32_t dt=millis()-last; if(dt<66) delay(66-dt); last=millis();
    serviceServo(); yield();
  }
}

// ====== Setup / Loop ======
void setup(){
  Serial.begin(115200); delay(200);
  pinMode(LED_FLASH_PIN, OUTPUT); digitalWrite(LED_FLASH_PIN, LOW);

  // ƯU TIÊN SERVO: khởi tạo MCPWM trước, KHÔNG đụng LEDC/SD
  if(servoInitMCPWM(SERVO_GPIO)){
    Serial.printf("[SERVO] MCPWM OK on GPIO%d\n", SERVO_GPIO);
  }else{
    Serial.printf("[SERVO] MCPWM FAIL on GPIO%d\n", SERVO_GPIO);
  }

  wifiInit();
  camInit();   // tùy chọn: nếu không cần stream, có thể comment dòng này

  server.on("/", HTTP_GET, hIndex);
  server.on("/open", HTTP_GET, hOpen);
  server.on("/close", HTTP_GET, hClose);
  server.on("/status", HTTP_GET, hStatus);
  server.on("/stream", HTTP_GET, hStream);
  server.begin();

  Serial.print("Open: http://"); Serial.println(WiFi.localIP());
}
void loop(){
  server.handleClient();
  serviceServo();
}
