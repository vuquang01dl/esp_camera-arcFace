/*
  ESP32-CAM — Stream + JPG + Servo + Button GPIO14 (one-shot nhận diện)
  Wi-Fi: SSID "Vu Kien" (open)
  IP tĩnh: 192.168.1.12
  Servo: GPIO12 (MCPWM)
  LED/Flash: GPIO4
  Stream:   /stream (MJPEG)
  Snapshot: /jpg    (JPEG 1 khung)
  Door:     /open?token=changeme (mở 5s, non-block)
            /close?token=changeme
  Status:   /status
  Test:     / , /test

  Nút GPIO14 -> GND (INPUT_PULLUP):
    - Mỗi lần NHẤN (cạnh xuống) -> GỌI NHẬN DIỆN 1 LẦN (3s) trên server
    - Kết quả:
        ✓ ĐÚNG:  nháy 2 lần + server mở cửa 5s -> XONG (về IDLE)
        ✗ SAI:   nháy 5 lần + server gửi email  -> XONG (về IDLE)
*/

#include "esp_camera.h"
#include <WiFi.h>
#include <WebServer.h>
#include <driver/mcpwm.h>
#include <HTTPClient.h>
#include <soc/soc.h>
#include <soc/rtc_cntl_reg.h>

// ===== WiFi & Server =====
const char* WIFI_SSID = "Vu Kien"; // open
IPAddress local_IP(192,168,1,12), gateway(192,168,1,1), subnet(255,255,255,0), dns1(192,168,1,1);
const char* SHARED_TOKEN = "changeme";

// Địa chỉ máy chủ Flask (PC): CHỈNH đúng IP nếu khác
const char* SERVER_BASE = "http://192.168.1.25:8080";

// ===== Pins (AI Thinker) =====
#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27
#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22

#define SERVO_GPIO 12
#define FLASH_GPIO 4
#define BUTTON_GPIO 14

WebServer server(80);

// ===== Stream constants =====
#define PART_BOUNDARY "frame"
static const char* STREAM_CT = "multipart/x-mixed-replace; boundary=" PART_BOUNDARY;
static const char* BOUNDARY  = "\r\n--" PART_BOUNDARY "\r\n";
static const char* PART_HDR  = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

// ===== Door timing =====
volatile bool autoClose=false; volatile uint32_t closeDeadline=0;
const uint32_t HOLD_MS=5000;

// ===== Button one-shot state (đổi tên tránh xung đột với SDK) =====
enum RecogState { R_IDLE=0, R_BUSY=1, R_COOLDOWN=2 };
RecogState rstate = R_IDLE;
uint32_t cooldownUntil = 0;
const uint32_t cooldownMs = 600;   // nghỉ tối thiểu sau mỗi lượt

// Debounce
bool btnPrev = true;           // pull-up: nhả HIGH
uint32_t btnChangeAt = 0;
const uint32_t debounceMs = 40;

// ===== Fwd decl =====
void blink(uint8_t times, uint16_t onMs=90, uint16_t offMs=90);
void callRecognizeOnce();
void callSendAlertEmail(const char* reason);

// ===== Servo (MCPWM) =====
#include <driver/mcpwm.h>
void servo_setup(){
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0A, SERVO_GPIO);
  mcpwm_config_t c; c.frequency=50; c.cmpr_a=0; c.cmpr_b=0; c.counter_mode=MCPWM_UP_COUNTER; c.duty_mode=MCPWM_DUTY_MODE_0;
  mcpwm_init(MCPWM_UNIT_0, MCPWM_TIMER_0, &c);
}
void servo_write_deg(float d){
  if(d<0) d=0; if(d>180) d=180;
  float us=500.0f + d/180.0f*2000.0f; float duty=(us/20000.0f)*100.0f;
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, MCPWM_DUTY_MODE_0);
}

bool check_token(){ return server.hasArg("token") && server.arg("token")==SHARED_TOKEN; }

void tickDoor(){
  if(autoClose && (int32_t)(millis()-closeDeadline)>=0){
    servo_write_deg(0); autoClose=false; digitalWrite(FLASH_GPIO,LOW);
  }
}

void blink(uint8_t times, uint16_t onMs, uint16_t offMs){
  for(uint8_t i=0;i<times;i++){
    digitalWrite(FLASH_GPIO, HIGH); delay(onMs);
    digitalWrite(FLASH_GPIO, LOW ); delay(offMs);
  }
}

// ===== STREAM HANDLERS =====
void handle_stream(){
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, STREAM_CT, "");
  WiFiClient client = server.client();
  camera_fb_t* fb=nullptr; char hdr[64];
  while(client.connected()){
    tickDoor();
    fb=esp_camera_fb_get(); if(!fb){ delay(1); continue; }
    client.print(BOUNDARY);
    snprintf(hdr,sizeof(hdr),PART_HDR,fb->len);
    client.print(hdr);
    client.write(fb->buf, fb->len);
    client.print("\r\n");
    esp_camera_fb_return(fb);
    delay(1);
  }
}
void handle_jpg(){
  camera_fb_t* fb = esp_camera_fb_get();
  if(!fb){ server.send(503,"text/plain","no-frame"); return; }
  server.setContentLength(fb->len);
  server.send(200,"image/jpeg","");
  server.client().write(fb->buf, fb->len);
  esp_camera_fb_return(fb);
}

// ===== Door API =====
void handle_open(){
  if(!check_token()){ server.send(401,"application/json","{\"ok\":false}"); return; }
  digitalWrite(FLASH_GPIO,HIGH); servo_write_deg(90);
  autoClose=true; closeDeadline=millis()+HOLD_MS;
  server.send(200,"application/json","{\"ok\":true}");
}
void handle_close(){
  if(!check_token()){ server.send(401,"application/json","{\"ok\":false}"); return; }
  autoClose=false; servo_write_deg(0); digitalWrite(FLASH_GPIO,LOW);
  server.send(200,"application/json","{\"ok\":true}");
}
void handle_status(){
  String s=String("{\"ok\":true,\"ip\":\"")+WiFi.localIP().toString()+"\",\"state\":\""+
    (rstate==R_IDLE?"IDLE":(rstate==R_BUSY?"BUSY":"COOLDOWN"))+"\"}";
  server.send(200,"application/json",s);
}

const char* TEST_HTML="<!doctype html><html><head><meta charset='utf-8'><title>ESP32-CAM</title>"
"<style>body{margin:0;background:#000;display:flex;gap:12px;align-items:center;justify-content:center;height:100vh}"
"img{max-height:90vh;border:1px solid #333;border-radius:8px}</style></head>"
"<body><img src='/stream'><img src='/jpg'></body></html>";
void handle_index(){ server.send(200,"text/html",TEST_HTML); }
void handle_test(){  handle_index(); }

void start_server(){
  server.on("/",HTTP_GET,handle_index);
  server.on("/test",HTTP_GET,handle_test);
  server.on("/stream",HTTP_GET,handle_stream);
  server.on("/jpg",HTTP_GET,handle_jpg);
  server.on("/open",HTTP_GET,handle_open);
  server.on("/close",HTTP_GET,handle_close);
  server.on("/status",HTTP_GET,handle_status);
  server.begin();
}

// ===== ESP → Server APIs =====
void callSendAlertEmail(const char* reason){
  if(WiFi.status()!=WL_CONNECTED) return;
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/alert_email";
  if(http.begin(url)){
    http.addHeader("Content-Type","application/json");
    String payload = String("{\"token\":\"")+SHARED_TOKEN+"\",\"reason\":\""+reason+"\"}";
    http.POST(payload);
    http.end();
  }
}

void callRecognizeOnce(){
  if(WiFi.status()!=WL_CONNECTED) return;
  HTTPClient http;
  String url = String(SERVER_BASE) + "/api/recognize_from_esp?token=" + SHARED_TOKEN;
  if(http.begin(url)){
    int code = http.GET();
    if(code==200){
      String body = http.getString();
      bool ok = body.indexOf("\"ok\":true")>=0;
      if(ok){
        // ĐÚNG: nháy 2 lần, server sẽ gọi /open
        blink(2,90,90);
      }else{
        // SAI: nháy 5 lần + gửi email
        blink(5,90,90);
        callSendAlertEmail("face_mismatch");
      }
    }
    http.end();
  }
}

void setup(){
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);
  pinMode(FLASH_GPIO,OUTPUT); digitalWrite(FLASH_GPIO,LOW);
  pinMode(BUTTON_GPIO, INPUT_PULLUP);

  Serial.begin(115200);

  camera_config_t c;
  c.ledc_channel=LEDC_CHANNEL_0; c.ledc_timer=LEDC_TIMER_0;
  c.pin_d0=Y2_GPIO_NUM; c.pin_d1=Y3_GPIO_NUM; c.pin_d2=Y4_GPIO_NUM; c.pin_d3=Y5_GPIO_NUM;
  c.pin_d4=Y6_GPIO_NUM; c.pin_d5=Y7_GPIO_NUM; c.pin_d6=Y8_GPIO_NUM; c.pin_d7=Y9_GPIO_NUM;
  c.pin_xclk=XCLK_GPIO_NUM; c.pin_pclk=PCLK_GPIO_NUM; c.pin_vsync=VSYNC_GPIO_NUM; c.pin_href=HREF_GPIO_NUM;
  c.pin_sscb_sda=SIOD_GPIO_NUM; c.pin_sscb_scl=SIOC_GPIO_NUM; c.pin_pwdn=PWDN_GPIO_NUM; c.pin_reset=RESET_GPIO_NUM;
  c.xclk_freq_hz=20000000; c.pixel_format=PIXFORMAT_JPEG; c.frame_size=FRAMESIZE_VGA; c.jpeg_quality=12; c.fb_count=2;
#ifdef CAMERA_GRAB_LATEST
  c.grab_mode=CAMERA_GRAB_LATEST;
#endif
  if(esp_camera_init(&c)!=ESP_OK){ Serial.println("Camera init failed"); delay(3000); ESP.restart(); }

  WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  WiFi.config(local_IP,gateway,subnet,dns1);
  WiFi.begin(WIFI_SSID);
  Serial.printf("Connecting to %s", WIFI_SSID);
  while(WiFi.status()!=WL_CONNECTED){ delay(300); Serial.print("."); }
  Serial.printf("\nWiFi OK: %s\n", WiFi.localIP().toString().c_str());

  servo_setup(); servo_write_deg(0);
  start_server();
  Serial.println("HTTP started. /stream /jpg");
}

void loop(){
  server.handleClient();
  tickDoor();

  // Debounce & phát hiện cạnh xuống → ONE-SHOT
  bool btn = digitalRead(BUTTON_GPIO); // HIGH=nhả, LOW=nhấn
  if(btn != btnPrev){
    btnChangeAt = millis();
    btnPrev = btn;
  }
  if((millis()-btnChangeAt) > debounceMs){
    static bool lastStable = true;
    if(btn != lastStable){
      if(btn == LOW){
        uint32_t now = millis();
        if(rstate == R_IDLE && (int32_t)(now - cooldownUntil) >= 0){
          rstate = R_BUSY;
          Serial.println("[Button] One-shot recognize...");
          callRecognizeOnce();
          cooldownUntil = millis() + cooldownMs;
          rstate = R_COOLDOWN;
        }else{
          Serial.println("[Button] Ignored (busy/cooldown)");
        }
      }
      lastStable = btn;
    }
  }

  // Thoát COOLDOWN về IDLE
  if(rstate == R_COOLDOWN && (int32_t)(millis() - cooldownUntil) >= 0){
    rstate = R_IDLE;
  }
}
