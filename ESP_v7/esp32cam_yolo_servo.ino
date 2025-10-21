
/*
  ESP32-CAM → stream video; PC (YOLO+ArcFace) does detection/recognition,
  then calls back to ESP to open the door via servo.
  - Board: AI Thinker ESP32-CAM
  - Servo: MCPWM on GPIO12 (do NOT use LEDC/SD to avoid conflicts)
  - Button: GPIO14 with internal pull-up (press = GND)
  - Stream:  http://ESP_IP/stream
  - Control: http://ESP_IP/open?token=XYZ  (PC calls this when match)
             http://ESP_IP/close?token=XYZ (optional)
             http://ESP_IP/status         (JSON)
  - ARM flow: When the physical button is pressed, ESP notifies the PC:
              http://PC_IP:5000/arm?value=1&token=XYZ
*/

#include "esp_camera.h"
#include <WiFi.h>
#include <WebServer.h>
#include <esp_timer.h>
#include <img_converters.h>
#include <soc/soc.h>           // disable brownout problems
#include <soc/rtc_cntl_reg.h>  // disable brownout problems
#include <driver/mcpwm.h>
#include <driver/ledc.h>
#include <HTTPClient.h>

// ====== USER CONFIG ======
const char* WIFI_SSID = "YOUR_WIFI_SSID";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

// The PC server to notify when the button is pressed (YOLO+ArcFace).
String PC_HOST   = "http://192.168.1.100:5000";  // <-- CHANGE to your PC's IP:port
String SHARED_TOKEN = "changeme";                // simple shared token

// ====== Pins (AI Thinker) ======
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

// Servo + Button
#define SERVO_GPIO        12   // MCPWM-capable
#define BUTTON_GPIO       14   // with internal pull-up, press = LOW
#define FLASH_GPIO         4   // on-board flash LED (optional blink)

WebServer server(80);

// Streamer taken from ESP32-CAM example
#define PART_BOUNDARY "123456789000000000000987654321"
static const char* _STREAM_CONTENT_TYPE = "multipart/x-mixed-replace;boundary=" PART_BOUNDARY;
static const char* _STREAM_BOUNDARY = "\r\n--" PART_BOUNDARY "\r\n";
static const char* _STREAM_PART = "Content-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n";

// State
volatile bool isDoorBusy = false;  // block stream handling while servo moves (optional)
volatile bool isArmed = false;     // ESP-side "armed" (set when button pressed)

// ====== Servo helpers (MCPWM) ======
void servo_setup() {
  mcpwm_gpio_init(MCPWM_UNIT_0, MCPWM0A, SERVO_GPIO);
  mcpwm_config_t cfg;
  cfg.frequency = 50; // 50Hz for servo
  cfg.cmpr_a = 0;
  cfg.cmpr_b = 0;
  cfg.counter_mode = MCPWM_UP_COUNTER;
  cfg.duty_mode = MCPWM_DUTY_MODE_0;
  mcpwm_init(MCPWM_UNIT_0, MCPWM_TIMER_0, &cfg);
}

// angle in degrees (0~180) → duty in microseconds (500~2500us typical)
void servo_write_deg(float deg) {
  if (deg < 0) deg = 0;
  if (deg > 180) deg = 180;
  // map 0..180 to 500..2500us (adjust for your servo if needed)
  float us = 500.0f + (deg / 180.0f) * 2000.0f;
  // convert to duty percent of 20,000us period (50Hz)
  float duty = (us / 20000.0f) * 100.0f;
  mcpwm_set_duty(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, duty);
  mcpwm_set_duty_type(MCPWM_UNIT_0, MCPWM_TIMER_0, MCPWM_OPR_A, MCPWM_DUTY_MODE_0);
}

void door_open_then_close(uint32_t hold_ms = 5000) {
  if (isDoorBusy) return;
  isDoorBusy = true;

  // stop stream impact is optional; we'll just move servo
  digitalWrite(FLASH_GPIO, HIGH);
  servo_write_deg(90);           // open ~90°
  delay(hold_ms);
  servo_write_deg(0);            // close
  delay(500);
  digitalWrite(FLASH_GPIO, LOW);

  isDoorBusy = false;
}

// ====== Camera stream handler ======
void handle_stream() {
  if (isDoorBusy) { // when servo moves, we can refuse to stream to avoid jitter
    server.send(503, "text/plain", "servo-busy");
    return;
  }

  camera_fb_t * fb = NULL;
  char part_buf[64];

  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, _STREAM_CONTENT_TYPE, "");

  while (server.client().connected()) {
    fb = esp_camera_fb_get();
    if (!fb) {
      break;
    }

    server.sendContent(_STREAM_BOUNDARY);
    snprintf(part_buf, 64, _STREAM_PART, fb->len);
    server.sendContent(part_buf);
    server.client().write(fb->buf, fb->len);
    esp_camera_fb_return(fb);

    // yield to keep WiFi happy
    delay(1);
  }
}

void handle_open() {
  if (server.hasArg("token") && server.arg("token") == SHARED_TOKEN) {
    door_open_then_close();
    server.send(200, "application/json", "{\"ok\":true}");
  } else {
    server.send(401, "application/json", "{\"ok\":false,\"err\":\"bad token\"}");
  }
}

void handle_close() {
  if (server.hasArg("token") && server.arg("token") == SHARED_TOKEN) {
    servo_write_deg(0);
    server.send(200, "application/json", "{\"ok\":true}");
  } else {
    server.send(401, "application/json", "{\"ok\":false,\"err\":\"bad token\"}");
  }
}

void handle_status() {
  String json = String("{\"ok\":true,\"armed\":") + (isArmed ? "true" : "false") + "}";
  server.send(200, "application/json", json);
}

// ====== Button ISR / logic ======
void IRAM_ATTR onButtonISR() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 250) return; // debounce
  last = now;
  isArmed = true;
}

void notify_pc_arm() {
  // GET http://PC_IP:5000/arm?value=1&token=XYZ
  HTTPClient http;
  String url = PC_HOST + "/arm?value=1&token=" + SHARED_TOKEN;
  http.begin(url);
  int code = http.GET();
  http.end();
}

// ====== Setup & loop ======
void startCameraServer() {
  server.on("/stream", HTTP_GET, handle_stream);
  server.on("/open",   HTTP_GET, handle_open);
  server.on("/close",  HTTP_GET, handle_close);
  server.on("/status", HTTP_GET, handle_status);
  server.begin();
}

void setup() {
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0); //disable brownout detector
  pinMode(FLASH_GPIO, OUTPUT);
  digitalWrite(FLASH_GPIO, LOW);

  pinMode(BUTTON_GPIO, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BUTTON_GPIO), onButtonISR, FALLING);

  Serial.begin(115200);
  Serial.setDebugOutput(true);

  // Camera config
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.frame_size = FRAMESIZE_VGA; // 640x480 is enough for recognition
  config.jpeg_quality = 12;          // lower=better quality
  config.fb_count = 2;

  // Init camera
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    Serial.printf("Camera init failed with error 0x%x", err);
    delay(10000);
    ESP.restart();
  }

  // WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("\nConnecting to %s", WIFI_SSID);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.printf("\nWiFi connected: %s\n", WiFi.localIP().toString().c_str());

  servo_setup();
  servo_write_deg(0); // ensure closed

  startCameraServer();
  Serial.println("HTTP server started");
  Serial.printf("Stream: http://%s/stream\n", WiFi.localIP().toString().c_str());
}

void loop() {
  server.handleClient();

  // If button was pressed, arm once and notify PC
  if (isArmed) {
    isArmed = false; // prevent spamming
    notify_pc_arm();
    // Optional: short flash to show "armed"
    digitalWrite(FLASH_GPIO, HIGH);
    delay(100);
    digitalWrite(FLASH_GPIO, LOW);
  }
}
